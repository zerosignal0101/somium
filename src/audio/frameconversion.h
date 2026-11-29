#pragma once

#include <QtTypes>

#include <limits>
#include <optional>

namespace somium {

enum class FrameRounding { Nearest, Up };

inline std::optional<quint64> scaleFrames(quint64 frames, int sourceRate, int targetRate, FrameRounding rounding)
{
    if (sourceRate <= 0 || targetRate <= 0)
        return std::nullopt;
    const auto fraction = frames % sourceRate * targetRate;
    const auto bias = rounding == FrameRounding::Up ? sourceRate - 1 : sourceRate / 2;
    const auto tail = (fraction + bias) / sourceRate;
    const auto groups = frames / sourceRate;
    if (groups > (std::numeric_limits<quint64>::max() - tail) / targetRate)
        return std::nullopt;
    return groups * targetRate + tail;
}

} // namespace somium
