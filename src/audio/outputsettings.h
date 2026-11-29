#pragma once

#include <QString>

namespace somium {

enum class AudioBackend { Automatic, Qt, PipeWire, Alsa, Jack, WasapiShared, WasapiExclusive, DirectSound, Asio };

struct AudioOutputSettings
{
    AudioBackend backend = AudioBackend::Automatic;
    QString alsaPcm{};
    QString asioDriver{};

    bool operator==(const AudioOutputSettings &) const = default;
};

} // namespace somium
