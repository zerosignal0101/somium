#pragma once

#include "metadata/tagencoding.h"
#include "metadata/wavemetadata.h"

namespace somium {

inline constexpr int midiRenderRate = 48000;
inline constexpr int midiRenderFormatRevision = 1;

enum class MidiEventKind : quint8 { Channel, SystemExclusive, Release, Reset };

struct MidiEvent
{
    qint64 frame = 0;
    MidiEventKind kind = MidiEventKind::Channel;
    quint8 status = 0;
    quint8 first = 0;
    quint8 second = 0;
    QByteArray systemExclusive;
};

struct MidiTrack
{
    DecodedTag name;
    DecodedTag instrument;
    quint16 channels = 0;
    quint32 notes = 0;
};

struct MidiFile
{
    int format = 0;
    qint64 frames = 0;
    QList<MidiTrack> tracks;
    QList<AudioMarker> markers;
    QList<MidiEvent> events;
};

bool isMidiPath(const QString &path);
MidiFile readMidiFile(const QString &path, TagEncoding encoding, QStringView language, bool renderEvents = false);

} // namespace somium
