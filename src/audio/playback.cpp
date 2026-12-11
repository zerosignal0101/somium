#include "audio/playback.h"

#include "audio/decoder.h"
#include "audio/output.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QLibrary>
#include <QLocale>
#include <QThreadPool>
#include <QTimer>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <vector>

namespace somium {
namespace {

constexpr int sourceBlock = 2048;
using MixedFrame = std::array<float, maxAudioChannels>;

AudioBackend backendOverride(AudioBackend setting)
{
    const auto value = qgetenv("SOMIUM_AUDIO_BACKEND");
    if (value == "qt")
        return AudioBackend::Qt;
    if (value == "auto")
        return AudioBackend::Automatic;
#ifdef Q_OS_LINUX
    if (value == "pipewire")
        return AudioBackend::PipeWire;
    if (value == "alsa")
        return AudioBackend::Alsa;
    if (value == "jack")
        return AudioBackend::Jack;
    if (value.isEmpty() && (setting == AudioBackend::Qt || setting == AudioBackend::PipeWire
                            || setting == AudioBackend::Alsa || setting == AudioBackend::Jack))
        return setting;
#elif defined(Q_OS_WIN)
    if (value == "wasapi-shared")
        return AudioBackend::WasapiShared;
    if (value == "wasapi-exclusive")
        return AudioBackend::WasapiExclusive;
    if (value == "directsound")
        return AudioBackend::DirectSound;
    if (value == "asio")
        return AudioBackend::Asio;
    if (value.isEmpty() && (setting == AudioBackend::Qt || setting == AudioBackend::WasapiShared
                            || setting == AudioBackend::WasapiExclusive || setting == AudioBackend::DirectSound
                            || setting == AudioBackend::Asio))
        return setting;
#else
    Q_UNUSED(setting);
#endif
    return AudioBackend::Automatic;
}

QString outputModule(AudioBackend backend)
{
    switch (backend) {
    case AudioBackend::Alsa: return QStringLiteral("somium_alsa");
    case AudioBackend::Jack: return QStringLiteral("somium_jack");
    case AudioBackend::PipeWire: return QStringLiteral("somium_pipewire");
    case AudioBackend::WasapiShared:
    case AudioBackend::WasapiExclusive: return QStringLiteral("somium_wasapi");
    case AudioBackend::DirectSound: return QStringLiteral("somium_directsound");
    case AudioBackend::Asio: return QStringLiteral("somium_asio");
    case AudioBackend::Automatic:
    case AudioBackend::Qt: return QStringLiteral("somium_audio");
    }
    return {};
}

qint64 framesAt(qint64 milliseconds, const AudioStream &stream)
{
    if (milliseconds >= stream.durationMs())
        return stream.frames;
    return milliseconds / 1000 * stream.rate + milliseconds % 1000 * stream.rate / 1000;
}

qint64 millisecondsAt(qint64 frames, int rate)
{
    return frames / rate * 1000 + frames % rate * 1000 / rate;
}

} // namespace

class PlaybackWorker final : public QObject
{
    Q_OBJECT

public:
    PlaybackWorker()
        : timer_(new QTimer(this))
    {
        library_.setLoadHints(QLibrary::PreventUnloadHint);
        timer_->setTimerType(Qt::PreciseTimer);
        timer_->setInterval(4);
        connect(timer_, &QTimer::timeout, this, &PlaybackWorker::pump);
    }

    void audition(quint64 request, const QString &path, qint64 position, int gain, bool loop,
                  FrameRange timeRegion, FrameRange frameRegion, bool spectrumEnabled, bool loudnessEnabled,
                  MonitorSettings monitoring, PitchSpeedSettings pitchSpeed,
                  std::optional<FrameRange> oneShot = std::nullopt, bool paused = false)
    {
        stop();
        request_ = request;
        setSpectrumEnabled(spectrumEnabled);
        loudnessEnabled_ = loudnessEnabled;
        if (loudnessEnabled_)
            emit loudnessChanged(request_, {});
        loop_ = loop;
        oneShot_ = oneShot.has_value();
        shotRange_ = oneShot.value_or(FrameRange{});
        setGain(gain);
        monitorSettings_ = monitoring;
        monitor_.configure(monitoring);
        pitchSpeed_ = pitchSpeed;

        QString error;
        decoder_ = openAudio(path, error);
        if (!decoder_) {
            fail(error);
            return;
        }
        stream_ = decoder_->stream();
        assignRegion(timeRegion, frameRegion);
        if (shotRange_.valid() && shotRange_.first >= stream_.frames && stream_.exactFrames) {
            fail(tr("This slice is outside the current audio file."));
            return;
        }
        emit opened(request_, stream_.rate, stream_.channels, stream_.bits, stream_.durationMs(), stream_.frames);
        const auto frame = framesAt(qBound<qint64>(0, position, stream_.durationMs()), stream_);
        startOutput(frame == stream_.frames ? 0 : frame, paused);
    }

    void pause(bool paused)
    {
        if (!decoder_ || !output_ || paused == paused_)
            return;
        if (!paused && output_->deviceInvalidated()) {
            startOutput(playheadFrame());
            return;
        }
        if (parkedFrame_) {
            startOutput(*parkedFrame_);
            return;
        }
        paused_ = paused;
        if (paused) {
            timer_->stop();
            pauseOutput();
        } else {
            output_->pause(false);
            timer_->start();
        }
    }

    void stop()
    {
        stopRecording();
        timer_->stop();
        resetSpectrum();
        loudness_.reset();
        pitchProcessor_.reset();
        if (output_)
            output_->reset();
        sinkRate_ = 0;
        parkedFrame_.reset();
        if (decoder_)
            emit outputRoutingChanged(request_, 0, {}, {});
        decoder_.reset();
        buffer_.clear();
        buffer_.shrink_to_fit();
        queue_.clear();
        queue_.shrink_to_fit();
        queueRead_ = 0;
        sourceFinished_ = false;
        paused_ = false;
    }

    void releaseIdle()
    {
        if (decoder_)
            return;
        output_.reset();
        fallbackReason_.clear();
    }

