#pragma once

#include <QIODevice>
#include <QList>
#include <QString>

#include <functional>

namespace somium {

inline constexpr int outputBlockFrames = 1024;
inline constexpr int maxAudioChannels = 64;

// A playback device a module can open. `id` is the backend's own name for the
// device and is what AudioOutputSettings stores. An empty id stands for the
// backend's default device, and its label names what that default currently
// resolves to, so the list always starts with a truthful entry.
struct AudioDevice
{
    QString id;
    QString label;

    bool operator==(const AudioDevice &) const = default;
};

class AudioOutput
{
public:
    virtual ~AudioOutput() = default;
    // The device to open at the next start(), or empty for the backend's own
    // default. Modules resolve the name themselves so a stale choice can be
    // reported with the backend's own vocabulary.
    virtual void setDevice(const QString &) {}
    virtual void setExclusive(bool) {}
    virtual int start(int sourceRate, int sourceChannels, quint32 directSpeakerMask, QString &error) = 0;
    virtual QString backendName() const = 0;
    virtual QString deviceName() const = 0;
    virtual int channels() const = 0;
    virtual qint64 framesFree() const = 0;
    virtual qint64 queuedFrames() const = 0;
    virtual qint64 write(const float *samples, qint64 frames) = 0;
    virtual bool failed() const = 0;
    virtual bool deviceInvalidated() const { return false; }
    virtual void finish() {}
    virtual bool drained() const = 0;
    virtual bool canPause() const { return true; }
    virtual void pause(bool paused) = 0;
    virtual void reset() = 0;
    virtual void onRouteChanged(std::function<void(bool reopen)> handler) = 0;
};

using CreateAudioOutput = AudioOutput *(*)();
// Exported beside somium_create_output. It runs on the thread that shows the
// list, so it may connect a client, but it must not start a stream.
using ListAudioOutputs = QList<AudioDevice> (*)();

} // namespace somium
