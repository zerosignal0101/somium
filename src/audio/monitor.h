#pragma once

#include <array>

namespace somium {

enum class MonitorMode {
    Stereo,
    MonoSum,
    Difference,
    MidSide,
};

enum class MonitorDim {
    Minus12,
    Minus20,
};

struct MonitorSettings {
    MonitorMode mode = MonitorMode::Stereo;
    MonitorDim dimLevel = MonitorDim::Minus12;
    bool invertLeft = false;
    bool invertRight = false;
    bool dimEnabled = false;
    bool crossfeed = false;
    bool directOutput = false;
    int soloChannel = -1;

    bool operator==(const MonitorSettings &) const = default;
};

class MonitorProcessor
{
public:
    void reset(int sampleRate, int channels);
    void configure(MonitorSettings settings);
    std::array<float, 2> process(std::array<float, 2> sample);
    float processDirect(float sample, int channel) const;

private:
    MonitorSettings settings_;
    std::array<float, 2> lowPass_{};
    float lowPassWeight_ = 0;
    float dimGain_ = 1;
    bool stereoOutput_ = true;
};

} // namespace somium