    void setOutputSettings(AudioOutputSettings settings)
    {
        if (outputSettings_ == settings)
            return;
        const auto current = decoder_ && output_ ? playheadFrame() : 0;
        outputSettings_ = std::move(settings);
        output_.reset();
        fallbackReason_.clear();
        if (decoder_)
            startOutput(current, paused_);
    }

    void seek(qint64 position)
    {
        if (!decoder_) {
            emit seeked(request_);
            return;
        }
        // Tell the window the seek is being handled before the output is
        // rebuilt. Progress ticks queued for the old position arrive first and
        // are discarded, so a click jumps the playhead immediately instead of
        // letting a stale tick pull it back while a long file is decoded.
        emit seeked(request_);
        const bool wasPaused = paused_;
        const auto frame = framesAt(qBound<qint64>(0, position, stream_.durationMs()), stream_);
        if (startOutput(frame, wasPaused))
            emit progress(request_, millisecondsAt(frame, stream_.rate), 0, false);
    }

    void setLoop(bool loop)
    {
        if (oneShot_ || loop_ == loop)
            return;
        // The fill path reads the loop flag on the next block, so a running
        // output keeps its decoded queue, device buffer, and pitch state.
        // Only a source that already ran dry needs a fresh pass to loop again.
        if (loop && decoder_ && output_ && sourceFinished_) {
            loop_ = loop;
            startOutput(playheadFrame(), paused_);
            return;
        }
        // The playhead is derived from a monotonic frame count, so a wrapped
        // loop position must become the new origin before the modulo mapping
        // stops; otherwise the raw count clamps to the region end while the
        // audio keeps playing from the wrapped position.
        if (!loop && decoder_ && output_ && repeats()) {
            const auto current = playheadFrame();
            origin_ = current;
            submitted_ = output_->queuedFrames();
        }
        loop_ = loop;
    }

    void setLoopRegion(FrameRange timeRegion, FrameRange frameRegion)
    {
        if (!decoder_ || !output_ || oneShot_)
            return;
        const auto current = playheadFrame();
        assignRegion(timeRegion, frameRegion);
        startOutput(current, paused_);
    }

    void setGain(int decibels)
    {
        gainDb_ = decibels;
        gain_ = muted_ ? 0.0f : std::pow(10.0f, decibels / 20.0f);
    }

    void setMuted(bool muted)
    {
        muted_ = muted;
        gain_ = muted_ ? 0.0f : std::pow(10.0f, gainDb_ / 20.0f);
    }

    void setMonitorSettings(MonitorSettings settings)
    {
        const auto previousDirectMask = directSpeakerMask();
        const bool soloChanged = settings.soloChannel != monitorSettings_.soloChannel;
        if (soloChanged)
            recentSamples_ = {};
        monitorSettings_ = settings;
        monitor_.configure(settings);
        if (decoder_ && output_ && (previousDirectMask != directSpeakerMask() || (soloChanged && pitchProcessor_)))
            startOutput(playheadFrame(), paused_);
    }

    void setLoudnessEnabled(bool enabled)
    {
        if (loudnessEnabled_ != enabled) {
            loudnessEnabled_ = enabled;
            resetLoudness();
        }
    }

    void resetLoudness()
    {
        loudness_.reset();
        if (loudnessEnabled_ && decoder_ && output_ && sinkRate_ > 0)
            loudness_ = std::make_unique<LoudnessMeter>(sinkRate_, output_->channels(),
                                                       mixChannels_ > 2 ? stream_.speakerMask : 0);
        loudnessFramesUntilReport_ = qMax(1, (sinkRate_ + 5) / 10);
        emit loudnessChanged(request_, {});
    }

    void setPitchSpeed(PitchSpeedSettings settings)
    {
        if (pitchSpeed_ == settings)
            return;
        const auto current = decoder_ && output_ ? playheadFrame() : 0;
        pitchSpeed_ = settings;
        if (decoder_ && output_)
            startOutput(current, paused_);
    }

    void startRecording(RecordingTarget target)
    {
        if (recording_)
            return;
        if (!decoder_ || !output_ || (sourceFinished_ && queueFrames() == 0) || paused_) {
            emit recordingFinished({}, tr("Start playback before recording."));
            return;
        }
        recordingFormat_ = {0, sinkRate_, output_->channels(), 0, outputSpeakerMask(output_->channels())};
        recordedFrames_ = 0;
        reportedRecordingFrames_ = 0;
        recording_ = std::make_unique<PlaybackRecording>(std::move(target), recordingFormat_,
            [this](QString path, QString error) {
                QMetaObject::invokeMethod(this, [this, path = std::move(path), error = std::move(error)] {
                    recording_.reset();
                    recordingStopping_ = false;
                    emit recordingFinished(path, error);
                }, Qt::QueuedConnection);
            });
    }

    void stopRecording(QString warning = {})
    {
        if (recording_ && !recordingStopping_) {
            recordingStopping_ = true;
            recording_->finish(std::move(warning));
            emit recordingFinishing();
        }
    }

    void shutdownRecording()
    {
        stopRecording();
        recording_.reset();
    }

    void setSpectrumEnabled(bool enabled)
    {
        if (enabled == spectrumEnabled_)
            return;
        spectrumEnabled_ = enabled;
        resetSpectrum();
    }

signals:
    void opened(quint64 request, int rate, int channels, int bits, qint64 duration, qint64 frames);
    void outputRoutingChanged(quint64 request, int channels, const QString &description, const QString &backend);
    void progress(quint64 request, qint64 position, float peak, bool clipped);
    void channelPeaks(quint64 request, const QList<float> &peaks);
    void spectrumChanged(quint64 request, const SpectrumFrame &spectrum);
    void loudnessChanged(quint64 request, const LoudnessFrame &loudness);
    void started(quint64 request);
    void seeked(quint64 request);
    void ended(quint64 request);
    void failed(quint64 request, const QString &error);
    void recordingFinishing();
    void recordingFinished(const QString &path, const QString &error);
    // Accepted output frames since the capture started, reported while the
    // writer runs so the transport can show elapsed time and file size.
    void recordingProgress(qint64 frames);

private:
    void assignRegion(FrameRange timeRegion, FrameRange frameRegion)
    {
        selectionLoop_ = frameRegion.valid();
        if (shotRange_.valid()) {
            regionStart_ = shotRange_.first;
            regionEnd_ = stream_.exactFrames ? qMin(shotRange_.end, stream_.frames) : shotRange_.end;
        } else if (selectionLoop_) {
            regionStart_ = qMin(frameRegion.first, stream_.frames);
            regionEnd_ = qMin(frameRegion.end, stream_.frames);
        } else {
            regionStart_ = framesAt(qBound<qint64>(0, timeRegion.first, stream_.durationMs()), stream_);
            regionEnd_ = framesAt(qBound<qint64>(0, timeRegion.end, stream_.durationMs()), stream_);
        }
        if (regionEnd_ <= regionStart_ && !shotRange_.valid())
            regionStart_ = regionEnd_ = 0;
    }

