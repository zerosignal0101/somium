#pragma once

#include <QtTypes>

namespace somium {

enum class WaveformSnap { Off, ZeroCrossing, Transient };

struct FrameRange
{
    qint64 first = 0;
    qint64 end = 0;

    bool valid() const { return first >= 0 && end > first; }
    qint64 length() const { return end - first; }
    bool operator==(const FrameRange &) const = default;
};

} // namespace somium
