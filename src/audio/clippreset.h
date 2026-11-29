#pragma once

namespace somium {

enum class ClipEncoding { Pcm16, Pcm24, Float32 };
enum class ClipChannels { Source, Mono, Stereo };

struct ClipPreset
{
    ClipEncoding encoding = ClipEncoding::Pcm24;
    int sampleRate = 0;
    ClipChannels channels = ClipChannels::Source;
    bool retainMetadata = false;

    bool operator==(const ClipPreset &) const = default;
};

} // namespace somium