    float selectionGain(qint64 frame) const
    {
        if ((!selectionLoop_ && !oneShot_) || regionEnd_ <= regionStart_)
            return 1;
        const auto fadeFrames = qMax<qint64>(1, qMin<qint64>(stream_.rate * 3 / 1000, (regionEnd_ - regionStart_) / 2));
        const auto edgeDistance = qMin(frame - regionStart_, regionEnd_ - 1 - frame);
        return float(qBound<qint64>(0, edgeDistance, fadeFrames)) / float(fadeFrames);
    }

    bool repeats() const { return !oneShot_ && ((loop_ && repeatEnd() > 0) || regionEnd_ > regionStart_); }
    qint64 repeatStart() const { return regionStart_; }
    qint64 repeatEnd() const
    {
        if (regionEnd_ > regionStart_)
            return regionEnd_;
        return stream_.exactFrames ? stream_.frames : std::numeric_limits<qint64>::max() / 2;
    }

    quint32 directSpeakerMask() const
    {
        return stream_.channels > 2 && monitorSettings_.directOutput && monitorSettings_.mode == MonitorMode::Stereo
            && !monitorSettings_.crossfeed ? stream_.speakerMask : 0;
    }

    quint32 outputSpeakerMask(int channels) const
    {
        return channels > 2 ? stream_.speakerMask : 0;
    }

    bool loadOutput(AudioBackend backend, QString &error)
    {
        if (output_ && activeBackend_ == backend)
            return true;
        output_.reset();
        const auto path = QDir(QCoreApplication::applicationDirPath()).filePath(outputModule(backend));
        library_.setFileName(path);
        const auto factory = reinterpret_cast<CreateAudioOutput>(library_.resolve("somium_create_output"));
        if (!factory) {
            error = tr("Could not load audio output. %1").arg(library_.errorString());
            return false;
        }
        output_.reset(factory());
        activeBackend_ = backend;
        if (backend == AudioBackend::Alsa)
            output_->setDevice(qEnvironmentVariable("SOMIUM_ALSA_PCM", outputSettings_.alsaPcm));
        if (backend == AudioBackend::Asio)
            output_->setDevice(qEnvironmentVariable("SOMIUM_ASIO_DRIVER", outputSettings_.asioDriver));
        if (backend == AudioBackend::WasapiExclusive)
            output_->setExclusive(true);
        output_->onRouteChanged([this, source = output_.get()](bool reopen) {
            QMetaObject::invokeMethod(this, [this, source, reopen, request = request_] {
                if (request != request_ || output_.get() != source || !decoder_ || sinkRate_ <= 0)
                    return;
                if (reopen)
                    startOutput(playheadFrame(), paused_);
                else
                    reportOutputRouting();
            }, Qt::QueuedConnection);
        });
        return true;
    }

    int openBackend(AudioBackend backend, quint32 mask, QString &error)
    {
        if (!loadOutput(backend, error))
            return 0;
        return output_->start(stream_.rate, stream_.channels, mask, error);
    }

    void pauseOutput()
    {
        if (output_->canPause()) {
            output_->pause(true);
        } else {
            parkedFrame_ = playheadFrame();
            output_->reset();
        }
    }

    void reportOutputRouting()
    {
        const int channels = output_->channels();
        const auto backend = output_->backendName();
        QString description = tr("%1 · %2 · %3 Hz · %4 ch")
            .arg(backend, output_->deviceName(), QLocale().toString(sinkRate_), QLocale().toString(channels));
        if (sinkRate_ != stream_.rate)
            description += u'\n' + tr("Source audio is converted from %1 Hz to the output rate.").arg(QLocale().toString(stream_.rate));
        if (directSpeakerMask() && channels <= 2)
            description += u'\n' + tr("Direct multichannel output needs a matching speaker layout.");
        if (!fallbackReason_.isEmpty())
            description += u'\n' + fallbackReason_;
        emit outputRoutingChanged(request_, channels, description, backend);
    }

