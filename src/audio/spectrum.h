#pragma once

#include <QList>

#include <span>

namespace somium {

struct SpectrumFrame
{
    int sampleRate = 0;
    int fftSize = 0;
    QList<float> power;

    double binHz() const;
    float peakPower(double lowerHz, double upperHz) const;
};

int spectrumWindowSize(int sampleRate);
SpectrumFrame analyzeSpectrum(std::span<const float> interleaved, int sampleRate, int channels);
double noteFrequency(int midiNote);

} // namespace somium
