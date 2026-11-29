#pragma once

#include <QString>

namespace somium {

enum class AudioBackend { Automatic, Qt, PipeWire, Alsa, Jack };

struct AudioOutputSettings
{
    AudioBackend backend = AudioBackend::Automatic;
    QString alsaPcm{};

    bool operator==(const AudioOutputSettings &) const = default;
};

} // namespace somium