    bool startOutput(qint64 firstFrame, bool paused = false)
    {
        timer_->stop();
        resetSpectrum();
        parkedFrame_.reset();
        const auto mask = directSpeakerMask();
        QString error;
        sinkRate_ = 0;
        const auto requested = backendOverride(outputSettings_.backend);
        if (requested == AudioBackend::Automatic) {
#if defined(Q_OS_WIN)
            constexpr auto preferred = AudioBackend::WasapiShared;
#elif defined(SOMIUM_HAS_PIPEWIRE)
            constexpr auto preferred = AudioBackend::PipeWire;
#endif
#if defined(Q_OS_WIN) || defined(SOMIUM_HAS_PIPEWIRE)
            fallbackReason_.clear();
            sinkRate_ = openBackend(preferred, mask, fallbackReason_);
#endif
            if (sinkRate_ <= 0)
                sinkRate_ = openBackend(AudioBackend::Qt, mask, error);
        } else {
            fallbackReason_.clear();
            sinkRate_ = openBackend(requested, mask, error);
        }
        if (sinkRate_ <= 0) {
            fail(fallbackReason_.isEmpty() ? error : fallbackReason_ + u'\n' + error);
            return false;
        }
        const int outputChannels = output_->channels();
        timer_->setInterval(std::clamp(500 * outputBlockFrames / sinkRate_, 1, 4));
        if (recording_ && (recordingFormat_.rate != sinkRate_ || recordingFormat_.channels != outputChannels
                          || recordingFormat_.speakerMask != outputSpeakerMask(outputChannels)))
            stopRecording(tr("The output format changed. The audio captured before the change was saved."));
        mixChannels_ = qMax(outputChannels, 2);
        sourceSamples_.resize(outputBlockFrames * mixChannels_);
        prepared_.resize(outputBlockFrames * outputChannels);
        monitor_.reset(sinkRate_, outputChannels);
        if (loudnessEnabled_)
            resetLoudness();
        reportOutputRouting();
        if (regionEnd_ > regionStart_ && (firstFrame < regionStart_ || firstFrame >= regionEnd_))
            firstFrame = regionStart_;
        origin_ = firstFrame;
        cursor_ = firstFrame;
        fraction_ = 0;
        readFirst_ = 0;
        readCount_ = 0;
        recentSamples_ = {};
        nextRecent_ = 0;
        pitchReady_ = 0;
        pitchEnded_ = false;
        pitchProcessor_.reset();
        if (pitchSpeed_.active())
            pitchProcessor_ = std::make_unique<PitchSpeedProcessor>(sinkRate_, mixChannels_, pitchSpeed_);
        submitted_ = 0;
        ticks_ = 0;
        meterPeak_ = 0;
        channelPeak_ = QList<float>(stream_.channels, 0.0f);
        reportedFirst_ = false;
        paused_ = paused;
        buffer_.resize(sourceBlock * stream_.channels);
        queueTarget_ = qMin<qint64>(sinkRate_, 96000);
        queue_.clear();
        queueRead_ = 0;
        sourceFinished_ = false;
        prepareMix();
        if (paused) {
            pauseOutput();
        } else {
            timer_->start();
            pump();
        }
        return true;
    }

    void resetSpectrum()
    {
        ++spectrumRevision_;
        spectrumSamples_ = {};
        spectrumWrite_ = spectrumFilled_ = 0;
        spectrumClock_.invalidate();
        if (spectrumEnabled_)
            emit spectrumChanged(request_, {});
    }

    void captureSpectrum(qsizetype frames, int channels)
    {
        if (!spectrumEnabled_ || frames == 0)
            return;
        if (spectrumSamples_.isEmpty()) {
            spectrumSamples_.resize(spectrumWindowSize(sinkRate_) * channels);
            spectrumClock_.start();
        }
        const auto size = spectrumSamples_.size();
        const auto samples = qMin(size, frames * channels);
        const auto *input = prepared_.data() + frames * channels - samples;
        auto *ring = spectrumSamples_.data();
        const auto contiguous = qMin(samples, size - spectrumWrite_);
        std::copy_n(input, contiguous, ring + spectrumWrite_);
        std::copy_n(input + contiguous, samples - contiguous, ring);
        spectrumWrite_ = (spectrumWrite_ + samples) % size;
        spectrumFilled_ = qMin(size, spectrumFilled_ + samples);
        const auto minimumFrames = qMin(spectrumWindowSize(sinkRate_), qMax(256, sinkRate_ / 30));
        if (spectrumFilled_ < minimumFrames * channels || spectrumClock_.elapsed() < 40)
            return;

        if (!spectrumPool_) {
            spectrumPool_ = std::make_unique<QThreadPool>();
            spectrumPool_->setMaxThreadCount(1);
            spectrumPool_->setThreadPriority(QThread::LowPriority);
            spectrumPool_->setExpiryTimeout(1500);
        }
        if (spectrumPool_->activeThreadCount() > 0)
            return;

        QList<float> window(spectrumFilled_, Qt::Uninitialized);
        const auto oldest = (spectrumWrite_ + size - spectrumFilled_) % size;
        const auto available = qMin(spectrumFilled_, size - oldest);
        std::copy_n(ring + oldest, available, window.data());
        std::copy_n(ring, spectrumFilled_ - available, window.data() + available);
        if (spectrumPool_->tryStart([this, window = std::move(window), rate = sinkRate_, channels,
                                      revision = spectrumRevision_] {
                auto spectrum = analyzeSpectrum(std::span(window.constData(), window.size()), rate, channels);
                QMetaObject::invokeMethod(this, [this, spectrum = std::move(spectrum), revision] {
                    if (revision == spectrumRevision_)
                        emit spectrumChanged(request_, spectrum);
                }, Qt::QueuedConnection);
            }))
            spectrumClock_.restart();
    }

    void prepareMix()
    {
        float leftTotal = 0;
        float rightTotal = 0;
        quint32 speakers = static_cast<int>(std::popcount(stream_.speakerMask)) == stream_.channels
            ? stream_.speakerMask : 0;
        for (int channel = 0; channel < stream_.channels; ++channel) {
            float left = 0.5f;
            float right = 0.5f;
            if (stream_.channels == 1) {
                left = right = 1;
            } else if (stream_.channels > 2 && speakers) {
                const auto position = std::countr_zero(speakers);
                speakers &= speakers - 1;
                switch (position) {
                case 0: left = 1; right = 0; break;
                case 1: left = 0; right = 1; break;
                case 2: left = right = 0.7071f; break;
                case 3: left = right = 0; break;
                case 4: case 6: case 9: case 12: case 15: left = 0.7071f; right = 0; break;
                case 5: case 7: case 10: case 14: case 17: left = 0; right = 0.7071f; break;
                default: break;
                }
            } else if (channel < 2) {
                left = channel == 0 ? 1 : 0;
                right = channel == 1 ? 1 : 0;
            }
            weights_[channel] = {left, right};
            leftTotal += left;
            rightTotal += right;
        }
        const auto scale = qMax(1.0f, qMax(leftTotal, rightTotal));
        for (int channel = 0; channel < stream_.channels; ++channel) {
            weights_[channel][0] /= scale;
            weights_[channel][1] /= scale;
        }
    }

