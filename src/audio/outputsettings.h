#pragma once

#include <QString>

namespace somium {

enum class AudioBackend { Automatic, Qt };

struct AudioOutputSettings
{
    AudioBackend backend = AudioBackend::Automatic;

    bool operator==(const AudioOutputSettings &) const = default;
};

} // namespace somium
