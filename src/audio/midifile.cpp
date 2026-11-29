#include "audio/midifile.h"

#include <QFile>
#include <QtEndian>

#include <algorithm>

namespace somium {
namespace {

constexpr qsizetype maxFileBytes = 64 * 1024 * 1024;
constexpr qsizetype maxEvents = 1'000'000;
constexpr qsizetype maxMarkers = 4096;
constexpr qsizetype maxTextBytes = 4096;
constexpr qsizetype maxSystemExclusiveBytes = 65536;
constexpr quint64 maxFrames = quint64(midiRenderRate) * 60 * 60 * 12;

class Cursor
{
public:
    explicit Cursor(QByteArrayView bytes) : bytes_(bytes) {}

    bool take(qsizetype count, QByteArrayView &slice)
    {
        if (count < 0 || count > bytes_.size())
            return false;
        slice = bytes_.first(count);
        bytes_.slice(count);
        return true;
    }

    int next()
    {
        if (bytes_.isEmpty())
            return -1;
        const auto byte = static_cast<quint8>(bytes_.front());
        bytes_.slice(1);
        return byte;
    }

    bool variable(quint32 &value)
    {
        value = 0;
        for (int bytes = 0; bytes < 4; ++bytes) {
            const auto byte = next();
            if (byte < 0)
                return false;
            value = (value << 7) | (byte & 127);
            if (byte < 128)
                return true;
        }
        return false;
    }

    bool empty() const { return bytes_.isEmpty(); }

private:
    QByteArrayView bytes_;
};

struct TickEvent
{
    quint64 tick;
    MidiEvent event;
    quint32 tempo = 0;
    QString marker;
    bool isMarker = false;
};

struct TrackParser
{
    TagEncoding encoding;
    QStringView language;
    bool renderEvents;
    qsizetype remainingEvents = maxEvents;
    qsizetype remainingMarkers = maxMarkers;

    bool parse(QByteArrayView bytes, MidiTrack &track, QList<TickEvent> &events, quint64 &tick)
    {
        Cursor trackBytes(bytes);
        int running = -1;
        QByteArray exclusive;
        bool exclusiveOpen = false;
        while (!trackBytes.empty() && remainingEvents > 0) {
            --remainingEvents;
            quint32 delta = 0;
            if (!trackBytes.variable(delta))
                return false;
            tick += delta;
            const int lead = trackBytes.next();
            if (lead < 0)
                return false;
            if (lead == 0xff) {
                const auto type = trackBytes.next();
                quint32 size = 0;
                QByteArrayView data;
                if (type < 0 || !trackBytes.variable(size) || !trackBytes.take(size, data))
                    return false;
                running = -1;
                if (type == 0x2f)
                    return data.isEmpty();
                if (!meta(type, data, tick, track, events))
                    return false;
            } else if (lead == 0xf0 || lead == 0xf7) {
                quint32 size = 0;
                QByteArrayView data;
                if (!trackBytes.variable(size) || !trackBytes.take(size, data))
                    return false;
                running = -1;
                if (renderEvents && (lead == 0xf0 || exclusiveOpen)) {
                    if (lead == 0xf0)
                        exclusive.clear();
                    if (data.size() > maxSystemExclusiveBytes - exclusive.size())
                        return false;
                    exclusive.append(data);
                    exclusiveOpen = exclusive.isEmpty() || static_cast<quint8>(exclusive.back()) != 0xf7;
                    if (!exclusiveOpen) {
                        exclusive.chop(1);
                        if (!exclusive.isEmpty())
                            events.append({tick, {0, MidiEventKind::SystemExclusive, 0, 0, 0, std::move(exclusive)}});
                    }
                }
            } else {
                if (lead >= 0xf0 || !channel(lead, running, trackBytes, tick, track, events))
                    return false;
            }
        }
        return false;
    }

    bool meta(int type, QByteArrayView data, quint64 tick, MidiTrack &track, QList<TickEvent> &events)
    {
        if (type == 0x51) {
            if (data.size() != 3)
                return false;
            const quint32 tempo = (quint32(quint8(data[0])) << 16) | (quint32(quint8(data[1])) << 8) | quint8(data[2]);
            if (tempo == 0)
                return false;
            events.append({tick, {}, tempo});
        } else if (type == 0x03 || type == 0x04) {
            auto &tag = type == 0x03 ? track.name : track.instrument;
            if (tag.text.isEmpty())
                tag = decodeTag(data.first(qMin(data.size(), maxTextBytes)), encoding, language);
        } else if ((type == 0x06 || type == 0x07) && remainingMarkers > 0) {
            --remainingMarkers;
            auto marker = decodeTag(data.first(qMin(data.size(), maxTextBytes)), encoding, language);
            events.append({tick, {}, 0, std::move(marker.text), true});
        }
        return true;
    }

