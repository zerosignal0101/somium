#include "audio/peaks.h"

#include "audio/decoder.h"
#include "audio/midifile.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QSaveFile>

#include <cmath>
#include <limits>
#include <vector>

namespace somium {
namespace {

constexpr int maxBins = 4096;
constexpr int maxChannels = 64;
constexpr qint64 cacheBudget = 128 * 1024 * 1024;
constexpr quint32 cacheVersion = 0x534f4d03;

QByteArray revision(const QFileInfo &file)
{
    QByteArray identity;
    QDataStream stream(&identity, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_0);
    stream << file.absoluteFilePath() << file.size() << file.lastModified().toMSecsSinceEpoch()
           << file.metadataChangeTime().toMSecsSinceEpoch() << file.birthTime().toMSecsSinceEpoch()
           << cacheVersion << maxBins;
    if (isMidiPath(file.fileName()))
        stream << midiSoundFontRevision();
    else if (const auto suffix = file.suffix().toCaseFolded(); suffix == u"dsf" || suffix == u"ape")
        stream << quint32(1);
    return QCryptographicHash::hash(identity, QCryptographicHash::Sha256).toHex();
}

WaveformPeaks load(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};

    QDataStream stream(&file);
    stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
    quint32 version = 0;
    WaveformPeaks waveform;
    stream >> version >> waveform.channels >> waveform.bins >> waveform.duration >> waveform.sampleRate
           >> waveform.frames.end >> waveform.framesPerBin;
    if (version != cacheVersion || waveform.channels < 1 || waveform.channels > maxChannels
        || waveform.bins < 1 || waveform.bins > maxBins || waveform.duration < 0
        || waveform.sampleRate < 1 || !waveform.frames.valid() || waveform.framesPerBin < 0
        || file.bytesAvailable() != waveform.channels * waveform.bins * 2 * qsizetype(sizeof(float)))
        return {};
    waveform.ranges.resize(waveform.channels * waveform.bins);
    for (auto &range : waveform.ranges) {
        stream >> range.low >> range.high;
        if (!std::isfinite(range.low) || !std::isfinite(range.high) || range.low > range.high)
            return {};
    }
    if (stream.status() != QDataStream::Ok)
        return {};
    file.close();
    if (file.open(QIODevice::ReadWrite))
        file.setFileTime(QDateTime::currentDateTimeUtc(), QFileDevice::FileModificationTime);
    return waveform;
}

void save(const QDir &directory, const QString &path, const WaveformPeaks &waveform)
{
    if (!QDir().mkpath(directory.absolutePath()))
        return;
    QLockFile lock(directory.filePath(QStringLiteral("peaks.lock")));
    if (!lock.tryLock(0))
        return;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return;
    QDataStream stream(&file);
    stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
    stream << cacheVersion << waveform.channels << waveform.bins << waveform.duration << waveform.sampleRate
           << waveform.frames.end << waveform.framesPerBin;
    for (const auto &range : waveform.ranges)
        stream << range.low << range.high;
    if (stream.status() != QDataStream::Ok || !file.commit())
        return;

    qint64 bytes = 0;
    const auto entries = directory.entryInfoList({QStringLiteral("*.peaks")}, QDir::Files, QDir::Time);
    for (const auto &entry : entries) {
        bytes += entry.size();
        if (bytes > cacheBudget) {
            QFile::remove(entry.absoluteFilePath());
            bytes -= entry.size();
        }
    }
}

void addSamples(WaveformPeaks &waveform, const AudioStream &info, qint64 first, int count,
                std::span<const float> samples, qint64 &binWidth)
{
    for (int frame = 0; frame < count; ++frame) {
        const auto position = first + frame;
        if (binWidth > 0 && position / binWidth >= waveform.bins) {
            const auto middle = waveform.bins / 2;
            for (int bin = 0; bin < middle; ++bin) {
                for (int channel = 0; channel < waveform.channels; ++channel) {
                    auto &target = waveform.ranges[bin * waveform.channels + channel];
                    const auto &left = waveform.ranges[(2 * bin) * waveform.channels + channel];
                    const auto &right = waveform.ranges[(2 * bin + 1) * waveform.channels + channel];
                    target = {qMin(left.low, right.low), qMax(left.high, right.high)};
                }
            }
            std::fill(waveform.ranges.begin() + middle * waveform.channels, waveform.ranges.end(), Peak{});
            binWidth *= 2;
        }
        const int bin = binWidth > 0 ? static_cast<int>(position / binWidth)
            : qMin(waveform.bins - 1, static_cast<int>((position - waveform.frames.first)
                 * (double(waveform.bins) / waveform.frames.length())));
        for (int channel = 0; channel < waveform.channels; ++channel) {
            auto &peak = waveform.ranges[bin * waveform.channels + channel];
            const auto sample = samples[frame * info.channels + channel];
            peak.low = qMin(peak.low, sample);
            peak.high = qMax(peak.high, sample);
        }
    }
}

qint64 addRange(QPromise<WaveformPeaks> &promise, AudioDecoder &decoder, WaveformPeaks &waveform,
                const AudioStream &info, qint64 first, qint64 end, std::span<float> samples, qint64 &binWidth)
{
    while (first < end && !promise.isCanceled()) {
        const auto count = qMin<qint64>(end - first, samples.size() / info.channels);
        const auto read = decoder.read(first, samples.first(count * info.channels));
        if (read <= 0)
            return read < 0 ? -1 : first;
        addSamples(waveform, info, first, read, samples, binWidth);
        first += read;
    }
    return promise.isCanceled() ? -1 : first;
}

qint64 snapPoint(AudioDecoder &decoder, qint64 position, WaveformSnap mode)
{
    const auto info = decoder.stream();
    if (position <= 0 || position >= info.frames)
        return position;

    const auto transient = mode == WaveformSnap::Transient;
    const auto radius = qMax(1, info.rate / (transient ? 40 : 100));
    const auto window = transient ? qMax(1, info.rate / 1000) : 1;
    const auto first = qMax<qint64>(0, position - radius - window);
    const auto end = position + qMin<qint64>(info.frames - position, radius + window);
    std::vector<float> samples((end - first) * info.channels);
    qint64 available = 0;
    while (first + available < end) {
        const auto read = decoder.read(first + available, std::span(samples).subspan(available * info.channels));
        if (read <= 0)
            break;
        available += read;
    }
    if (available < window * 2)
        return position;

    std::vector<double> energy;
    if (transient) {
        energy.resize(available + 1);
        for (qint64 frame = 0; frame < available; ++frame) {
            double sum = 0;
            for (int channel = 0; channel < info.channels; ++channel)
                sum += std::abs(samples[frame * info.channels + channel]);
            energy[frame + 1] = energy[frame] + sum;
        }
    }

    auto best = position;
    double bestScore = transient ? 0.02 : -std::numeric_limits<double>::infinity();
    const auto center = position - first;
    const auto limit = qMin<qint64>(center + radius, available - window);
    for (auto frame = qMax<qint64>(window, center - radius); frame <= limit; ++frame) {
        const auto distance = std::abs(center - frame) / double(radius);
        double score;
        if (transient) {
            const auto before = energy[frame] - energy[frame - window];
            const auto after = energy[frame + window] - energy[frame];
            score = (after - before) / (window * info.channels) / (1 + distance);
        } else {
            bool crosses = false;
            double amplitude = 0;
            for (int channel = 0; channel < info.channels; ++channel) {
                const auto before = samples[(frame - 1) * info.channels + channel];
                const auto after = samples[frame * info.channels + channel];
                crosses = crosses || (before < 0 && after >= 0) || (before > 0 && after <= 0)
                    || (before == 0 && after != 0);
                amplitude += std::abs(before) + std::abs(after);
            }
            if (!crosses)
                continue;
            score = -distance - amplitude / info.channels;
        }
        if (score > bestScore) {
            best = first + frame;
            bestScore = score;
        }
    }
    return best;
}

} // namespace

