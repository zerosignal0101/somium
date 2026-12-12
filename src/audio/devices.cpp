#include "audio/devices.h"

#include <QCoreApplication>
#include <QDir>
#include <QLibrary>

namespace somium {
namespace {

constexpr auto listEntry = "somium_list_output_devices";

} // namespace

QString outputModuleName(AudioBackend backend)
{
    switch (backend) {
    case AudioBackend::Alsa: return QStringLiteral("somium_alsa");
    case AudioBackend::Jack: return QStringLiteral("somium_jack");
    case AudioBackend::PipeWire: return QStringLiteral("somium_pipewire");
    case AudioBackend::WasapiShared:
    case AudioBackend::WasapiExclusive: return QStringLiteral("somium_wasapi");
    case AudioBackend::DirectSound: return QStringLiteral("somium_directsound");
    case AudioBackend::Asio: return QStringLiteral("somium_asio");
    case AudioBackend::Automatic:
    case AudioBackend::Qt: return QStringLiteral("somium_audio");
    }
    return {};
}

QList<AudioDevice> listOutputDevices(AudioBackend backend)
{
    if (backend == AudioBackend::Automatic)
        return {};
    QLibrary library(QDir(QCoreApplication::applicationDirPath()).filePath(outputModuleName(backend)));
    library.setLoadHints(QLibrary::PreventUnloadHint);
    const auto list = reinterpret_cast<ListAudioOutputs>(library.resolve(listEntry));
    return list ? list() : QList<AudioDevice>{};
}

} // namespace somium
