#pragma once

#include <QMap>
#include <QString>

namespace somium {

enum class AudioBackend { Automatic, Qt, PipeWire, Alsa, Jack, WasapiShared, WasapiExclusive, DirectSound, Asio };

struct AudioOutputSettings
{
    AudioBackend backend = AudioBackend::Automatic;
    // The device each backend should open. Choices are kept per backend so
    // visiting another backend and coming back does not forget one, and a
    // missing entry asks for that backend's own default device.
    QMap<AudioBackend, QString> devices{};

    QString device(AudioBackend target) const { return devices.value(target); }
    void setDevice(AudioBackend target, const QString &name)
    {
        if (name.isEmpty())
            devices.remove(target);
        else
            devices.insert(target, name);
    }

    bool operator==(const AudioOutputSettings &) const = default;
};

} // namespace somium
