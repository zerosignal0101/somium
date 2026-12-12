#include "audio/clip.h"

#include "audio/decoder.h"
#include "audio/frameconversion.h"
#include "audio/stagedasset.h"
#include "metadata/clipmetadata.h"
#include "metadata/filemetadata.h"
#include "metadata/wavemetadata.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryFile>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <vector>

namespace somium {
namespace {

struct ClipExportText {
    Q_DECLARE_TR_FUNCTIONS(ClipExport)
};

template <typename Value>
void appendLittle(QByteArray &bytes, Value value)
{
    const auto position = bytes.size();
    bytes.resize(position + sizeof(Value));
    qToLittleEndian(value, bytes.data() + position);
}

int precision(ClipEncoding encoding)
{
    switch (encoding) {
    case ClipEncoding::Pcm16: return 16;
    case ClipEncoding::Pcm24: return 24;
    case ClipEncoding::Float32: return 32;
    }
    return 0;
}

QByteArray waveHeader(const AudioStream &stream, ClipEncoding encoding, QByteArrayView metadata)
{
    const auto frames = stream.frames;
    const auto bits = precision(encoding);
    const auto frameBytes = stream.channels * (bits / 8);
    const auto dataBytes = quint64(frames) * frameBytes;
    const bool extensible = stream.channels > 2 || (stream.speakerMask != 0 && stream.speakerMask != 3
                                                    && stream.speakerMask != 4);
    const bool floating = encoding == ClipEncoding::Float32;
    const quint16 tag = floating ? 3 : 1;
    const quint32 formatSize = extensible ? 40 : 16;
    const auto payloadSize = 4 + 8 + formatSize + (floating ? 12 : 0) + metadata.size() + 8 + dataBytes + (dataBytes & 1);
    const bool rf64 = payloadSize >= std::numeric_limits<quint32>::max();

    QByteArray header = rf64 ? QByteArrayLiteral("RF64") : QByteArrayLiteral("RIFF");
    appendLittle(header, rf64 ? quint32(0xffffffff) : quint32(payloadSize));
    header += "WAVE";
    if (rf64) {
        header += "ds64";
        appendLittle(header, quint32(28));
        appendLittle(header, quint64(payloadSize + 36));
        appendLittle(header, dataBytes);
        appendLittle(header, quint64(frames));
        appendLittle(header, quint32(0));
    }
    header += "fmt ";
    appendLittle(header, formatSize);
    appendLittle(header, extensible ? quint16(0xfffe) : tag);
    appendLittle(header, quint16(stream.channels));
    appendLittle(header, quint32(stream.rate));
    appendLittle(header, quint32(stream.rate * frameBytes));
    appendLittle(header, quint16(frameBytes));
    appendLittle(header, quint16(bits));
    if (extensible) {
        appendLittle(header, quint16(22));
        appendLittle(header, quint16(bits));
        appendLittle(header, stream.speakerMask);
        appendLittle(header, quint32(tag));
        header += QByteArrayView("\x00\x00\x10\x00\x80\x00\x00\xaa\x00\x38\x9b\x71", 12);
    }
    if (floating) {
        header += "fact";
        appendLittle(header, quint32(4));
        appendLittle(header, quint32(qMin<qint64>(frames, 0xffffffff)));
    }
    header += metadata;
    header += "data";
    appendLittle(header, rf64 ? quint32(0xffffffff) : quint32(dataBytes));
    return header;
}

void encodeSamples(std::span<const float> input, ClipEncoding encoding, QByteArray &bytes)
{
    const auto width = precision(encoding) / 8;
    bytes.resize(input.size() * width);
    auto *output = bytes.data();
    const int limit = encoding == ClipEncoding::Pcm16 ? 32768 : 8388608;
    for (const auto sample : input) {
        const auto value = std::isfinite(sample) ? sample : 0.0f;
        if (encoding == ClipEncoding::Float32) {
            qToLittleEndian(std::bit_cast<quint32>(value), output);
        } else {
            const auto integer = qMin(limit - 1, static_cast<int>(std::round(qBound(-1.0, double(value), 1.0) * limit)));
            const auto packed = static_cast<quint32>(integer);
            output[0] = static_cast<char>(packed);
            output[1] = static_cast<char>(packed >> 8);
            if (width == 3)
                output[2] = static_cast<char>(packed >> 16);
        }
        output += width;
    }
}

bool writeClipAudio(QFile &file, AudioDecoder &source, FrameRange range, const AudioStream &target,
                    ClipEncoding encoding, PitchSpeedSettings pitchSpeed, const std::function<bool()> &canceled,
                    QString &error)
{
    const auto stream = source.stream();
    std::unique_ptr<AudioConverter> converter;
    if (stream.rate != target.rate || stream.channels != target.channels
        || (stream.speakerMask && stream.speakerMask != target.speakerMask)) {
        static const auto open = reinterpret_cast<OpenAudioConverter>(resolveMediaSymbol("somium_open_audio_converter"));
        if (!open) {
            error = ClipExportText::tr("Could not load the audio converter.");
            return false;
        }
        converter.reset(open(stream, target, error));
        if (!converter)
            return false;
    }
    constexpr int outputBlock = 8192;
    const auto inputBlock = int(std::clamp<qint64>(qint64(outputBlock / 2) * stream.rate / target.rate, 1, outputBlock / 2));
    std::vector<float> samples(inputBlock * stream.channels);
    std::vector<float> converted(converter ? outputBlock * target.channels : 0);
    QByteArray encoded;
    qint64 written = 0;
    const auto write = [&](std::span<const float> input) {
        if (converter) {
            const auto count = converter->convert(input, converted);
            if (count < 0 || count > outputBlock) {
                error = ClipExportText::tr("Could not convert the selected audio.");
                return false;
            }
            input = std::span(converted).first(count * target.channels);
        }
        const auto frames = qMin<qint64>(input.size() / target.channels, target.frames - written);
        if (frames == 0)
            return true;
        encodeSamples(input.first(frames * target.channels), encoding, encoded);
        if (file.write(encoded) != encoded.size()) {
            error = file.errorString();
            return false;
        }
        written += frames;
        return true;
    };
    auto first = range.first;
    const auto readSource = [&](std::span<float> input) {
        if (first == range.end || canceled())
            return 0;
        const auto frames = qMin<qint64>(input.size() / stream.channels, range.end - first);
        const auto read = source.read(first, input.first(frames * stream.channels));
        if (read <= 0 || read > frames)
            return -1;
        first += read;
        return read;
    };
    std::unique_ptr<PitchSpeedProcessor> processor;
    if (pitchSpeed.active())
        processor = std::make_unique<PitchSpeedProcessor>(stream.rate, stream.channels, pitchSpeed);
    int lastRead = 0;
    while (!canceled()) {
        const auto read = processor ? processor->read(samples, readSource) : readSource(samples);
        if (read < 0) {
            error = ClipExportText::tr("Could not read every selected frame from the source.");
            return false;
        }
        if (read == 0)
            break;
        if (!write(std::span(samples).first(read * stream.channels)))
            return false;
        lastRead = read;
    }
    if (canceled())
        return false;
    if (converter && stream.rate != target.rate && written < target.frames && lastRead > 0) {
        std::array<float, 64> edge{};
        std::copy_n(samples.cbegin() + (lastRead - 1) * stream.channels, stream.channels, edge.begin());
        for (int frame = 0; frame < inputBlock; ++frame)
            std::copy_n(edge.cbegin(), stream.channels, samples.begin() + frame * stream.channels);
        for (int block = 0; block < 16 && written < target.frames && !canceled(); ++block) {
            if (!write(samples))
                return false;
        }
    }
    if (canceled())
        return false;
    if (written != target.frames) {
        error = ClipExportText::tr("Audio conversion produced an unexpected number of frames.");
        return false;
    }
    return true;
}

bool writeClip(QFile &file, AudioDecoder &source, FrameRange range, ClipPreset preset, const MediaProperties &metadata,
               const std::function<bool()> &canceled, QString &error, PitchSpeedSettings pitchSpeed = {})
{
    const auto stream = source.stream();
    if (!range.valid() || (stream.exactFrames && range.end > stream.frames)) {
        error = ClipExportText::tr("The selection is outside the source audio.");
        return false;
    }
    auto target = stream;
    if (preset.sampleRate)
        target.rate = preset.sampleRate;
    if (preset.channels == ClipChannels::Mono) {
        target.channels = 1;
        target.speakerMask = 4;
    } else if (preset.channels == ClipChannels::Stereo) {
        target.channels = 2;
        target.speakerMask = 3;
    }
    const auto frameBytes = target.channels * (precision(preset.encoding) / 8);
    pitchSpeed = boundedPitchSpeed(pitchSpeed);
    const auto frames = target.rate >= 1000 && target.rate <= 768000
        ? scaleFrames(range.length(), stream.rate * pitchSpeed.speedPercent, target.rate * 100, FrameRounding::Up)
        : std::nullopt;
    if (target.rate < 1000 || target.rate > 768000 || stream.channels < 1 || stream.channels > 64
        || frameBytes <= 0 || !frames || *frames > quint64((std::numeric_limits<qint64>::max() - 256) / frameBytes)) {
        error = ClipExportText::tr("The selected output format or clip length is unsupported.");
        return false;
    }
    target.frames = qint64(*frames);
    const auto chunks = preset.retainMetadata ? waveClipMetadata(metadata, stream, target, range, pitchSpeed.speedPercent)
                                              : std::optional<QByteArray>(QByteArray{});
    if (!chunks || *frames > quint64((std::numeric_limits<qint64>::max() - 256 - chunks->size()) / frameBytes)) {
        error = ClipExportText::tr("Could not retain source metadata for this selection.");
        return false;
    }
    const auto header = waveHeader(target, preset.encoding, *chunks);
    if (file.write(header) != header.size()) {
        error = file.errorString();
        return false;
    }
    if (!writeClipAudio(file, source, range, target, preset.encoding, pitchSpeed, canceled, error))
        return false;

    const auto dataBytes = target.frames * frameBytes;
    if (((dataBytes & 1) && !file.putChar('\0')) || !file.flush() || !file.seek(0)) {
        error = file.errorString();
        return false;
    }
    const auto check = readWavePcmLayout(file);
    const auto format = preset.encoding == ClipEncoding::Float32 ? 3 : 1;
    if (check.dataOffset != header.size() || check.dataBytes != dataBytes || check.channels != target.channels
        || check.format != format || check.sampleRate != quint32(target.rate) || check.containerBits != precision(preset.encoding)
        || file.size() != header.size() + dataBytes + (dataBytes & 1)) {
        error = ClipExportText::tr("The exported WAV failed verification.");
        return false;
    }
    return true;
}

} // namespace

bool writeWaveAsset(QFile &stage, const QString &source, ClipPreset preset, TagEncoding fallback, const QString &language,
                    const std::function<bool()> &canceled, QString &error)
{
    auto decoder = openAudio(source, error);
    if (!decoder || canceled())
        return false;
    const auto stream = decoder->stream();
    auto frames = stream.frames;
    if (!stream.exactFrames && stream.channels > 0 && stream.channels <= 64) {
        std::vector<float> samples(4096 * stream.channels);
        frames = 0;
        while (!canceled()) {
            const auto count = decoder->read(frames, samples);
            if (count == 0)
                break;
            if (count < 0 || frames > std::numeric_limits<qint64>::max() - count) {
                error = ClipExportText::tr("Could not read the complete source audio.");
                return false;
            }
            frames += count;
        }
        if (canceled())
            return false;
    }
    const auto metadata = preset.retainMetadata ? mediaProperties(source, fallback, language, true) : MediaProperties{};
    return writeClip(stage, *decoder, {0, frames}, preset, metadata, canceled, error);
}

void exportWaveClips(QPromise<ClipExport> &promise, const QString &source, const QString &directory,
                     const QStringList &names, const QList<FrameRange> &ranges, ClipPreset preset,
                     TagEncoding fallback, const QString &language, PitchSpeedSettings pitchSpeed)
{
    ClipExport result;
    const QDir folder(directory);
    if (directory.isEmpty() || !folder.exists() || ranges.isEmpty() || names.size() != ranges.size()) {
        result.error = ClipExportText::tr("Choose an existing output folder and at least one audio range.");
        promise.addResult(std::move(result));
        return;
    }
    const QFileInfo initial(source);
    const auto sourceSize = initial.size();
    const auto sourceModified = initial.lastModified();
    const auto sourceChanged = initial.metadataChangeTime();
    QString error;
    const auto decoder = openAudio(source, error);
    if (!decoder) {
        result.error = error;
        promise.addResult(std::move(result));
        return;
    }
    const auto metadata = preset.retainMetadata && !promise.isCanceled()
        ? mediaProperties(source, fallback, language, true) : MediaProperties{};

    for (qsizetype index = 0; index < ranges.size(); ++index) {
        if (promise.isCanceled())
            return;
        QTemporaryFile file(folder.filePath(QStringLiteral(".somium-clip-XXXXXX")));
        if (!file.open()) {
            error = file.errorString();
            break;
        }
        if (!writeClip(file, *decoder, ranges.at(index), preset, metadata, [&promise] { return promise.isCanceled(); },
                       error, pitchSpeed))
            break;
        const QFileInfo current(source);
        if (current.size() != sourceSize || current.lastModified() != sourceModified
            || current.metadataChangeTime() != sourceChanged) {
            error = ClipExportText::tr("The source file changed during export.");
            break;
        }
        const auto destination = publishAudioAsset(file, folder, names.at(index), QStringLiteral(".wav"), error);
        if (destination.isEmpty())
            break;
        result.paths.append(destination);
    }
    if (promise.isCanceled())
        return;
    result.error = error;
    promise.addResult(std::move(result));
}

} // namespace somium
