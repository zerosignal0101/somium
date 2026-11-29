#pragma once

#include <QtTypes>

namespace somium {

enum class LoopScale
{
    Unspecified,
    Minor,
    Major,
    Both
};

struct LoopMetadata
{
    bool available = false;
    bool oneShot = false;
    int rootNote = -1;
    quint32 beats = 0;
    quint16 numerator = 0;
    quint16 denominator = 0;
    double bpm = 0;
    LoopScale scale = LoopScale::Unspecified;
};

} // namespace somium
