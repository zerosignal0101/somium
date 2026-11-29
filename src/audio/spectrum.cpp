#include "audio/spectrum.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <numbers>
#include <vector>

namespace somium {
namespace {

using Complex = std::complex<double>;

void fft(std::span<Complex> values)
{
    const auto count = values.size();
    for (size_t index = 1, reversed = 0; index < count; ++index) {
        size_t bit = count >> 1;
        while (reversed & bit) {
            reversed ^= bit;
            bit >>= 1;
        }
        reversed ^= bit;
        if (index < reversed)
            std::swap(values[index], values[reversed]);
    }

    for (size_t length = 2; length <= count; length *= 2) {
        const auto step = std::polar(1.0, -2 * std::numbers::pi / length);
        const auto half = length / 2;
        for (size_t block = 0; block < count; block += length) {
            Complex phase = 1;
            for (size_t index = block; index < block + half; ++index) {
                const auto first = values[index];
                const auto second = values[index + half] * phase;
                values[index] = first + second;
                values[index + half] = first - second;
                phase *= step;
            }
        }
    }
}

} // namespace

double SpectrumFrame::binHz() const
{
    return fftSize > 0 ? double(sampleRate) / fftSize : 0;
}

float SpectrumFrame::peakPower(double lowerHz, double upperHz) const
{
    const auto spacing = binHz();
    if (spacing <= 0 || power.size() < 2 || lowerHz > upperHz || !std::isfinite(lowerHz)
        || !std::isfinite(upperHz) || upperHz <= 0 || lowerHz > sampleRate * 0.5)
        return 0;
    const auto first = qBound<qsizetype>(1, qsizetype(std::ceil(qMax(0.0, lowerHz) / spacing)), power.size() - 1);
    const auto last = upperHz >= sampleRate * 0.5 ? power.size() - 1 : qsizetype(std::ceil(upperHz / spacing)) - 1;
    if (first > last) {
        const auto position = (lowerHz * 0.5 + upperHz * 0.5) / spacing;
        const auto bin = qsizetype(qBound(1.0, position, double(power.size() - 1)));
        const auto next = qMin(bin + 1, power.size() - 1);
        return std::lerp(power.at(bin), power.at(next), float(qBound(0.0, position - bin, 1.0)));
    }
    return *std::max_element(power.cbegin() + first, power.cbegin() + last + 1);
}

int spectrumWindowSize(int sampleRate)
{
    return int(std::bit_ceil(unsigned(qBound(256, sampleRate / 3, 131072))));
}

SpectrumFrame analyzeSpectrum(std::span<const float> interleaved, int sampleRate, int channels)
{
    if (sampleRate <= 0 || channels < 1 || interleaved.size() % channels != 0)
        return {};
    const auto size = spectrumWindowSize(sampleRate);
    const auto frames = qMin<size_t>(size, interleaved.size() / channels);
    if (frames < 4)
        return {};
    interleaved = interleaved.last(frames * channels);
    std::vector<double> window(frames);
    double coherentGain = 0;
    for (size_t index = 0; index < frames; ++index) {
        window[index] = 0.5 - 0.5 * std::cos(2 * std::numbers::pi * index / (frames - 1));
        coherentGain += window[index];
    }

    SpectrumFrame result{sampleRate, size, QList<float>(size / 2 + 1)};
    std::vector<Complex> values(size);
    for (int channel = 0; channel < channels; ++channel) {
        for (size_t index = 0; index < frames; ++index) {
            const auto sample = interleaved[index * channels + channel];
            values[index] = std::isfinite(sample) ? sample * window[index] : 0.0;
        }
        std::fill(values.begin() + frames, values.end(), 0.0);
        fft(values);
        for (qsizetype bin = 0; bin < result.power.size(); ++bin) {
            const auto scale = (bin == 0 || bin == size / 2 ? 1 : 2) / coherentGain;
            result.power[bin] += float(std::norm(values[bin] * scale) / channels);
        }
    }
    return result;
}

double noteFrequency(int midiNote)
{
    return 440 * std::exp2((midiNote - 69.0) / 12);
}

} // namespace somium