void extractPeaks(QPromise<WaveformPeaks> &promise, const QString &path, const QString &directory)
{
    const auto stamp = revision(QFileInfo(path));
    const QDir cache(directory);
    const auto cachePath = cache.filePath(QString::fromLatin1(stamp) + QStringLiteral(".peaks"));
    if (auto cached = load(cachePath); cached.bins > 0) {
        promise.addResult(std::move(cached));
        return;
    }
    QString error;
    auto decoder = openAudio(path, error);
    if (!decoder || promise.isCanceled())
        return;
    const auto info = decoder->stream();
    const int bins = info.exactFrames ? static_cast<int>(qMin<qint64>(maxBins, info.frames)) : maxBins;
    WaveformPeaks waveform{QList<Peak>(bins * info.channels), info.channels, bins, info.durationMs(),
                           info.rate, {0, info.frames}};
    std::vector<float> samples(4096 * info.channels);
    qint64 binWidth = info.exactFrames ? 0 : 1 + (info.frames - 1) / maxBins;
    const bool sparsePreview = info.frames > qint64(info.rate) * 20 && decoder->supportsSparsePreview();

    if (sparsePreview) {
        constexpr int previewBins = 512;
        WaveformPeaks preview{QList<Peak>(previewBins * info.channels), info.channels, previewBins, info.durationMs(),
                             info.rate, {0, info.frames}};
        for (int bin = 0; bin < previewBins; ++bin) {
            const auto first = (info.frames / previewBins) * bin + (info.frames % previewBins) * bin / previewBins;
            if (addRange(promise, *decoder, preview, info, first, first + 512, samples, binWidth) != first + 512)
                break;
            if (bin == previewBins - 1)
                promise.addResult(std::move(preview));
        }
    }

    const auto updateEvery = qMax<qint64>(info.frames / 8, qint64(info.rate) * 5);
    const auto limit = info.exactFrames ? info.frames : std::numeric_limits<qint64>::max() / 2;
    qint64 offset = 0;
    while (offset < limit) {
        const auto end = offset + qMin(updateEvery, limit - offset);
        offset = addRange(promise, *decoder, waveform, info, offset, end, samples, binWidth);
        if (offset < 0)
            return;
        if (offset < end)
            break;
        if (info.exactFrames && !sparsePreview && end < info.frames)
            promise.addResult(waveform);
    }
    if (offset == 0)
        return;
    if (binWidth > 0) {
        waveform.bins = static_cast<int>(1 + (offset - 1) / binWidth);
        waveform.ranges.resize(waveform.bins * waveform.channels);
    }
    waveform.duration = decoder->stream().durationMs();
    waveform.frames.end = offset;
    waveform.framesPerBin = binWidth;
    for (auto &range : waveform.ranges) {
        if (!std::isfinite(range.low))
            range = {0, 0};
    }
    promise.addResult(waveform);
    if (!promise.isCanceled() && revision(QFileInfo(path)) == stamp)
        save(cache, cachePath, waveform);
}

