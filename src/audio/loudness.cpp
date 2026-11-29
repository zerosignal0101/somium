#include "audio/loudness.h"

#include <ebur128.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <shared_mutex>
#include <vector>

namespace somium {
namespace {

constexpr double absoluteGate = -70;
constexpr double relativeRangeGate = 20;
constexpr int binsPerUnit = 10;
constexpr int binCount = 1001;
std::shared_mutex ebur128Constants;

constexpr std::array waveSpeakerTypes{
    EBUR128_LEFT, EBUR128_RIGHT, EBUR128_CENTER, EBUR128_UNUSED,
    EBUR128_LEFT_SURROUND, EBUR128_RIGHT_SURROUND, EBUR128_MpSC, EBUR128_MmSC,
    EBUR128_Mp180, EBUR128_LEFT_SURROUND, EBUR128_RIGHT_SURROUND, EBUR128_Tp000,
    EBUR128_Up030, EBUR128_Up000, EBUR128_Um030, EBUR128_Up135, EBUR128_Up180, EBUR128_Um135,
};

int rangeBin(double loudness)
{
    return std::clamp(static_cast<int>(std::lround((loudness - absoluteGate) * binsPerUnit)), 0, binCount - 1);
}

} // namespace

struct LoudnessMeter::State {
    State(int rate, int channelCount, quint32 speakerMask)
        : channels(channelCount), hop(static_cast<unsigned>((rate + 5) / 10)), untilHop(hop),
          correlationWindow(channels == 2 ? 4 * hop : 0)
    {
        const std::unique_lock lock(ebur128Constants);
        meter = ebur128_init(channels, rate, EBUR128_MODE_I | EBUR128_MODE_S
                            | EBUR128_MODE_TRUE_PEAK | EBUR128_MODE_HISTOGRAM);
        if (!meter || channels <= 2)
            return;
        for (int channel = 0; channel < channels; ++channel) {
            const auto speaker = std::countr_zero(speakerMask);
            ebur128_set_channel(meter, channel, waveSpeakerTypes[speaker]);
            speakerMask &= speakerMask - 1;
        }
    }

    ~State()
    {
        if (meter)
            ebur128_destroy(&meter);
    }

    void captureRange()
    {
        double loudness = 0;
        if (ebur128_loudness_shortterm(meter, &loudness) != EBUR128_SUCCESS || loudness < absoluteGate
            || !std::isfinite(loudness))
            return;
        ++rangeCounts[rangeBin(loudness)];
        ++rangeBlocks;
        rangeEnergy += std::pow(10.0, loudness / 10);
    }

    double range() const
    {
        if (completedHops < 30)
            return std::numeric_limits<double>::quiet_NaN();
        if (rangeBlocks == 0)
            return 0;

        const auto gate = std::max(absoluteGate, 10 * std::log10(rangeEnergy / rangeBlocks) - relativeRangeGate);
        const auto first = rangeBin(gate);
        std::uint64_t blocks = 0;
        for (int bin = first; bin < binCount; ++bin)
            blocks += rangeCounts[bin];
        const auto percentileBin = [&](double fraction) {
            const auto rank = static_cast<std::uint64_t>(std::lround(fraction * (blocks - 1)));
            std::uint64_t cumulative = 0;
            for (int bin = first; bin < binCount; ++bin) {
                cumulative += rangeCounts[bin];
                if (cumulative > rank)
                    return bin;
            }
            return first;
        };
        return blocks == 0 ? 0 : (percentileBin(0.95) - percentileBin(0.10)) / double(binsPerUnit);
    }

    void captureCorrelation(std::span<const float> samples)
    {
        for (std::size_t index = 0; index < samples.size(); index += 2) {
            auto &old = correlationWindow[correlationWrite];
            const double left = samples[index];
            const double right = samples[index + 1];
            const double oldLeft = old[0];
            const double oldRight = old[1];
            leftEnergy += left * left - oldLeft * oldLeft;
            rightEnergy += right * right - oldRight * oldRight;
            crossEnergy += left * right - oldLeft * oldRight;
            old = {samples[index], samples[index + 1]};
            if (++correlationWrite == correlationWindow.size())
                correlationWrite = 0;
        }
    }

