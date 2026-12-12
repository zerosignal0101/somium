#include "audio/recording.h"

#include "audio/decoder.h"
#include "audio/output.h"
#include "audio/stagedasset.h"

#include <QCoreApplication>
#include <QDir>
#include <QTemporaryFile>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>
#include <vector>

namespace somium {
namespace {

struct PlaybackRecordingText {
    Q_DECLARE_TR_FUNCTIONS(PlaybackRecording)
};

bool verifyRecording(const QString &path, const AudioStream &expected, int bits, qint64 frames,
                     std::span<const float> first, std::span<const float> last)
{
    QString error;
    const auto decoder = bits == 32 ? openWaveAudio(path, error) : openAudio(path, error);
    if (!decoder)
        return false;
    const auto stream = decoder->stream();
    if (stream.channels != expected.channels || stream.rate != expected.rate || stream.bits != bits
        || stream.frames != frames || (expected.speakerMask != 0 && stream.speakerMask != expected.speakerMask))
        return false;
    const auto checks = [&](qint64 frame, std::span<const float> original) {
        std::vector<float> samples(original.size());
        return decoder->read(frame, samples) == 1
            && std::equal(samples.cbegin(), samples.cend(), original.begin(), [bits](float sample, float input) {
                if (bits == 32)
                    return sample == input;
                constexpr double scale = 8388608;
                const auto quantized = std::clamp(std::round(double(input) * scale), -scale, scale - 1) / scale;
                return sample == static_cast<float>(quantized);
            });
    };
    return checks(0, first) && checks(frames - 1, last);
}

} // namespace

struct PlaybackRecording::State {
    State(RecordingTarget options, AudioStream stream, Completion notify)
        : target(std::move(options)), format(stream), completion(std::move(notify)),
          buffer(std::size_t(std::clamp(stream.rate, 16000, 192000)) * std::clamp(stream.channels, 1, maxAudioChannels)),
          writer([this] { run(); })
    {
    }

    ~State()
    {
        finish();
        writer.join();
    }

    void wake()
    {
        revision.fetch_add(1, std::memory_order_release);
        revision.notify_one();
    }

    void finish(QString reason = {})
    {
        if (finishing.load(std::memory_order_acquire))
            return;
        warning = std::move(reason);
        finishing.store(true, std::memory_order_release);
        wake();
    }

    bool append(std::span<const float> samples)
    {
        if (samples.empty())
            return true;
        if (format.channels < 1 || samples.size() % static_cast<std::size_t>(format.channels) != 0)
            return false;
        if (finishing.load(std::memory_order_acquire))
            return false;
        const auto end = published.load(std::memory_order_relaxed);
        if (samples.size() > buffer.size() - (end - consumed.load(std::memory_order_acquire))) {
            finish(PlaybackRecordingText::tr(
                "The recording drive could not keep up. The audio captured before the interruption was saved."));
            return false;
        }
        const auto cursor = static_cast<std::size_t>(end % buffer.size());
        const auto contiguous = std::min(buffer.size() - cursor, samples.size());
        std::copy_n(samples.data(), contiguous, buffer.data() + cursor);
        std::copy(samples.begin() + contiguous, samples.end(), buffer.begin());
        published.store(end + samples.size(), std::memory_order_release);
        wake();
        return true;
    }

    void run()
    {
        QString error;
        auto path = write(error);
        finishing.store(true, std::memory_order_release);
        completion(std::move(path), std::move(error));
    }

    QString write(QString &error)
    {
        const QDir folder(target.directory);
        if (target.directory.isEmpty() || !folder.exists()) {
            error = PlaybackRecordingText::tr("The recording folder is unavailable.");
            return {};
        }
        if (format.channels < 1 || format.channels > maxAudioChannels || format.rate <= 0) {
            error = PlaybackRecordingText::tr("The playback format cannot be recorded.");
            return {};
        }
        const bool flac = target.format == RecordingFormat::Flac;
        const auto extension = flac ? QStringLiteral(".flac") : QStringLiteral(".wav");
        QTemporaryFile stage(folder.filePath(QStringLiteral(".somium-recording-XXXXXX.part")));
        if (!stage.open()) {
            error = stage.errorString();
            return {};
        }
        static const auto factory = reinterpret_cast<OpenRecordingEncoder>(resolveMediaSymbol("somium_open_recording_encoder"));
        if (!factory) {
            error = PlaybackRecordingText::tr("Could not load the recording encoder.");
            return {};
        }
        std::unique_ptr<RecordingEncoder> encoder(factory(stage, format, target.format, error));
        if (!encoder)
            return {};

        const auto channels = static_cast<std::size_t>(format.channels);
        std::vector<float> first(channels);
        std::vector<float> last(channels);
        std::uint64_t position = 0;
        for (;;) {
            const auto observed = revision.load(std::memory_order_acquire);
            const bool done = finishing.load(std::memory_order_acquire);
            const auto end = published.load(std::memory_order_acquire);
            if (position == end) {
                if (done)
                    break;
                revision.wait(observed, std::memory_order_acquire);
                continue;
            }
            const auto cursor = static_cast<std::size_t>(position % buffer.size());
            const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(end - position, buffer.size() - cursor));
            const auto samples = std::span<const float>(buffer).subspan(cursor, count);
            if (position == 0)
                std::copy_n(samples.begin(), channels, first.begin());
            std::copy_n(samples.end() - channels, channels, last.begin());
            if (!encoder->append(samples, error))
                return {};
            position += count;
            consumed.store(position, std::memory_order_release);
        }
        if (position == 0) {
            error = PlaybackRecordingText::tr("No playback audio was captured.");
            return {};
        }
        if (!encoder->finalize(error))
            return {};
        encoder.reset();
        if (!stage.flush()) {
            error = stage.errorString();
            return {};
        }
        const auto stagedPath = stage.fileName();
        if (stagedPath.isEmpty()) {
            error = PlaybackRecordingText::tr("Could not prepare the recording for verification.");
            return {};
        }
        stage.close();
        if (!verifyRecording(stagedPath, format, flac ? 24 : 32, static_cast<qint64>(position / channels), first, last)) {
            error = PlaybackRecordingText::tr("The recording failed verification.");
            return {};
        }
        auto name = target.name;
        for (auto &character : name) {
            if (character.unicode() < 0x20 || QStringView(u"<>:\"|?*").contains(character))
                character = u'_';
        }
        auto path = publishAudioAsset(stage, folder, name, extension, error);
        if (!path.isEmpty())
            error = warning;
        return path;
    }

    RecordingTarget target;
    AudioStream format;
    Completion completion;
    std::vector<float> buffer;
    std::atomic<std::uint64_t> published{0};
    std::atomic<std::uint64_t> consumed{0};
    std::atomic<std::uint64_t> revision{0};
    std::atomic<bool> finishing{false};
    QString warning;
    std::thread writer;
};

PlaybackRecording::PlaybackRecording(RecordingTarget target, AudioStream format, Completion completion)
    : state_(std::make_unique<State>(std::move(target), format, std::move(completion)))
{
}

PlaybackRecording::~PlaybackRecording() = default;

bool PlaybackRecording::append(std::span<const float> samples)
{
    return state_->append(samples);
}

void PlaybackRecording::finish(QString warning)
{
    state_->finish(std::move(warning));
}

} // namespace somium