void extractDetailPeaks(QPromise<WaveformPeaks> &promise, const QString &path, FrameRange range)
{
    if (!range.valid() || promise.isCanceled())
        return;
    QString error;
    const auto decoder = openAudio(path, error);
    if (!decoder || promise.isCanceled())
        return;
    const auto info = decoder->stream();
    if (info.exactFrames)
        range.end = qMin(range.end, info.frames);
    if (!range.valid())
        return;

    const int bins = static_cast<int>(qMin<qint64>(maxBins, range.length()));
    WaveformPeaks detail{QList<Peak>(bins * info.channels), info.channels, bins, info.durationMs(), info.rate, range};
    std::vector<float> samples(4096 * info.channels);
    qint64 binWidth = 0;
    const auto finish = addRange(promise, *decoder, detail, info, range.first, range.end, samples, binWidth);
    if (finish == range.end)
        promise.addResult(std::move(detail));
}

void snapWaveformPoints(QPromise<QList<qint64>> &promise, const QString &path, QList<qint64> points, WaveformSnap mode)
{
    if (mode == WaveformSnap::Off || promise.isCanceled())
        return;
    QString error;
    const auto decoder = openAudio(path, error);
    if (!decoder)
        return;
    for (auto &position : points) {
        if (promise.isCanceled())
            return;
        position = snapPoint(*decoder, position, mode);
    }
    if (!promise.isCanceled())
        promise.addResult(std::move(points));
}

} // namespace somium
