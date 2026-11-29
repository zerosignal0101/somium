#pragma once

#include <QString>
#include <QtCore/QLibrary>

#include <memory>
#include <span>

namespace somium {

struct AudioStream
{
    qint64 frames = 0;
    int rate = 0;
    int channels = 0;
    int bits = 0;
    quint32 speakerMask = 0;
    bool exactFrames = true;

    qint64 durationMs() const;
};

class AudioDecoder
{
public:
    virtual ~AudioDecoder() = default;
    virtual AudioStream stream() const = 0;
    virtual int read(qint64 firstFrame, std::span<float> interleaved) = 0;
    virtual bool supportsSparsePreview() const { return false; }
};

using OpenMediaDecoder = AudioDecoder *(*)(const QString &, QString &);

class AudioConverter
{
public:
    virtual ~AudioConverter() = default;
    virtual int convert(std::span<const float> input, std::span<float> output) = 0;
};

using OpenAudioConverter = AudioConverter *(*)(const AudioStream &, const AudioStream &, QString &);

QFunctionPointer resolveMediaSymbol(const char *symbol);
QString midiSoundFontPath();
void setMidiSoundFontPath(const QString &path);
QByteArray midiSoundFontRevision();
std::unique_ptr<AudioDecoder> openAudio(const QString &path, QString &error);
std::unique_ptr<AudioDecoder> openWaveAudio(const QString &path, QString &error);

} // namespace somium
