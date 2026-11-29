#pragma once

#include <QIODevice>

#include <functional>

namespace somium {

inline constexpr int outputBlockFrames = 1024;
inline constexpr int maxAudioChannels = 64;

class AudioOutput
{
public:
    virtual ~AudioOutput() = default;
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

} // namespace somium
