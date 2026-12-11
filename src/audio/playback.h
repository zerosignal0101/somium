#pragma once

#include "audio/framerange.h"
#include "audio/loudness.h"
#include "audio/monitor.h"
#include "audio/outputsettings.h"
#include "audio/pitchspeed.h"
#include "audio/recording.h"
#include "audio/spectrum.h"

#include <QList>
#include <QObject>
#include <QThread>

namespace somium {

class PlaybackWorker;

class Playback final : public QObject
{
    Q_OBJECT

public:
    explicit Playback(QObject *parent);
    ~Playback() override;

    void audition(const QString &path, qint64 positionMs = 0, bool keepLoopRegion = true,
                  std::optional<PitchSpeedSettings> pitchSpeed = std::nullopt, bool paused = false);
    void trigger(const QString &path, FrameRange range, PitchSpeedSettings pitchSpeed, bool sameSource);
    void setPaused(bool pause);
    void stop();
    void closeSource();
    void seek(qint64 positionMs);
    void setLoop(bool loop);
    void setLoopRegion(qint64 startMs, qint64 endMs);
    void setSelectionLoop(FrameRange range);
    void setGain(int decibels);
    // Silence without discarding the fader position: unmuting returns to the
    // remembered decibels, and a gain change made while muted is kept.
    void setMuted(bool muted);
    bool isMuted() const { return muted_; }
    void setMonitorSettings(MonitorSettings settings);
    void setOutputSettings(AudioOutputSettings settings);
    MonitorSettings monitorSettings() const { return monitorSettings_; }
    void setSpectrumEnabled(bool enabled);
    void setLoudnessEnabled(bool enabled);
    void setPitchSpeed(PitchSpeedSettings settings);
    void resetLoudness();
    void startRecording(RecordingTarget target);
    void stopRecording();
    void releaseIdle();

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
    void recordingProgress(qint64 frames);

public:
    quint64 request() const { return request_; }

private:
    PlaybackWorker *worker();
    void updateLoopRegion();

    QThread thread_;
    PlaybackWorker *worker_ = nullptr;
    quint64 request_ = 0;
    int gainDb_ = 0;
    bool muted_ = false;
    MonitorSettings monitorSettings_;
    AudioOutputSettings outputSettings_;
    bool loop_ = false;
    bool spectrumEnabled_ = false;
    bool loudnessEnabled_ = false;
    PitchSpeedSettings pitchSpeed_;
    FrameRange timeRegion_;
    FrameRange frameRegion_;
};

} // namespace somium