    int readMixed(qint64 frame, MixedFrame &mixed)
    {
        for (const auto &recent : recentSamples_) {
            if (recent.frame == frame) {
                std::copy_n(recent.sample.data(), mixChannels_, mixed.data());
                return 1;
            }
        }
        if (frame < readFirst_ || frame >= readFirst_ + readCount_) {
            readFirst_ = frame;
            readCount_ = decoder_->read(frame, buffer_);
            const auto actual = decoder_->stream();
            if (actual.exactFrames && (!stream_.exactFrames || actual.frames != stream_.frames)) {
                const auto changed = actual.frames != stream_.frames;
                stream_ = actual;
                regionEnd_ = qMin(regionEnd_, stream_.frames);
                if (regionStart_ >= regionEnd_ && !shotRange_.valid())
                    regionStart_ = regionEnd_ = 0;
                if (changed)
                    emit opened(request_, stream_.rate, stream_.channels, stream_.bits, stream_.durationMs(), stream_.frames);
            }
            if (readCount_ <= 0)
                return static_cast<int>(readCount_);
        }
        const auto *samples = buffer_.data() + (frame - readFirst_) * stream_.channels;
        const auto fade = selectionGain(frame);
        if (channelPeak_.size() != stream_.channels)
            channelPeak_ = QList<float>(stream_.channels, 0.0f);
        for (int channel = 0; channel < stream_.channels; ++channel)
            channelPeak_[channel] = qMax(channelPeak_[channel], std::abs(samples[channel] * fade * gain_));
        const int solo = monitorSettings_.soloChannel < stream_.channels ? monitorSettings_.soloChannel : -1;
        if (mixChannels_ > 2) {
            for (int channel = 0; channel < mixChannels_; ++channel)
                mixed[channel] = solo < 0 || channel == solo ? samples[channel] * fade : 0;
        } else if (solo >= 0) {
            mixed[0] = mixed[1] = samples[solo] * fade;
        } else {
            std::array<double, 2> sum{};
            for (int channel = 0; channel < stream_.channels; ++channel) {
                sum[0] += double(samples[channel]) * weights_[channel][0];
                sum[1] += double(samples[channel]) * weights_[channel][1];
            }
            mixed[0] = static_cast<float>(sum[0] * fade);
            mixed[1] = static_cast<float>(sum[1] * fade);
        }
        auto &recent = recentSamples_[nextRecent_];
        recent.frame = frame;
        std::copy_n(mixed.data(), mixChannels_, recent.sample.data());
        nextRecent_ = (nextRecent_ + 1) % recentSamples_.size();
        return 1;
    }

    void step(qint64 &frame, int &fraction)
    {
        fraction += stream_.rate;
        frame += fraction / sinkRate_;
        fraction %= sinkRate_;
        if (repeats() && frame >= repeatEnd())
            frame = repeatStart() + (frame - repeatStart()) % (repeatEnd() - repeatStart());
    }

    qint64 playheadFrame() const
    {
        if (parkedFrame_)
            return *parkedFrame_;
        const auto played = qMax<qint64>(0, submitted_ - output_->queuedFrames());
        const auto frame = origin_ + (pitchSpeed_.speedPercent == 100
            ? played / sinkRate_ * stream_.rate + played % sinkRate_ * stream_.rate / sinkRate_
            : static_cast<qint64>(static_cast<long double>(played) * stream_.rate * pitchSpeed_.speedPercent
                                  / (100 * sinkRate_)));
        return repeats() && frame >= repeatEnd()
            ? repeatStart() + (frame - repeatStart()) % (repeatEnd() - repeatStart()) : qMin(frame, repeatEnd());
    }

    float prepareOutput(qint64 frames, int channels)
    {
        float peak = 0;
        for (qint64 index = 0; index < frames; ++index) {
            const auto *source = sourceSamples_.data() + index * mixChannels_;
            if (channels > 2) {
                for (int channel = 0; channel < channels; ++channel) {
                    const float value = monitor_.processDirect(source[channel], channel) * gain_;
                    peak = qMax(peak, std::abs(value));
                    prepared_[index * channels + channel] = std::clamp(value, -1.0f, 1.0f);
                }
                continue;
            }
            const auto sample = monitor_.process({source[0], source[1]});
            for (int channel = 0; channel < channels; ++channel) {
                const float value = sample[channel] * gain_;
                peak = qMax(peak, std::abs(value));
                prepared_[index * channels + channel] = std::clamp(value, -1.0f, 1.0f);
            }
        }
        return peak;
    }

    int fillSource(std::span<float> output, qint64 &frame, int &fraction)
    {
        const auto capacity = output.size() / mixChannels_;
        std::size_t count = 0;
        for (; count < capacity; ++count) {
            if (frame >= repeatEnd()) {
                if (!repeats())
                    break;
                frame = repeatStart() + (frame - repeatStart()) % (repeatEnd() - repeatStart());
            }
            MixedFrame sample;
            int status = readMixed(frame, sample);
            if (status == 0 && repeats() && frame >= repeatEnd()) {
                frame = repeatStart() + (frame - repeatStart()) % (repeatEnd() - repeatStart());
                status = readMixed(frame, sample);
            }
            if (status < 0)
                return -1;
            if (status == 0)
                break;
            if (fraction != 0) {
                auto nextFrame = frame + 1 < repeatEnd() ? frame + 1 : repeats() ? repeatStart() : frame;
                MixedFrame following;
                int followingStatus = nextFrame == frame ? 0 : readMixed(nextFrame, following);
                if (followingStatus == 0 && nextFrame >= repeatEnd() && repeats()) {
                    nextFrame = repeatStart();
                    followingStatus = readMixed(nextFrame, following);
                }
                if (followingStatus < 0)
                    return -1;
                if (followingStatus > 0) {
                    const float weight = static_cast<float>(fraction) / sinkRate_;
                    for (int channel = 0; channel < mixChannels_; ++channel)
                        sample[channel] = std::lerp(sample[channel], following[channel], weight);
                }
            }
            std::copy_n(sample.data(), mixChannels_, output.data() + count * mixChannels_);
            step(frame, fraction);
        }
        return static_cast<int>(count);
    }

