#include "metadata/clipmetadata.h"

#include "audio/decoder.h"
#include "audio/frameconversion.h"
#include "metadata/filemetadata.h"

#include <QHash>
#include <QXmlStreamWriter>
#include <QtEndian>

#include <limits>

namespace somium {
namespace {

constexpr int maxInfoBytes = 128 * 1024;
constexpr int maxCueLabelBytes = 4092;

template <typename Value>
void appendLittle(QByteArray &bytes, Value value)
{
    const auto position = bytes.size();
    bytes.resize(position + sizeof(Value));
    qToLittleEndian(value, bytes.data() + position);
}

void appendChunk(QByteArray &chunks, QByteArrayView id, const QByteArray &payload)
{
    chunks += id;
    appendLittle(chunks, quint32(payload.size()));
    chunks += payload;
    if (payload.size() & 1)
        chunks += '\0';
}

QByteArray textBytes(const QString &text, int limit)
{
    auto bytes = text.toUtf8();
    bytes.replace('\0', ' ');
    if (bytes.size() >= limit) {
        int end = limit - 1;
        while (end > 0 && (quint8(bytes.at(end)) & 0xc0) == 0x80)
            --end;
        bytes.truncate(end);
    }
    return bytes;
}

QString xmlText(const QString &text)
{
    QString cleaned;
    cleaned.reserve(text.size());
    for (const auto character : text) {
        const auto code = character.unicode();
        if ((code >= 0x20 && code != 0xfffe && code != 0xffff) || code == '\t' || code == '\n' || code == '\r')
            cleaned += character;
    }
    return cleaned;
}

void appendTextMetadata(QByteArray &chunks, const MediaProperties &metadata, bool sameChannels, int channels)
{
    QHash<QString, QString> tags;
    for (const auto &tag : metadata.tags) {
        auto value = tag.value.toString();
        if (!value.isEmpty() && !tags.contains(tag.key))
            tags.insert(tag.key, std::move(value));
    }
    constexpr std::pair<const char *, const char *> infoFields[] = {
        {"INAM", "title"}, {"IART", "artist"}, {"ICMT", "comment"}, {"ISBJ", "subject"},
        {"ICRD", "date"}, {"IGNR", "genre"}, {"IPRD", "album"}, {"ITRK", "track"},
        {"ICOP", "copyright"}, {"IENG", "engineer"}, {"ISFT", "encoder"}, {"IKEY", "keywords"},
        {"IARL", "archival_location"}, {"ICMS", "commissioned"}, {"ISRC", "source"}, {"IWRI", "composer"},
    };
    if (!tags.contains(QStringLiteral("subject")) && metadata.broadcastChunk.isEmpty())
        tags.insert(QStringLiteral("subject"), tags.value(QStringLiteral("description")));
    QByteArray info("INFO");
    for (const auto &[chunk, key] : infoFields) {
        const auto text = tags.value(QLatin1StringView(key));
        if (!text.isEmpty())
            appendChunk(info, chunk, textBytes(text, maxInfoBytes) + '\0');
    }
    if (info.size() > 4)
        appendChunk(chunks, "LIST", info);

    constexpr std::pair<const char *, const char *> xmlFields[] = {
        {"PROJECT", "project"}, {"SCENE", "scene"}, {"TAKE", "take"}, {"TAPE", "tape"}, {"NOTE", "note"},
    };
    QByteArray ixml;
    QXmlStreamWriter xml(&ixml);
    xml.writeStartDocument();
    xml.writeStartElement(QStringLiteral("BWFXML"));
    bool hasXml = false;
    for (const auto &[element, key] : xmlFields) {
        const auto text = xmlText(tags.value(QLatin1StringView(key)));
        if (!text.isEmpty()) {
            xml.writeTextElement(QLatin1StringView(element).toString(), text);
            hasXml = true;
        }
    }
    const auto timecodeRate = xmlText(tags.value(QStringLiteral("timecode_rate")));
    const auto timecodeFlag = xmlText(tags.value(QStringLiteral("timecode_flag")));
    if (!timecodeRate.isEmpty() || !timecodeFlag.isEmpty()) {
        xml.writeStartElement(QStringLiteral("SPEED"));
        if (!timecodeRate.isEmpty())
            xml.writeTextElement(QStringLiteral("TIMECODE_RATE"), timecodeRate);
        if (!timecodeFlag.isEmpty())
            xml.writeTextElement(QStringLiteral("TIMECODE_FLAG"), timecodeFlag);
        xml.writeEndElement();
        hasXml = true;
    }
    const auto names = tags.value(QStringLiteral("track_list")).split(u'\n');
    if (sameChannels && names.size() == channels && !names.constFirst().isEmpty()) {
        xml.writeStartElement(QStringLiteral("TRACK_LIST"));
        xml.writeTextElement(QStringLiteral("TRACK_COUNT"), QString::number(channels));
        for (int channel = 0; channel < channels; ++channel) {
            const auto index = QString::number(channel + 1);
            xml.writeStartElement(QStringLiteral("TRACK"));
            xml.writeTextElement(QStringLiteral("CHANNEL_INDEX"), index);
            xml.writeTextElement(QStringLiteral("INTERLEAVE_INDEX"), index);
            xml.writeTextElement(QStringLiteral("NAME"), xmlText(names.at(channel)));
            xml.writeEndElement();
        }
        xml.writeEndElement();
        hasXml = true;
    }
    xml.writeEndDocument();
    if (hasXml && ixml.size() <= maxInfoBytes)
        appendChunk(chunks, "iXML", ixml);
}

bool appendBroadcast(QByteArray &chunks, QByteArray broadcast, int sourceRate, int targetRate, qint64 firstFrame)
{
    if (broadcast.isEmpty())
        return true;
    const auto offset = quint64(firstFrame);
    const auto reference = qFromLittleEndian<quint64>(broadcast.constData() + 338);
    if (offset > std::numeric_limits<quint64>::max() - reference)
        return false;
    const auto converted = scaleFrames(reference + offset, sourceRate, targetRate, FrameRounding::Nearest);
    if (!converted)
        return false;
    qToLittleEndian(*converted, broadcast.data() + 338);
    if (qFromLittleEndian<quint16>(broadcast.constData() + 346) >= 2) {
        for (int index = 0; index < 5; ++index)
            qToLittleEndian(quint16(0x7fff), broadcast.data() + 412 + index * 2);
    }
    appendChunk(chunks, "bext", broadcast);
    return true;
}

void appendCues(QByteArray &chunks, const QList<AudioMarker> &markers, const AudioStream &source,
                const AudioStream &target, FrameRange range, int speedPercent)
{
    QByteArray cues(4, '\0');
    QByteArray labels("adtl");
    quint32 count = 0;
    for (const auto &marker : markers) {
        if (marker.sourceFrame < range.first || marker.sourceFrame >= range.end)
            continue;
        const auto converted = scaleFrames(marker.sourceFrame - range.first, source.rate * speedPercent, target.rate * 100,
                                           FrameRounding::Nearest);
        if (!converted)
            continue;
        const auto position = qMin(*converted, quint64(target.frames - 1));
        if (position > std::numeric_limits<quint32>::max())
            continue;
        appendLittle(cues, ++count);
        appendLittle(cues, quint32(position));
        cues += "data";
        appendLittle(cues, quint64(0));
        appendLittle(cues, quint32(position));
        if (!marker.label.isEmpty()) {
            QByteArray label;
            appendLittle(label, count);
            label += textBytes(marker.label, maxCueLabelBytes) + '\0';
            appendChunk(labels, "labl", label);
        }
    }
    if (count > 0) {
        qToLittleEndian(count, cues.data());
        appendChunk(chunks, "cue ", cues);
    }
    if (labels.size() > 4)
        appendChunk(chunks, "LIST", labels);
}

} // namespace

std::optional<QByteArray> waveClipMetadata(const MediaProperties &metadata, const AudioStream &source,
                                           const AudioStream &target, FrameRange range, int speedPercent)
{
    QByteArray chunks;
    if (!appendBroadcast(chunks, metadata.broadcastChunk, source.rate, target.rate, range.first))
        return std::nullopt;
    const bool sameLayout = source.channels == target.channels
        && (!source.speakerMask || source.speakerMask == target.speakerMask);
    appendTextMetadata(chunks, metadata, sameLayout, target.channels);
    appendCues(chunks, metadata.markers, source, target, range, speedPercent);
    return chunks;
}

} // namespace somium