    bool channel(int lead, int &running, Cursor &bytes, quint64 tick, MidiTrack &track, QList<TickEvent> &events) const
    {
        if (lead >= 0x80)
            running = lead;
        if (running < 0)
            return false;
        const int kind = running & 0xf0;
        const int first = lead < 0x80 ? lead : bytes.next();
        const int second = kind == 0xc0 || kind == 0xd0 ? 0 : bytes.next();
        if (first < 0 || second < 0 || first >= 128 || second >= 128)
            return false;
        track.channels |= quint16(1) << (running & 15);
        if (kind == 0x90 && second != 0)
            ++track.notes;
        if (renderEvents)
            events.append({tick, {0, MidiEventKind::Channel, quint8(running), quint8(first), quint8(second)}});
        return true;
    }
};

class TickClock
{
public:
    explicit TickClock(quint16 division)
    {
        if (division < 0x8000) {
            denominator_ = quint64(division) * 125;
            setTempo(500000);
            return;
        }
        const int fps = 256 - (division >> 8);
        if (fps == 24 || fps == 25 || fps == 29 || fps == 30) {
            const auto framesPerSecond = fps == 29 ? 30000 : fps;
            denominator_ = quint64(framesPerSecond) * (division & 255);
            numerator_ = quint64(midiRenderRate) * (fps == 29 ? 1001 : 1);
            smpte_ = true;
        }
    }

    void setTempo(quint32 tempo)
    {
        if (!smpte_)
            numerator_ = quint64(tempo) * 6;
    }

    bool advance(quint64 tick)
    {
        const auto elapsed = tick - previous_;
        if (denominator_ == 0 || elapsed > ((maxFrames - frames_) * denominator_ - remainder_) / numerator_)
            return false;
        const auto units = elapsed * numerator_ + remainder_;
        frames_ += units / denominator_;
        remainder_ = units % denominator_;
        previous_ = tick;
        return true;
    }

    qint64 frame() const { return static_cast<qint64>(frames_); }

private:
    quint64 previous_ = 0;
    quint64 frames_ = 0;
    quint64 denominator_ = 0;
    quint64 numerator_ = 1;
    quint64 remainder_ = 0;
    bool smpte_ = false;
};

bool addSequence(MidiFile &file, QList<TickEvent> &events, quint64 end, quint16 division, bool renderEvents)
{
    std::stable_sort(events.begin(), events.end(), [](const TickEvent &first, const TickEvent &second) {
        return first.tick < second.tick;
    });
    const auto offset = file.frames;
    if (offset > 0 && renderEvents)
        file.events.append({offset, MidiEventKind::Reset});
    TickClock clock(division);
    for (auto &event : events) {
        if (!clock.advance(event.tick))
            return false;
        const auto frame = offset + clock.frame();
        if (event.tempo) {
            clock.setTempo(event.tempo);
        } else if (event.isMarker) {
            file.markers.append({frame / (midiRenderRate / 1000), std::move(event.marker), frame});
        } else if (renderEvents) {
            event.event.frame = frame;
            file.events.append(std::move(event.event));
        }
    }
    if (!clock.advance(end))
        return false;
    const auto releaseFrame = offset + clock.frame();
    const auto tail = midiRenderRate / 2;
    if (releaseFrame > qint64(maxFrames) - tail)
        return false;
    if (renderEvents)
        file.events.append({releaseFrame, MidiEventKind::Release});
    file.frames = releaseFrame + tail;
    return true;
}

} // namespace

bool isMidiPath(const QString &path)
{
    return path.endsWith(u".mid", Qt::CaseInsensitive) || path.endsWith(u".midi", Qt::CaseInsensitive);
}

MidiFile readMidiFile(const QString &path, TagEncoding encoding, QStringView language, bool renderEvents)
{
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly) || input.size() > maxFileBytes)
        return {};
    const auto bytes = input.read(maxFileBytes + 1);
    if (bytes.size() > maxFileBytes || bytes.size() < 14 || !bytes.startsWith("MThd"))
        return {};
    Cursor chunks(QByteArrayView(bytes).sliced(4));
    const auto headerSize = qFromBigEndian<quint32>(bytes.constData() + 4);
    QByteArrayView header;
    if (!chunks.take(4, header) || headerSize < 6 || !chunks.take(headerSize, header))
        return {};
    const auto format = qFromBigEndian<quint16>(header.data());
    const auto trackCount = qFromBigEndian<quint16>(header.data() + 2);
    const auto division = qFromBigEndian<quint16>(header.data() + 4);
    if (format > 2 || trackCount == 0 || (format == 0 && trackCount != 1) || division == 0)
        return {};

    MidiFile file;
    file.format = format;
    TrackParser parser{encoding, language, renderEvents};
    QList<TickEvent> events;
    quint64 end = 0;
    while (file.tracks.size() < trackCount) {
        QByteArrayView chunkHeader;
        QByteArrayView data;
        if (!chunks.take(8, chunkHeader) || !chunks.take(qFromBigEndian<quint32>(chunkHeader.data() + 4), data))
            return {};
        if (chunkHeader.first(4) != "MTrk")
            continue;
        MidiTrack track;
        quint64 tick = 0;
        if (!parser.parse(data, track, events, tick))
            return {};
        file.tracks.append(std::move(track));
        if (format == 2) {
            if (!addSequence(file, events, tick, division, renderEvents))
                return {};
            events.clear();
        } else {
            end = qMax(end, tick);
        }
    }
    if (format != 2 && !addSequence(file, events, end, division, renderEvents))
        return {};
    return file;
}

} // namespace somium
