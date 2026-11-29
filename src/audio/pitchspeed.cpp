#include "audio/pitchspeed.h"

#include "audio/frameconversion.h"

#include <signalsmith-stretch/signalsmith-stretch.h>

#include <algorithm>
#include <vector>

namespace somium {
namespace {

constexpr int processFrames = 1024;

template <class Sample>
struct Interleaved {
    struct Channel {
        Sample *samples;
        int stride;

        Sample &operator[](int index) const { return samples[index * stride]; }
    };

    Channel operator[](int channel) const { return {samples + channel, stride}; }

    Sample *samples;
    int stride;
};

} // namespace

PitchSpeedSettings boundedPitchSpeed(PitchSpeedSettings settings)
{
    return {std::clamp(settings.semitones, -24, 24), std::clamp(settings.cents, -99, 99),
            std::clamp(settings.speedPercent, 25, 400)};
}

std::optional<quint64> pitchSpeedFrames(quint64 frames, PitchSpeedSettings settings)
{
    return scaleFrames(frames, boundedPitchSpeed(settings).speedPercent, 100, FrameRounding::Up);
}

struct PitchSpeedProcessor::State {
    State(int rate, int count, PitchSpeedSettings settings)
        : channels(count), speed(settings.speedPercent), minimumAnalysisFrames(std::max(2, rate / 1000))
    {
        stretch.configure(channels, std::max(64, rate * 45 / 1000), std::max(16, rate * 12 / 1000), true);
        stretch.setTransposeSemitones(settings.semitones + settings.cents / 100.0f);
        preRoll = stretch.outputSeekLength(speed / 100.0f);
        input.resize(std::max(preRoll, processFrames * speed / 100 + 1) * channels);
        pending.resize(processFrames * channels);
    }

    bool pull(const Read &source, int frames)
    {
        int copied = 0;
        while (!totalOutput && copied < frames) {
            const auto target = std::span(input).subspan(copied * channels, (frames - copied) * channels);
            const auto count = source(target);
            if (count < 0 || count > frames - copied)
                return false;
            if (count == 0) {
                totalOutput = pitchSpeedFrames(totalInput, {.speedPercent = speed});
                if (!totalOutput)
                    return false;
                break;
            }
            totalInput += count;
            copied += count;
        }
        std::fill(input.begin() + copied * channels, input.begin() + frames * channels, 0.0f);
        return true;
    }

    int prepare(const Read &source)
    {
        const Interleaved<const float> in{input.data(), channels};
        const Interleaved<float> out{pending.data(), channels};
        if (!primed) {
            if (!pull(source, preRoll))
                return -1;
            if (totalOutput && *totalOutput == 0)
                return 0;
            shortClip = totalOutput && totalInput < quint64(minimumAnalysisFrames);
            if (!shortClip)
                stretch.outputSeek(in, preRoll);
            primed = true;
        }
        if (totalOutput && generated == *totalOutput)
            return 0;
        if (!shortClip) {
            const int wanted = processFrames * speed + remainder;
            if (!pull(source, wanted / 100))
                return -1;
            remainder = wanted % 100;
            stretch.process(in, wanted / 100, out, processFrames);
        }
        const auto frames = totalOutput ? std::min<quint64>(processFrames, *totalOutput - generated) : processFrames;
        if (shortClip) {
            for (quint64 index = 0; index < frames; ++index) {
                const auto sourceFrame = std::min((generated + index) * speed / 100, totalInput - 1);
                std::copy_n(input.data() + sourceFrame * channels, channels, pending.data() + index * channels);
            }
        }
        generated += frames;
        pendingCount = static_cast<int>(frames);
        pendingOffset = 0;
        return pendingCount;
    }

    signalsmith::stretch::SignalsmithStretch<float> stretch{0x50A11};
    int channels;
    int speed;
    int minimumAnalysisFrames;
    int preRoll = 0;
    int remainder = 0;
    int pendingOffset = 0;
    int pendingCount = 0;
    bool primed = false;
    bool shortClip = false;
    quint64 generated = 0;
    quint64 totalInput = 0;
    std::optional<quint64> totalOutput;
    std::vector<float> input;
    std::vector<float> pending;
};

PitchSpeedProcessor::PitchSpeedProcessor(int rate, int channels, PitchSpeedSettings settings)
    : state_(std::make_unique<State>(rate, channels, boundedPitchSpeed(settings)))
{
}

PitchSpeedProcessor::~PitchSpeedProcessor() = default;

int PitchSpeedProcessor::read(std::span<float> output, const Read &source)
{
    auto &state = *state_;
    const int capacity = static_cast<int>(output.size() / state.channels);
    int delivered = 0;
    while (delivered < capacity) {
        if (state.pendingOffset == state.pendingCount) {
            const int ready = state.prepare(source);
            if (ready < 0)
                return -1;
            if (ready == 0)
                break;
        }
        const int count = std::min(capacity - delivered, state.pendingCount - state.pendingOffset);
        std::copy_n(state.pending.data() + state.pendingOffset * state.channels, count * state.channels,
                    output.data() + delivered * state.channels);
        delivered += count;
        state.pendingOffset += count;
    }
    return delivered;
}

} // namespace somium
