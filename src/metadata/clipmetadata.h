#pragma once

#include "audio/framerange.h"

#include <QByteArray>

#include <optional>

namespace somium {

struct AudioStream;
struct MediaProperties;

std::optional<QByteArray> waveClipMetadata(const MediaProperties &metadata, const AudioStream &source,
                                           const AudioStream &target, FrameRange range, int speedPercent = 100);

} // namespace somium
