#include "metadata/filemetadata.h"

#include "audio/decoder.h"
#include "audio/midifile.h"
#include "metadata/aiffmarkers.h"
#include "metadata/wavemetadata.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QLocale>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace somium {
namespace {

struct FileMetadataText {
    Q_DECLARE_TR_FUNCTIONS(FileMetadata)
};

double leadingNumber(QStringView text)
{
    qsizetype index = 0;
    while (index < text.size() && text.at(index).isSpace())
        ++index;
    const auto start = index;
    while (index < text.size()) {
        const auto character = text.at(index);
        if (!character.isDigit() && character != u'+' && character != u'-' && character != u'.'
            && character != u'e' && character != u'E')
            break;
        ++index;
    }
    bool ok = false;
    const auto value = text.sliced(start, index - start).toDouble(&ok);
    return ok ? value : std::numeric_limits<double>::quiet_NaN();
}

void normalizeReplayGain(MetadataField &field)
{
    if (field.value.metaType().id() != QMetaType::QString)
        return;
    const auto &key = field.key;
    const bool replayGain = key.startsWith(QLatin1String("replaygain_"));
    const bool r128 = key.startsWith(QLatin1String("r128_"));
    if (!replayGain && !r128)
        return;
    const auto text = field.value.toString();
    if (r128) {
        if (!key.endsWith(QLatin1String("_gain")))
            return;
        bool ok = false;
        const auto raw = text.trimmed().toInt(&ok);
        if (ok)
            field.value = raw / 256.0;
        return;
    }
    if (!key.endsWith(QLatin1String("_gain")) && !key.endsWith(QLatin1String("_peak"))
        && !key.endsWith(QLatin1String("_loudness")))
        return;
    const auto number = leadingNumber(text);
    if (!std::isnan(number))
        field.value = number;
}

bool isReplayGainKey(const QString &key)
{
    return key.startsWith(QLatin1String("replaygain_")) || key.startsWith(QLatin1String("r128_"));
}

QString waveLayout(const WaveMetadata &wave)
{
    if (wave.channels == 1)
        return FileMetadataText::tr("Mono");
    if (wave.channels == 2)
        return FileMetadataText::tr("Stereo");
    constexpr std::array<const char *, 18> speakers = {
        "FL", "FR", "FC", "LFE", "BL", "BR", "FLC", "FRC", "BC", "SL", "SR", "TC",
        "TFL", "TFC", "TFR", "TBL", "TBC", "TBR"
    };
    QStringList positions;
    for (size_t position = 0; position < speakers.size(); ++position) {
        if (wave.speakerMask & (quint32(1) << position))
            positions.append(QString::fromLatin1(speakers[position]));
    }
    return positions.size() == wave.channels ? positions.join(u'+') : QString{};
}

void appendMarkers(MediaProperties &properties, const QList<AudioMarker> &cues)
{
    if (cues.isEmpty())
        return;
    QStringList markers;
    markers.reserve(cues.size());
    for (const auto &marker : cues) {
        const auto stamp = FileMetadataText::tr("%1 ms").arg(marker.positionMs);
        markers.append(marker.label.isEmpty() ? stamp : stamp + QStringLiteral(" · ") + marker.label);
    }
    properties.tags.append({QStringLiteral("markers"), FileMetadataText::tr("Markers"), markers.join(u'\n')});
}

void appendLoopMetadata(MediaProperties &properties, const LoopMetadata &loop)
{
    if (!loop.available)
        return;
    properties.tags.append({QStringLiteral("loop_type"), FileMetadataText::tr("Loop Type"),
                            loop.oneShot ? FileMetadataText::tr("One-shot") : FileMetadataText::tr("Loop")});
    if (loop.beats)
        properties.tags.append({QStringLiteral("beat_count"), FileMetadataText::tr("Beat Count"), loop.beats});
    if (loop.numerator && loop.denominator)
        properties.tags.append({QStringLiteral("time_signature"), FileMetadataText::tr("Time Signature"),
                                QStringLiteral("%1/%2").arg(loop.numerator).arg(loop.denominator)});
    if (std::isfinite(loop.bpm) && loop.bpm > 0)
        properties.tags.append({QStringLiteral("bpm"), FileMetadataText::tr("BPM"), loop.bpm});
    if (loop.rootNote < 0)
        return;
    constexpr std::array pitches{"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    const auto root = QString::fromLatin1(pitches.at(loop.rootNote % pitches.size()));
    properties.tags.append({QStringLiteral("root_note"), FileMetadataText::tr("Root Note"), root});
    if (loop.scale == LoopScale::Major || loop.scale == LoopScale::Minor)
        properties.tags.append({QStringLiteral("key"), FileMetadataText::tr("Key"),
                                root + (loop.scale == LoopScale::Major ? QStringLiteral(" major") : QStringLiteral(" minor"))});
    else if (loop.scale == LoopScale::Both)
        properties.tags.append({QStringLiteral("scale"), FileMetadataText::tr("Scale"), FileMetadataText::tr("Major and minor")});
}

} // namespace

QString metadataTagKey(QString label)
{
    label = label.normalized(QString::NormalizationForm_KC).toCaseFolded().trimmed();
    label.replace(u' ', u'_');
    label.replace(u'-', u'_');
    if (label == QStringLiteral("desc"))
        return QStringLiteral("description");
    if (label == QStringLiteral("orig"))
        return QStringLiteral("originator");
    return label;
}

QList<MetadataField> basicMetadata(const AudioFile &file)
{
    const QFileInfo info(file.path);
    return {
        {QStringLiteral("file_name"), FileMetadataText::tr("File Name"), info.fileName()},
        {QStringLiteral("extension"), FileMetadataText::tr("Extension"), info.suffix()},
        {QStringLiteral("parent"), FileMetadataText::tr("Parent"), info.dir().dirName()},
        {QStringLiteral("full_path"), FileMetadataText::tr("Path"), file.path},
        {QStringLiteral("size"), FileMetadataText::tr("Size"), file.size >= 0 ? QVariant(file.size) : QVariant{}},
        {QStringLiteral("modified"), FileMetadataText::tr("Modified"), file.modifiedMs != 0
            ? QVariant(QDateTime::fromMSecsSinceEpoch(file.modifiedMs)) : QVariant{}},
    };
}

MediaProperties mediaProperties(const QString &path, TagEncoding fallback, const QString &language,
                                bool retainClipMetadata)
{
    MediaProperties properties;
    if (isMidiPath(path)) {
        auto midi = readMidiFile(path, fallback, language);
        if (midi.tracks.isEmpty())
            return properties;
        properties.codec = FileMetadataText::tr("Standard MIDI File");
        properties.sampleRate = midiRenderRate;
        properties.channels = 2;
        properties.bits = 32;
        properties.layout = FileMetadataText::tr("Stereo render");
        properties.durationMs = midi.frames / (midiRenderRate / 1000);
        properties.tags.append({QStringLiteral("midi_format"), FileMetadataText::tr("MIDI Format"), midi.format});
        properties.tags.append({QStringLiteral("midi_tracks"), FileMetadataText::tr("MIDI Tracks"), midi.tracks.size()});
        QStringList trackDetails;
        bool replaced = false;
        const auto trackLimit = qMin<qsizetype>(midi.tracks.size(), 128);
        for (qsizetype index = 0; index < trackLimit; ++index) {
            const auto &track = midi.tracks.at(index);
            QStringList channels;
            for (int channel = 0; channel < 16; ++channel) {
                if (track.channels & (1u << channel))
                    channels.append(QString::number(channel + 1));
            }
            QStringList details{FileMetadataText::tr("Track %1").arg(index + 1), track.name.text, track.instrument.text};
            if (!channels.isEmpty())
                details.append(FileMetadataText::tr("Channels %1").arg(channels.join(u',')));
            details.append(QCoreApplication::translate("FileMetadata", "%n note(s)", nullptr, track.notes));
            details.removeAll(QString{});
            trackDetails.append(details.join(QStringLiteral(" · ")));
            replaced = replaced || track.name.replaced || track.instrument.replaced;
        }
        if (trackLimit < midi.tracks.size())
            trackDetails.append(FileMetadataText::tr("%1 more tracks").arg(midi.tracks.size() - trackLimit));
        properties.tags.append({QStringLiteral("midi_track_details"), FileMetadataText::tr("MIDI Track Details"),
                                trackDetails.join(u'\n'), replaced});
        appendMarkers(properties, midi.markers);
        if (retainClipMetadata)
            properties.markers = std::move(midi.markers);
        return properties;
    }
    bool nativePcm = false;
    if (isWavePath(path)) {
        auto wave = readWaveMetadata(path, fallback, language, retainClipMetadata);
        properties.sampleRate = wave.sampleRate;
        properties.channels = wave.channels;
        properties.bits = wave.bitDepth;
        properties.durationMs = wave.durationMs;
        properties.layout = waveLayout(wave);
        for (const auto &tag : wave.tags) {
            properties.tags.append({metadataTagKey(QString::fromLatin1(tag.label)),
                QCoreApplication::translate("WaveMetadata", tag.label), tag.text, tag.replaced});
        }
        for (const auto &tag : wave.soundminerTags) {
            properties.tags.append({metadataTagKey(QString::fromLatin1(tag.label)),
                FileMetadataText::tr("Soundminer %1")
                    .arg(QCoreApplication::translate("WaveMetadata", tag.label)),
                tag.text, tag.replaced});
        }
        appendLoopMetadata(properties, wave.loop);
        appendMarkers(properties, wave.markers);
        if (retainClipMetadata) {
            properties.broadcastChunk = std::move(wave.broadcastChunk);
            properties.markers = std::move(wave.markers);
        }
        if (wave.format == 1 || wave.format == 3) {
            nativePcm = true;
            properties.codec = wave.format == 3 ? FileMetadataText::tr("IEEE Float PCM") : FileMetadataText::tr("Integer PCM");
            properties.bitrate = qint64(wave.sampleRate) * wave.blockAlign * 8;
            properties.lossless = true;
            if (!wave.embeddedId3)
                return properties;
        }
    }

    if (isAiffPath(path)) {
        auto aiff = readAiffMetadata(path, fallback, language);
        appendLoopMetadata(properties, aiff.loop);
        appendMarkers(properties, aiff.markers);
        if (retainClipMetadata)
            properties.markers = std::move(aiff.markers);
    }
    static const auto reader = reinterpret_cast<ReadMediaProperties>(resolveMediaSymbol("somium_read_media_properties"));
    MediaProperties fallbackProperties;
    if (reader && reader(path, fallback, language, fallbackProperties)) {
        for (auto &tag : fallbackProperties.tags)
            tag.key = metadataTagKey(std::move(tag.key));
        if (nativePcm) {
            for (auto &tag : fallbackProperties.tags) {
                if (std::none_of(properties.tags.cbegin(), properties.tags.cend(), [&tag](const MetadataField &existing) {
                        return existing.key == tag.key && existing.value == tag.value;
                    }))
                    properties.tags.append(std::move(tag));
            }
            return properties;
        }
        fallbackProperties.tags += std::move(properties.tags);
        fallbackProperties.broadcastChunk = std::move(properties.broadcastChunk);
        fallbackProperties.markers = std::move(properties.markers);
        return fallbackProperties;
    }
    return properties;
}

QList<MetadataField> streamMetadata(const MediaProperties &properties)
{
    QList<MetadataField> fields = {
        {QStringLiteral("codec"), FileMetadataText::tr("Codec"), properties.codec},
        {QStringLiteral("hz"), FileMetadataText::tr("Sample Rate"), properties.sampleRate},
        {QStringLiteral("ch"), FileMetadataText::tr("Channels"), properties.channels},
        {QStringLiteral("layout"), FileMetadataText::tr("Channel Layout"), properties.layout},
        {QStringLiteral("bits"), FileMetadataText::tr("Bit Depth"), properties.bits},
        {QStringLiteral("duration"), FileMetadataText::tr("Duration"), properties.durationMs},
        {QStringLiteral("bitrate"), FileMetadataText::tr("Average Bitrate"), properties.bitrate},
        {QStringLiteral("lossless"), FileMetadataText::tr("Lossless"), properties.lossless
            ? QVariant(*properties.lossless) : QVariant{}},
    };
    for (auto &field : fields) {
        if (field.value.metaType().id() == QMetaType::QString ? field.value.toString().isEmpty()
            : field.key == QStringLiteral("duration") ? field.value.toLongLong() < 0
            : field.value.metaType().id() != QMetaType::Bool && field.value.toLongLong() == 0)
            field.value.clear();
    }
    fields += properties.tags;
    for (auto &field : fields)
        normalizeReplayGain(field);
    return fields;
}

QList<MetadataField> readFileMetadata(const AudioFile &file, TagEncoding fallback, const QString &language)
{
    return basicMetadata(file) + streamMetadata(mediaProperties(file.path, fallback, language));
}

QString metadataText(const MetadataField &field, bool localized)
{
    if (!field.value.isValid())
        return {};
    const auto &key = field.key;
    const auto &value = field.value;
    if (key == QStringLiteral("modified") && value.metaType().id() == QMetaType::QDateTime) {
        const auto date = value.toDateTime();
        return localized ? QLocale().toString(date, QLocale::ShortFormat) : date.toString(Qt::ISODateWithMs);
    }
    if (key == QStringLiteral("duration")) {
        const auto seconds = value.toLongLong() / 1000.0;
        return localized ? FileMetadataText::tr("%1 s").arg(QLocale().toString(seconds, 'f', 3)) : QString::number(seconds, 'f', 3);
    }
    if (isReplayGainKey(key) && value.metaType().id() == QMetaType::Double) {
        const auto number = value.toDouble();
        if (key.endsWith(QLatin1String("_gain")) || key.endsWith(QLatin1String("_loudness")))
            return FileMetadataText::tr("%1 dB").arg(localized ? QLocale().toString(number, 'f', 2)
                                             : QString::number(number, 'f', 2));
        if (key.endsWith(QLatin1String("_peak")))
            return localized ? QLocale().toString(number, 'f', 6) : QString::number(number, 'f', 6);
    }
    if (!localized)
        return value.toString();
    if (key == QStringLiteral("size"))
        return QLocale().formattedDataSize(value.toLongLong());
    if (key == QStringLiteral("hz"))
        return FileMetadataText::tr("%1 Hz").arg(value.toInt());
    if (key == QStringLiteral("bits"))
        return FileMetadataText::tr("%1 bit").arg(value.toInt());
    if (key == QStringLiteral("bitrate"))
        return FileMetadataText::tr("%1 kbps").arg(QLocale().toString(value.toLongLong() / 1000.0, 'f', 1));
    if (value.metaType().id() == QMetaType::Bool)
        return value.toBool() ? FileMetadataText::tr("Yes") : FileMetadataText::tr("No");
    return value.toString();
}

} // namespace somium