    void measure()
    {
        if (completedHops >= 4) {
            ebur128_loudness_momentary(meter, &reading.momentary);
            ebur128_loudness_global(meter, &reading.integrated);
            reading.correlation = std::numeric_limits<double>::quiet_NaN();
            const auto floorEnergy = 1e-12 * correlationWindow.size();
            if (leftEnergy > floorEnergy && rightEnergy > floorEnergy)
                reading.correlation = std::clamp(crossEnergy / std::sqrt(leftEnergy * rightEnergy), -1.0, 1.0);
        }
        if (completedHops >= 30) {
            ebur128_loudness_shortterm(meter, &reading.shortTerm);
            reading.range = range();
            reading.rangeStable = completedHops >= 600;
        }
        measureTruePeak();
    }

    void measureTruePeak()
    {
        double peak = 0;
        for (int channel = 0; channel < channels; ++channel) {
            double value = 0;
            if (ebur128_true_peak(meter, channel, &value) == EBUR128_SUCCESS)
                peak = std::max(peak, value);
        }
        reading.truePeak = peak > 0 ? 20 * std::log10(peak) : -std::numeric_limits<double>::infinity();
    }

    ebur128_state *meter = nullptr;
    int channels;
    unsigned hop;
    unsigned untilHop;
    std::uint64_t completedHops = 0;
    LoudnessFrame reading;
    std::array<std::uint64_t, binCount> rangeCounts{};
    std::uint64_t rangeBlocks = 0;
    double rangeEnergy = 0;
    std::vector<std::array<float, 2>> correlationWindow;
    std::size_t correlationWrite = 0;
    double leftEnergy = 0;
    double rightEnergy = 0;
    double crossEnergy = 0;
};

LoudnessMeter::LoudnessMeter(int sampleRate, int channels, quint32 speakerMask)
{
    const bool hasKnownLayout = channels > 2 && speakerMask < (1u << waveSpeakerTypes.size())
        && std::popcount(speakerMask) == channels;
    if (sampleRate >= 8000 && sampleRate <= 768000 && (channels == 1 || channels == 2 || hasKnownLayout))
        state_ = std::make_unique<State>(sampleRate, channels, speakerMask);
}

LoudnessMeter::~LoudnessMeter() = default;

void LoudnessMeter::add(std::span<const float> interleaved)
{
    if (!state_ || !state_->meter)
        return;
    const std::shared_lock lock(ebur128Constants);
    auto &state = *state_;
    auto frames = interleaved.size() / state.channels;
    while (frames > 0) {
        const auto count = std::min<std::size_t>(frames, state.untilHop);
        const auto samples = interleaved.first(count * state.channels);
        if (ebur128_add_frames_float(state.meter, samples.data(), count) != EBUR128_SUCCESS)
            return;
        if (state.channels == 2)
            state.captureCorrelation(samples);
        state.untilHop -= static_cast<unsigned>(count);
        if (state.untilHop == 0) {
            ++state.completedHops;
            state.untilHop = state.hop;
            if (state.completedHops >= 30)
                state.captureRange();
            state.measure();
        }
        interleaved = interleaved.subspan(samples.size());
        frames -= count;
    }
}

LoudnessFrame LoudnessMeter::snapshot() const
{
    if (!state_ || !state_->meter)
        return {};
    return state_->reading;
}

LoudnessFrame LoudnessMeter::finish()
{
    if (!state_ || !state_->meter || (state_->completedHops == 0 && state_->untilHop == state_->hop))
        return snapshot();
    const std::shared_lock lock(ebur128Constants);
    if (state_->untilHop != state_->hop)
        state_->measure();
    if (std::isfinite(state_->reading.truePeak)) {
        constexpr int flushFrames = 32;
        constexpr std::array<float, flushFrames * waveSpeakerTypes.size()> silence{};
        ebur128_add_frames_float(state_->meter, silence.data(), flushFrames);
        state_->measureTruePeak();
    }
    return state_->reading;
}

} // namespace somium
