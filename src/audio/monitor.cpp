#include "audio/monitor.h"

#include <cmath>
#include <numbers>

namespace somium {

void MonitorProcessor::reset(int sampleRate, int channels)
{
    constexpr float cutoffHz = 700;
    lowPassWeight_ = -std::expm1(-2 * std::numbers::pi_v<float> * cutoffHz / sampleRate);
    lowPass_ = {};
    stereoOutput_ = channels == 2;
}

void MonitorProcessor::configure(MonitorSettings settings)
{
    if (settings.mode != settings_.mode || settings.crossfeed != settings_.crossfeed
        || settings.invertLeft != settings_.invertLeft || settings.invertRight != settings_.invertRight
        || settings.soloChannel != settings_.soloChannel)
        lowPass_ = {};
    settings_ = settings;
    const int decibels = settings.dimLevel == MonitorDim::Minus20 ? -20 : -12;
    dimGain_ = settings.dimEnabled ? std::pow(10.0f, decibels / 20.0f) : 1;
}

std::array<float, 2> MonitorProcessor::process(std::array<float, 2> sample)
{
    if (settings_.invertLeft)
        sample[0] = -sample[0];
    if (settings_.invertRight)
        sample[1] = -sample[1];

    const float mid = sample[0] * 0.5f + sample[1] * 0.5f;
    const float side = sample[0] * 0.5f - sample[1] * 0.5f;
    switch (settings_.mode) {
    case MonitorMode::Stereo:
        if (!stereoOutput_) {
            sample = {mid, mid};
        } else if (settings_.crossfeed) {
            constexpr float oppositeChannelGain = 0.18f;
            lowPass_[0] = std::lerp(lowPass_[0], sample[0], lowPassWeight_);
            lowPass_[1] = std::lerp(lowPass_[1], sample[1], lowPassWeight_);
            sample = {std::lerp(sample[0], lowPass_[1], oppositeChannelGain),
                      std::lerp(sample[1], lowPass_[0], oppositeChannelGain)};
        }
        break;
    case MonitorMode::MonoSum:
        sample = {mid, mid};
        break;
    case MonitorMode::Difference:
        sample = {side, side};
        break;
    case MonitorMode::MidSide:
        sample = {mid, stereoOutput_ ? side : mid};
        break;
    }
    return {sample[0] * dimGain_, sample[1] * dimGain_};
}

float MonitorProcessor::processDirect(float sample, int channel) const
{
    const bool inverted = (channel == 0 && settings_.invertLeft) || (channel == 1 && settings_.invertRight);
    return (inverted ? -sample : sample) * dimGain_;
}

} // namespace somium