    qsizetype queueFrames() const
    {
        if (queue_.empty() || mixChannels_ <= 0)
            return 0;
        return qsizetype(queue_.size() / size_t(mixChannels_)) - queueRead_;
    }

    void appendQueue(const float *samples, int frames)
    {
        queue_.insert(queue_.end(), samples, samples + qsizetype(frames) * mixChannels_);
    }

    void trimQueue()
    {
        if (queueRead_ <= 0)
            return;
        const auto consumed = queueRead_ * mixChannels_;
        if (queueFrames() == 0 || consumed * 2 >= qsizetype(queue_.size())) {
            queue_.erase(queue_.begin(), queue_.begin() + consumed);
            queueRead_ = 0;
        }
    }

    // Keep decoded audio ahead of the device so a slow read or a busy system
    // cannot empty the small WASAPI buffer while the decoder catches up.
    bool refillQueue()
    {
        if (sourceFinished_)
            return true;
        qint64 added = 0;
        while (!sourceFinished_ && queueFrames() + added < queueTarget_ && added < outputBlockFrames) {
            const auto want = static_cast<int>(qMin<qint64>(outputBlockFrames, queueTarget_ - queueFrames() - added));
            if (want <= 0)
                break;
            if (pitchProcessor_) {
                if (pitchReady_ < want && !pitchEnded_) {
                    const auto output = std::span(sourceSamples_).subspan(
                        qsizetype(pitchReady_) * mixChannels_, qsizetype(want - pitchReady_) * mixChannels_);
                    const int rendered = pitchProcessor_->read(output, [this](std::span<float> input) {
                        return fillSource(input, cursor_, fraction_);
                    });
                    if (rendered < 0) {
                        fail(tr("Could not read audio for pitch and speed processing."));
                        return false;
                    }
                    pitchReady_ += rendered;
                    pitchEnded_ = pitchReady_ < want;
                }
                const int count = qMin<int>(pitchReady_, want);
                if (count > 0) {
                    appendQueue(sourceSamples_.data(), count);
                    if (pitchReady_ > count)
                        std::move(sourceSamples_.begin() + qsizetype(count) * mixChannels_,
                                  sourceSamples_.begin() + qsizetype(pitchReady_) * mixChannels_,
                                  sourceSamples_.begin());
                    pitchReady_ -= count;
                    added += count;
                }
                if (pitchEnded_ && pitchReady_ == 0)
                    sourceFinished_ = true;
                if (count == 0)
                    break;
            } else {
                const int count = fillSource(std::span(sourceSamples_).first(qsizetype(want) * mixChannels_),
                                             cursor_, fraction_);
                if (count < 0) {
                    fail(tr("Could not read audio samples."));
                    return false;
                }
                if (count == 0) {
                    sourceFinished_ = true;
                    break;
                }
                appendQueue(sourceSamples_.data(), count);
                added += count;
                if (count < want)
                    sourceFinished_ = true;
            }
        }
        return true;
    }

    void pump()
    {
        if (output_->failed()) {
            if (recoverInvalidatedOutput())
                return;
            fail(tr("The audio output disconnected. Press Play to reconnect."));
            return;
        }

        if (!paused_ && !refillQueue())
            return;

        const int channels = output_->channels();
        const auto capacity = std::clamp<qint64>(output_->framesFree(), 0, outputBlockFrames);
        const auto count = static_cast<int>(qMin<qint64>(capacity, queueFrames()));
        if (count > 0) {
            std::copy_n(queue_.data() + queueRead_ * mixChannels_, qsizetype(count) * mixChannels_,
                        sourceSamples_.data());
            const auto previousMonitor = monitor_;
            auto peak = prepareOutput(count, channels);
            const auto accepted = output_->write(prepared_.data(), count);
            if (accepted < 0 || accepted > count) {
                if (recoverInvalidatedOutput())
                    return;
                fail(tr("Could not send samples to the audio output."));
                return;
            }
            if (accepted != count) {
                monitor_ = previousMonitor;
                peak = prepareOutput(accepted, channels);
            }
            queueRead_ += accepted;
            trimQueue();
            submitted_ += accepted;
            if (accepted && !reportedFirst_) {
                reportedFirst_ = true;
                emit started(request_);
            }
            meterPeak_ = qMax(meterPeak_, peak);
            if (recording_ && !recordingStopping_ && accepted > 0) {
                if (!recording_->append(std::span(prepared_.data(), accepted * channels))) {
                    stopRecording();
                } else {
                    recordedFrames_ += accepted;
                    // Four updates a second is enough to read the elapsed time
                    // and size without making the writer the GUI thread's load.
                    if (recordedFrames_ - reportedRecordingFrames_ >= qMax<qint64>(1, sinkRate_ / 4)) {
                        reportedRecordingFrames_ = recordedFrames_;
                        emit recordingProgress(recordedFrames_);
                    }
                }
            }
            captureSpectrum(accepted, channels);
            if (loudness_ && accepted > 0) {
                loudness_->add(std::span(prepared_.data(), accepted * channels));
                loudnessFramesUntilReport_ -= accepted;
                if (loudnessFramesUntilReport_ <= 0) {
                    const int reportInterval = qMax(1, (sinkRate_ + 5) / 10);
                    loudnessFramesUntilReport_ = reportInterval + loudnessFramesUntilReport_ % reportInterval;
                    emit loudnessChanged(request_, loudness_->snapshot());
                }
            }
        }

        if (sourceFinished_ && queueFrames() == 0 && !repeats()) {
            output_->finish();
            if (output_->drained()) {
                // A stream that opened but never produced a sample would
                // otherwise look like a successful, silent end. Report it so
                // the window can explain the empty waveform.
                if (!reportedFirst_) {
                    fail(tr("This file contains no playable audio samples."));
                    return;
                }
                const auto duration = shotRange_.valid() ? millisecondsAt(repeatEnd(), stream_.rate) : stream_.durationMs();
                if (loudness_)
                    emit loudnessChanged(request_, loudness_->finish());
                stop();
                emit progress(request_, duration, 0, false);
                emit ended(request_);
                return;
            }
        }

        if (++ticks_ >= 5) {
            ticks_ = 0;
            emit progress(request_, millisecondsAt(playheadFrame(), stream_.rate), meterPeak_, meterPeak_ > 1.0f);
            emit channelPeaks(request_, channelPeak_);
            std::fill(channelPeak_.begin(), channelPeak_.end(), 0.0f);
            meterPeak_ = 0;
        }
    }

