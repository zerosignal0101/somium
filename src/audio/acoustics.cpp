#include "audio/acoustics.h"

#include "audio/decoder.h"
#include "audio/loudness.h"
#include "audio/spectrum.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace somium {
namespace {

constexpr std::array<double, 7> edges{80, 160, 320, 640, 1280, 2560, 5120};

int readWindow(AudioDecoder &decoder, qint64 offset, std::span<float> buffer, int channels,
               const std::function<bool()> &canceled)
{
    int frames = 0;
    while (!buffer.empty() && (!canceled || !canceled())) {
        const int read = decoder.read(offset + frames, buffer);
        if (read <= 0)
            break;
        frames += read;
        buffer = buffer.subspan(read * channels);
    }
    return frames;
}

bool matchesLoopBoundary(AudioDecoder &decoder, const AudioStream &info, const std::function<bool()> &canceled)
{
    if (!decoder.supportsSparsePreview() || info.frames < info.rate / 8)
        return false;
    const int window = qBound(32, info.rate / 50, 4096);
    std::vector<float> first(window * info.channels), last(first.size());
    if (info.frames < window * 2 || readWindow(decoder, 0, first, info.channels, canceled) != window
        || readWindow(decoder, info.frames - window, last, info.channels, canceled) != window)
        return false;
    double energy = 0;
    double difference = 0;
    double slopes = 0;
    double discontinuity = 0;
    for (size_t index = 0; index < first.size(); ++index) {
        const double front = first[index];
        const double end = last[index];
        if (!std::isfinite(front) || !std::isfinite(end))
            return false;
        energy += front * front + end * end;
        difference += (front - end) * (front - end);
    }
    for (int channel = 0; channel < info.channels; ++channel) {
        const double end = last[last.size() - info.channels + channel];
        const double begin = first[channel];
        const double frontSlope = first[info.channels + channel] - begin;
        const double endSlope = end - last[last.size() - 2 * info.channels + channel];
        slopes += frontSlope * frontSlope + endSlope * endSlope;
        discontinuity += (end - begin) * (end - begin);
    }
    return energy / first.size() > 1e-6 && difference < 0.3 * energy && discontinuity <= 4.0 * slopes + 1e-10;
}

} // namespace

std::optional<AcousticFeatures> analyzeAcoustics(const QString &path, const std::function<bool()> &canceled)
{
    QString error;
    auto decoder = openAudio(path, error);
    if (!decoder)
        return std::nullopt;
    const auto info = decoder->stream();
    if (info.frames < 4 || info.rate < 1000 || info.rate > 768000 || info.channels < 1 || info.channels > 64)
        return std::nullopt;

    const auto window = std::min<qint64>(info.frames, info.rate / 6);
    const auto count = std::clamp<qint64>(info.frames / window, 1, 6);
    const auto last = decoder->supportsSparsePreview() ? info.frames - window : (count - 1) * window;
    std::vector<float> samples(window * info.channels);
    LoudnessMeter meter(info.rate, info.channels, info.speakerMask);
    AcousticFeatures result;
    result.durationSeconds = double(info.frames) / info.rate;
    double frequencySum = 0;
    double energy = 0;
    double squareSum = 0;
    qint64 sampleCount = 0;
    for (qint64 index = 0; index < count; ++index) {
        if (canceled && canceled())
            return std::nullopt;
        const auto offset = count > 1 ? qint64(double(last) * index / (count - 1)) : 0;
        const auto frames = readWindow(*decoder, offset, samples, info.channels, canceled);
        if (frames < 4)
            continue;
        const auto block = std::span<float>(samples).first(frames * info.channels);
        for (float &sample : block) {
            if (!std::isfinite(sample))
                sample = 0;
            sample = std::clamp(sample, -8.0f, 8.0f);
            squareSum += double(sample) * sample;
        }
        sampleCount += block.size();
        meter.add(block);
        const auto spectrum = analyzeSpectrum(block, info.rate, info.channels);
        const auto spacing = spectrum.binHz();
        size_t band = 0;
        for (qsizetype bin = 1; bin < spectrum.power.size(); ++bin) {
            const auto frequency = bin * spacing;
            while (band < edges.size() && frequency >= edges[band])
                ++band;
            const auto power = spectrum.power.at(bin);
            result.bands[band] += power;
            frequencySum += frequency * power;
            energy += power;
        }
    }
    if ((canceled && canceled()) || sampleCount == 0 || energy <= 1e-12)
        return std::nullopt;
    for (auto &band : result.bands)
        band /= energy;
    result.centroidHz = frequencySum / energy;
    result.loudness = meter.finish().integrated;
    if (!std::isfinite(result.loudness))
        result.loudness = 10 * std::log10(qMax(1e-10, squareSum / sampleCount));
    result.loopable = matchesLoopBoundary(*decoder, info, canceled);
    return canceled && canceled() ? std::nullopt : std::optional{result};
}

QStringList acousticKeywords(const AcousticFeatures &features)
{
    QStringList tags;
    if (features.centroidHz < 500)
        tags.append(QStringLiteral("dark"));
    else if (features.centroidHz >= 2500)
        tags.append(QStringLiteral("bright"));
    if (features.loudness <= -35)
        tags.append(QStringLiteral("quiet"));
    else if (features.loudness >= -18)
        tags.append(QStringLiteral("loud"));
    if (features.loopable)
        tags.append(QStringLiteral("loopable"));
    return tags;
}

double acousticDistance(const AcousticFeatures &reference, const AcousticFeatures &candidate)
{
    double spectral = 0;
    for (size_t index = 0; index < reference.bands.size(); ++index)
        spectral += std::abs(std::sqrt(reference.bands[index]) - std::sqrt(candidate.bands[index]));
    const auto frequency = std::abs(std::log2((reference.centroidHz + 80) / (candidate.centroidHz + 80)));
    const auto duration = std::abs(std::log2((reference.durationSeconds + 0.1) / (candidate.durationSeconds + 0.1)));
    const auto loudness = std::abs(reference.loudness - candidate.loudness);
    return spectral + 0.25 * qMin(5.0, frequency) + 0.08 * qMin(5.0, duration) + 0.008 * qMin(30.0, loudness)
        + (reference.loopable == candidate.loopable ? 0 : 0.07);
}

} // namespace somium
