#pragma once

#include <QtTypes>

#include <functional>
#include <memory>
#include <optional>
#include <span>

namespace somium {

struct PitchSpeedSettings {
    int semitones = 0;
    int cents = 0;
    int speedPercent = 100;

    bool operator==(const PitchSpeedSettings &) const = default;
    bool active() const { return *this != PitchSpeedSettings{}; }
};

PitchSpeedSettings boundedPitchSpeed(PitchSpeedSettings settings);
std::optional<quint64> pitchSpeedFrames(quint64 frames, PitchSpeedSettings settings);

class PitchSpeedProcessor
{
public:
    using Read = std::function<int(std::span<float>)>;

    PitchSpeedProcessor(int rate, int channels, PitchSpeedSettings settings);
    ~PitchSpeedProcessor();

    int read(std::span<float> output, const Read &source);

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace somium