    bool recoverInvalidatedOutput()
    {
        if (!output_->deviceInvalidated() || !reportedFirst_)
            return false;
        startOutput(playheadFrame());
        return true;
    }

    void fail(const QString &error)
    {
        stop();
        emit failed(request_, error);
    }

    QTimer *timer_;
    QLibrary library_;
    std::unique_ptr<AudioOutput> output_;
    AudioOutputSettings outputSettings_;
    AudioBackend activeBackend_ = AudioBackend::Qt;
    QString fallbackReason_;
    std::unique_ptr<AudioDecoder> decoder_;
    AudioStream stream_;
    quint64 request_ = 0;
    std::vector<float> buffer_;
    struct MixedSample {
        qint64 frame = -1;
        MixedFrame sample{};
    };
    std::array<MixedSample, 2> recentSamples_{};
    size_t nextRecent_ = 0;
    std::array<std::array<float, 2>, maxAudioChannels> weights_{};
    MonitorSettings monitorSettings_;
    MonitorProcessor monitor_;
    std::vector<float> sourceSamples_;
    std::vector<float> prepared_;
    std::vector<float> queue_;
    qsizetype queueRead_ = 0;
    qint64 queueTarget_ = 0;
    bool sourceFinished_ = false;
    qint64 readFirst_ = 0;
    qint64 readCount_ = 0;
    qint64 cursor_ = 0;
    qint64 origin_ = 0;
    qint64 submitted_ = 0;
    qint64 regionStart_ = 0;
    qint64 regionEnd_ = 0;
    int fraction_ = 0;
    int sinkRate_ = 0;
    int mixChannels_ = 2;
    int ticks_ = 0;
    float gain_ = 1;
    int gainDb_ = 0;
    bool muted_ = false;
    float meterPeak_ = 0;
    QList<float> channelPeak_;
    bool loop_ = false;
    bool selectionLoop_ = false;
    bool oneShot_ = false;
    FrameRange shotRange_;
    bool paused_ = false;
    std::optional<qint64> parkedFrame_;
    bool reportedFirst_ = false;
    bool spectrumEnabled_ = false;
    bool loudnessEnabled_ = false;
    PitchSpeedSettings pitchSpeed_;
    std::unique_ptr<PitchSpeedProcessor> pitchProcessor_;
    AudioStream recordingFormat_;
    std::unique_ptr<PlaybackRecording> recording_;
    bool recordingStopping_ = false;
    qint64 recordedFrames_ = 0;
    qint64 reportedRecordingFrames_ = 0;
    int pitchReady_ = 0;
    bool pitchEnded_ = false;
    qint64 loudnessFramesUntilReport_ = 0;
    std::unique_ptr<LoudnessMeter> loudness_;
    QList<float> spectrumSamples_;
    qsizetype spectrumWrite_ = 0;
    qsizetype spectrumFilled_ = 0;
    quint64 spectrumRevision_ = 0;
    QElapsedTimer spectrumClock_;
    std::unique_ptr<QThreadPool> spectrumPool_;
};

Playback::Playback(QObject *parent)
    : QObject(parent)
{
}

Playback::~Playback()
{
    if (worker_) {
        QMetaObject::invokeMethod(worker_, &PlaybackWorker::shutdownRecording, Qt::BlockingQueuedConnection);
        thread_.quit();
        thread_.wait();
    }
}

PlaybackWorker *Playback::worker()
{
    if (!worker_) {
        worker_ = new PlaybackWorker;
        worker_->setOutputSettings(outputSettings_);
        worker_->moveToThread(&thread_);
        connect(&thread_, &QThread::finished, worker_, &QObject::deleteLater);
        connect(worker_, &PlaybackWorker::opened, this, &Playback::opened);
        connect(worker_, &PlaybackWorker::outputRoutingChanged, this, &Playback::outputRoutingChanged);
        connect(worker_, &PlaybackWorker::progress, this, &Playback::progress);
        connect(worker_, &PlaybackWorker::channelPeaks, this, &Playback::channelPeaks);
        connect(worker_, &PlaybackWorker::spectrumChanged, this, &Playback::spectrumChanged);
        connect(worker_, &PlaybackWorker::loudnessChanged, this, &Playback::loudnessChanged);
        connect(worker_, &PlaybackWorker::started, this, &Playback::started);
        connect(worker_, &PlaybackWorker::seeked, this, &Playback::seeked);
        connect(worker_, &PlaybackWorker::ended, this, &Playback::ended);
        connect(worker_, &PlaybackWorker::failed, this, &Playback::failed);
        connect(worker_, &PlaybackWorker::recordingFinishing, this, &Playback::recordingFinishing);
        connect(worker_, &PlaybackWorker::recordingFinished, this, &Playback::recordingFinished);
        connect(worker_, &PlaybackWorker::recordingProgress, this, &Playback::recordingProgress);
        thread_.start(QThread::HighPriority);
    }
    return worker_;
}

void Playback::audition(const QString &path, qint64 position, bool keepLoopRegion,
                        std::optional<PitchSpeedSettings> pitchSpeed, bool paused)
{
    if (!keepLoopRegion) {
        timeRegion_ = {};
        frameRegion_ = {};
        monitorSettings_.soloChannel = -1;
    }
    if (pitchSpeed)
        pitchSpeed_ = boundedPitchSpeed(*pitchSpeed);
    auto *target = worker();
    const auto request = ++request_;
    QMetaObject::invokeMethod(target, [target, request, path, position, gain = gainDb_, muted = muted_, loop = loop_,
                                      time = timeRegion_, frames = frameRegion_, spectrum = spectrumEnabled_,
                                      loudness = loudnessEnabled_,
                                      monitoring = monitorSettings_, pitchSpeed = pitchSpeed_, paused] {
        target->setMuted(muted);
        target->audition(request, path, position, gain, loop, time, frames, spectrum, loudness, monitoring,
                         pitchSpeed, std::nullopt, paused);
    }, Qt::QueuedConnection);
}

void Playback::trigger(const QString &path, FrameRange range, PitchSpeedSettings pitchSpeed, bool sameSource)
{
    if (!sameSource) {
        timeRegion_ = {};
        frameRegion_ = {};
        monitorSettings_.soloChannel = -1;
    }
    pitchSpeed_ = boundedPitchSpeed(pitchSpeed);
    auto *target = worker();
    const auto request = ++request_;
    QMetaObject::invokeMethod(target, [target, request, path, range, gain = gainDb_, muted = muted_,
                                      spectrum = spectrumEnabled_, loudness = loudnessEnabled_,
                                      monitoring = monitorSettings_, pitchSpeed = pitchSpeed_] {
        target->setMuted(muted);
        target->audition(request, path, 0, gain, false, {}, {}, spectrum, loudness, monitoring, pitchSpeed, range);
    }, Qt::QueuedConnection);
}

void Playback::setPaused(bool pause)
{
    if (worker_)
        QMetaObject::invokeMethod(worker_, [target = worker_, pause] { target->pause(pause); }, Qt::QueuedConnection);
}

void Playback::setOutputSettings(AudioOutputSettings settings)
{
    if (outputSettings_ == settings)
        return;
    outputSettings_ = std::move(settings);
    if (worker_) {
        QMetaObject::invokeMethod(worker_, [target = worker_, settings = outputSettings_] {
            target->setOutputSettings(settings);
        }, Qt::QueuedConnection);
    }
}

void Playback::stop()
{
    ++request_;
    emit outputRoutingChanged(request_, 0, {}, {});
    emit loudnessChanged(request_, {});
    if (worker_)
        QMetaObject::invokeMethod(worker_, &PlaybackWorker::stop, Qt::QueuedConnection);
}

void Playback::closeSource()
{
    ++request_;
    emit outputRoutingChanged(request_, 0, {}, {});
    emit loudnessChanged(request_, {});
    if (worker_)
        QMetaObject::invokeMethod(worker_, &PlaybackWorker::stop, Qt::BlockingQueuedConnection);
}

void Playback::startRecording(RecordingTarget target)
{
    auto *engine = worker();
    QMetaObject::invokeMethod(engine, [engine, target = std::move(target)] { engine->startRecording(target); },
                              Qt::QueuedConnection);
}

void Playback::stopRecording()
{
    if (worker_)
        QMetaObject::invokeMethod(worker_, [target = worker_] { target->stopRecording(); }, Qt::QueuedConnection);
}

void Playback::seek(qint64 position)
{
    if (worker_)
        QMetaObject::invokeMethod(worker_, [target = worker_, position] { target->seek(position); }, Qt::QueuedConnection);
}

void Playback::setLoop(bool loop)
{
    loop_ = loop;
    if (worker_)
        QMetaObject::invokeMethod(worker_, [target = worker_, loop] { target->setLoop(loop); }, Qt::QueuedConnection);
}

void Playback::setLoopRegion(qint64 start, qint64 end)
{
    timeRegion_ = {start, end};
    frameRegion_ = {};
    updateLoopRegion();
}

void Playback::setSelectionLoop(FrameRange range)
{
    timeRegion_ = {};
    frameRegion_ = range;
    updateLoopRegion();
}

void Playback::updateLoopRegion()
{
    if (worker_)
        QMetaObject::invokeMethod(worker_, [target = worker_, time = timeRegion_, frames = frameRegion_] {
            target->setLoopRegion(time, frames);
        }, Qt::QueuedConnection);
}

void Playback::setGain(int decibels)
{
    gainDb_ = qBound(-60, decibels, 12);
    if (worker_)
        QMetaObject::invokeMethod(worker_, [target = worker_, gain = gainDb_] { target->setGain(gain); }, Qt::QueuedConnection);
}

void Playback::setMuted(bool muted)
{
    if (muted_ == muted)
        return;
    muted_ = muted;
    if (worker_)
        QMetaObject::invokeMethod(worker_, [target = worker_, muted] { target->setMuted(muted); }, Qt::QueuedConnection);
}

void Playback::setMonitorSettings(MonitorSettings settings)
{
    if (settings == monitorSettings_)
        return;
    monitorSettings_ = settings;
    if (worker_)
        QMetaObject::invokeMethod(worker_, [target = worker_, settings] { target->setMonitorSettings(settings); },
                                  Qt::QueuedConnection);
}

void Playback::setSpectrumEnabled(bool enabled)
{
    if (spectrumEnabled_ == enabled)
        return;
    spectrumEnabled_ = enabled;
    if (worker_)
        QMetaObject::invokeMethod(worker_, [target = worker_, enabled] { target->setSpectrumEnabled(enabled); },
                                  Qt::QueuedConnection);
}

void Playback::releaseIdle()
{
    if (worker_)
        QMetaObject::invokeMethod(worker_, &PlaybackWorker::releaseIdle, Qt::QueuedConnection);
}

void Playback::setLoudnessEnabled(bool enabled)
{
    if (loudnessEnabled_ == enabled)
        return;
    loudnessEnabled_ = enabled;
    if (worker_)
        QMetaObject::invokeMethod(worker_, [target = worker_, enabled] { target->setLoudnessEnabled(enabled); },
                                  Qt::QueuedConnection);
}

void Playback::resetLoudness()
{
    if (worker_)
        QMetaObject::invokeMethod(worker_, &PlaybackWorker::resetLoudness, Qt::QueuedConnection);
}

void Playback::setPitchSpeed(PitchSpeedSettings settings)
{
    settings = boundedPitchSpeed(settings);
    if (settings == pitchSpeed_)
        return;
    pitchSpeed_ = settings;
    if (worker_)
        QMetaObject::invokeMethod(worker_, [target = worker_, settings] { target->setPitchSpeed(settings); },
                                  Qt::QueuedConnection);
}

} // namespace somium

#include "playback.moc"
