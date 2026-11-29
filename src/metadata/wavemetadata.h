#pragma once

#include "metadata/loopmetadata.h"
#include "storage/preferences.h"

#include <QList>

class QFile;

namespace somium {

struct WaveTag
{
    const char *label;
    QString text;
    bool replaced;
};

struct AudioMarker
{
    qint64 positionMs;
    QString label;
    qint64 sourceFrame = -1;
};

struct WaveMetadata
{
    QList<WaveTag> tags;
    QByteArray broadcastChunk;
    quint32 sampleRate = 0;
    quint16 channels = 0;
    quint16 bitDepth = 0;
    qint64 durationMs = -1;
    bool available = false;
    bool embeddedId3 = false;
    quint16 format = 0;
    quint16 blockAlign = 0;
    quint32 speakerMask = 0;
    QList<AudioMarker> markers;
    LoopMetadata loop;
    QList<WaveTag> soundminerTags;
};

struct WavePcmLayout
{
    qint64 dataOffset = -1;
    qint64 dataBytes = -1;
    quint32 sampleRate = 0;
    quint32 channelMask = 0;
    quint16 channels = 0;
    quint16 containerBits = 0;
    quint16 validBits = 0;
    quint16 blockAlign = 0;
    quint16 format = 0;
    bool bigEndian = false;
};

WaveMetadata readWaveMetadata(const QString &path, TagEncoding fallback, QStringView cjkLanguage,
                              bool retainBroadcast = false);
QList<AudioMarker> readWaveMarkers(const QString &path, TagEncoding fallback, QStringView cjkLanguage);
bool isWavePath(const QString &path);
WavePcmLayout readWavePcmLayout(QFile &file);

} // namespace somium
