#include "metadata/wavemetadata.h"

#include "metadata/soundminer.h"
#include "metadata/tagencoding.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QXmlStreamReader>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <bit>
#include <limits>

namespace somium {
namespace {

constexpr qint64 maxTagBytes = 128 * 1024;
constexpr int maxTags = 64;

struct WaveReader
{
    QFile &file;
    WaveMetadata metadata;
    TagEncoding encoding;
    QStringView language;
    bool bigEndian;
    WavePcmLayout pcm;
    bool readTags = true;
    bool readMarkers = true;
    quint64 rf64DataBytes = 0;
    bool hasRf64Sizes = false;
    QHash<quint32, QString> cueLabels;
    QList<std::pair<quint32, quint32>> cueSamples;
    bool retainBroadcast = false;
    bool readSndm = false;
    bool readSmed = false;

    quint32 dword(const char *bytes) const
    {
        return bigEndian ? qFromBigEndian<quint32>(bytes) : qFromLittleEndian<quint32>(bytes);
    }

    quint16 word(const char *bytes) const
    {
        return bigEndian ? qFromBigEndian<quint16>(bytes) : qFromLittleEndian<quint16>(bytes);
    }

    void add(const char *label, QByteArrayView bytes)
    {
        if (metadata.tags.size() >= maxTags)
            return;
        auto value = decodeTag(bytes, encoding, language);
        if (!value.text.trimmed().isEmpty())
            metadata.tags.append({label, std::move(value.text), value.replaced});
    }

    void addText(const char *label, QString value)
    {
        if (!value.trimmed().isEmpty() && metadata.tags.size() < maxTags)
            metadata.tags.append({label, std::move(value), false});
    }

    void format(qint64 size)
    {
        const auto bytes = file.read(qMin<qint64>(size, 40));
        if (bytes.size() < 16)
            return;
        pcm.format = word(bytes.data());
        pcm.channels = word(bytes.data() + 2);
        pcm.sampleRate = dword(bytes.data() + 4);
        pcm.blockAlign = word(bytes.data() + 12);
        pcm.containerBits = word(bytes.data() + 14);
        pcm.validBits = pcm.containerBits;
        if (pcm.format == 0xfffe && bytes.size() >= 40 && word(bytes.data() + 16) >= 22) {
            const auto subtype = dword(bytes.data() + 24);
            if (word(bytes.data() + 28) == 0 && word(bytes.data() + 30) == 0x0010
                && QByteArrayView(bytes).sliced(32, 8) == QByteArrayView("\x80\x00\x00\xaa\x00\x38\x9b\x71", 8)
                && subtype <= 0xffff)
                pcm.format = static_cast<quint16>(subtype);
            pcm.channelMask = dword(bytes.data() + 20);
            const auto precision = word(bytes.data() + 18);
            if (precision != 0 && precision <= pcm.containerBits)
                pcm.validBits = precision;
        }
        metadata.channels = pcm.channels;
        metadata.sampleRate = pcm.sampleRate;
        metadata.bitDepth = pcm.validBits;
    }

    void broadcast(qint64 size)
    {
        const auto bytes = file.read(qMin(size, maxTagBytes));
        if (bytes.size() < 338)
            return;
        if (retainBroadcast && !bigEndian && bytes.size() >= 602 && bytes.size() == size)
            metadata.broadcastChunk = bytes;
        const QByteArrayView text(bytes);
        // Field names stay English keys for the metadata columns and the export
        // deduplication, so each one is only marked for extraction here and
        // translated on display in filemetadata.cpp.
        add(QT_TRANSLATE_NOOP("WaveMetadata", "Description"), text.first(256));
        add(QT_TRANSLATE_NOOP("WaveMetadata", "Originator"), text.sliced(256, 32));
        add(QT_TRANSLATE_NOOP("WaveMetadata", "Originator Reference"), text.sliced(288, 32));
        add(QT_TRANSLATE_NOOP("WaveMetadata", "Origination Date"), text.sliced(320, 10));
        add(QT_TRANSLATE_NOOP("WaveMetadata", "Origination Time"), text.sliced(330, 8));
        if (bytes.size() >= 348) {
            const auto reference = quint64(dword(bytes.data() + 338)) | (quint64(dword(bytes.data() + 342)) << 32);
            addText(QT_TRANSLATE_NOOP("WaveMetadata", "Time Reference"), QString::number(reference));
            const auto version = word(bytes.data() + 346);
            addText(QT_TRANSLATE_NOOP("WaveMetadata", "BWF Version"), QString::number(version));
            if (version >= 1 && bytes.size() >= 412) {
                auto umid = text.sliced(348, 64);
                if (std::all_of(umid.begin() + 32, umid.end(), [](char byte) { return byte == 0; }))
                    umid = umid.first(32);
                if (std::any_of(umid.begin(), umid.end(), [](char byte) { return byte != 0; }))
                    addText(QT_TRANSLATE_NOOP("WaveMetadata", "UMID"),
                            QString::fromLatin1(umid.toByteArray().toHex().toUpper()));
            }
            if (version >= 2 && bytes.size() >= 422) {
                constexpr std::array fields = {QT_TRANSLATE_NOOP("WaveMetadata", "Integrated Loudness"),
                                               QT_TRANSLATE_NOOP("WaveMetadata", "Loudness Range"),
                                               QT_TRANSLATE_NOOP("WaveMetadata", "Maximum True Peak"),
                                               QT_TRANSLATE_NOOP("WaveMetadata", "Maximum Momentary Loudness"),
                                               QT_TRANSLATE_NOOP("WaveMetadata", "Maximum Short-Term Loudness")};
                for (size_t index = 0; index < fields.size(); ++index) {
                    const auto value = static_cast<qint16>(word(bytes.data() + 412 + index * 2));
                    if (value != std::numeric_limits<qint16>::max())
                        addText(fields[index], QString::number(value / 100.0, 'f', 2));
                }
            }
        }
        if (bytes.size() > 602) {
            const auto history = text.sliced(602);
            add(QT_TRANSLATE_NOOP("WaveMetadata", "Coding History"), history);
        }
    }

    void xml(qint64 size)
    {
        if (size > maxTagBytes)
            return;
        auto bytes = file.read(size);
        if (!bytes.startsWith("\xff\xfe") && !bytes.startsWith("\xfe\xff")) {
            while (!bytes.isEmpty() && bytes.back() == '\0')
                bytes.chop(1);
        }
        QXmlStreamReader xml(bytes);
        xml.setEntityExpansionLimit(256);
        QStringList path;
        QList<WaveTag> parsed;
        QStringList trackNames;
        QStringList locationTypes;
        QStringList locationTimes;
        QStringList takeTypes;
        QString currentTrack;
        QString rootVersion;
        while (!xml.atEnd() && parsed.size() < maxTags) {
            const auto token = xml.readNext();
            if (token == QXmlStreamReader::DTD)
                return;
            if (token == QXmlStreamReader::EndElement && !path.isEmpty()) {
                if (path.last() == u"TRACK" && !currentTrack.isEmpty()) {
                    trackNames.append(std::move(currentTrack));
                    currentTrack.clear();
                }
                path.removeLast();
            }
            if (token != QXmlStreamReader::StartElement)
                continue;
            const auto name = xml.name().toString().toUpper();
            if (path.size() >= 24)
                return;
            if (path.isEmpty() && name != u"BWFXML")
                return;
            if (path.isEmpty()) {
                rootVersion = xml.attributes().value(QLatin1String("IXML_VERSION")).toString().trimmed();
            }
            const char *label = nullptr;
            if (path.size() == 1) {
                if (name == u"PROJECT") label = QT_TRANSLATE_NOOP("WaveMetadata", "Project");
                else if (name == u"SCENE") label = QT_TRANSLATE_NOOP("WaveMetadata", "Scene");
                else if (name == u"TAKE") label = QT_TRANSLATE_NOOP("WaveMetadata", "Take");
                else if (name == u"TAPE") label = QT_TRANSLATE_NOOP("WaveMetadata", "Tape");
                else if (name == u"NOTE") label = QT_TRANSLATE_NOOP("WaveMetadata", "Note");
                else if (name == u"IXML_VERSION") label = QT_TRANSLATE_NOOP("WaveMetadata", "iXML Version");
                else if (name == u"BWF_UID") label = QT_TRANSLATE_NOOP("WaveMetadata", "BWF UID");
                else if (name == u"FAMILY_UID") label = QT_TRANSLATE_NOOP("WaveMetadata", "Family UID");
                else if (name == u"UBITS") label = QT_TRANSLATE_NOOP("WaveMetadata", "User Bits");
            } else if (path.size() == 2 && path.last() == u"SPEED") {
                if (name == u"MASTER_SPEED") label = QT_TRANSLATE_NOOP("WaveMetadata", "Master Speed");
                else if (name == u"TIMECODE_RATE") label = QT_TRANSLATE_NOOP("WaveMetadata", "Timecode Rate");
                else if (name == u"TIMECODE_FLAG") label = QT_TRANSLATE_NOOP("WaveMetadata", "Timecode Flag");
            } else if (path.size() == 3 && path.at(1) == u"TRACK_LIST" && path.last() == u"TRACK" && name == u"NAME") {
                currentTrack = xml.readElementText().trimmed();
                continue;
            }
            if (!label) {
                if (name == u"LOCATION_TYPE") label = QT_TRANSLATE_NOOP("WaveMetadata", "Location Type");
                else if (name == u"LOCATION_TIME") label = QT_TRANSLATE_NOOP("WaveMetadata", "Location Time");
                else if (name == u"TAKE_TYPE") label = QT_TRANSLATE_NOOP("WaveMetadata", "Take Type");
            }
            if (label) {
                auto value = xml.readElementText().trimmed();
                if (!value.isEmpty()) {
                    if (name == u"LOCATION_TYPE")
                        locationTypes.append(std::move(value));
                    else if (name == u"LOCATION_TIME")
                        locationTimes.append(std::move(value));
                    else if (name == u"TAKE_TYPE")
                        takeTypes.append(std::move(value));
                    else
                        parsed.append({label, std::move(value), false});
                }
            } else {
                path.append(name);
            }
        }
        if (xml.hasError())
            return;
        if (!rootVersion.isEmpty()
            && std::none_of(parsed.cbegin(), parsed.cend(), [](const WaveTag &field) {
                   return QLatin1String(field.label) == QLatin1String("iXML Version");
               }))
            parsed.append({QT_TRANSLATE_NOOP("WaveMetadata", "iXML Version"), std::move(rootVersion), false});
        for (auto &field : parsed)
            addText(field.label, std::move(field.text));
        if (!trackNames.isEmpty())
            addText(QT_TRANSLATE_NOOP("WaveMetadata", "Track List"), trackNames.join(u'\n'));
        const auto addJoined = [this](const char *label, QStringList values) {
            values.removeDuplicates();
            if (!values.isEmpty())
                addText(label, values.join(QStringLiteral(", ")));
        };
        addJoined(QT_TRANSLATE_NOOP("WaveMetadata", "Location Type"), std::move(locationTypes));
        addJoined(QT_TRANSLATE_NOOP("WaveMetadata", "Location Time"), std::move(locationTimes));
        addJoined(QT_TRANSLATE_NOOP("WaveMetadata", "Take Type"), std::move(takeTypes));
    }

    void cues(qint64 size)
    {
        if (size < 4)
            return;
        const auto countBytes = file.read(4);
        if (countBytes.size() != 4)
            return;
        const auto count = std::min({qint64(dword(countBytes.data())), (size - 4) / 24, 4096 - qint64(cueSamples.size())});
        for (qint64 index = 0; index < count; ++index) {
            const auto point = file.read(24);
            if (point.size() != 24)
                break;
            if (QByteArrayView(point).sliced(8, 4) == "data")
                cueSamples.append({dword(point.data()), dword(point.data() + 20)});
        }
    }

    QList<AudioMarker> markers() const
    {
        QList<AudioMarker> result;
        if (pcm.sampleRate) {
            result.reserve(cueSamples.size());
            for (const auto &[id, frame] : cueSamples)
                result.append({qint64(frame) * 1000 / pcm.sampleRate, cueLabels.value(id), frame});
        }
        std::stable_sort(result.begin(), result.end(),
            [](const AudioMarker &left, const AudioMarker &right) { return left.positionMs < right.positionMs; });
        return result;
    }

    void acid(qint64 size)
    {
        if (size < 24 || metadata.loop.available)
            return;
        const auto bytes = file.read(24);
        if (bytes.size() != 24)
            return;
        const auto *data = bytes.constData();
        const auto flags = dword(data);
        const auto root = word(data + 4);
        auto &loop = metadata.loop;
        loop.available = true;
        loop.oneShot = flags & 1;
        if ((flags & 2) && root <= 127)
            loop.rootNote = root;
        loop.beats = dword(data + 12);
        loop.denominator = word(data + 16);
        loop.numerator = word(data + 18);
        loop.bpm = std::bit_cast<float>(dword(data + 20));
    }

    void info(qint64 end)
    {
        if (end - file.pos() < 4)
            return;
        const auto type = file.read(4);
        if ((type != "INFO" || !readTags) && (type != "adtl" || !readMarkers))
            return;
        for (int chunkIndex = 0; chunkIndex < 4096 && end - file.pos() >= 8; ++chunkIndex) {
            const auto header = file.read(8);
            if (header.size() != 8)
                return;
            const auto length = static_cast<qint64>(dword(header.data() + 4));
            const auto offset = file.pos();
            if (length > end - offset)
                return;
            const auto id = QByteArrayView(header).first(4);
            if (type == "adtl" && id == "labl" && length > 4 && length <= 4096 && cueLabels.size() < 4096) {
                const auto bytes = file.read(length);
                if (bytes.size() == length) {
                    const auto address = dword(bytes.data());
                    cueLabels.insert(address, decodeTag(QByteArrayView(bytes).sliced(4), encoding, language).text);
                }
            }
            const char *label = nullptr;
            if (id == "INAM") label = QT_TRANSLATE_NOOP("WaveMetadata", "Title");
            else if (id == "IART") label = QT_TRANSLATE_NOOP("WaveMetadata", "Artist");
            else if (id == "ICMT") label = QT_TRANSLATE_NOOP("WaveMetadata", "Comment");
            else if (id == "ISBJ") label = QT_TRANSLATE_NOOP("WaveMetadata", "Subject");
            else if (id == "ICRD") label = QT_TRANSLATE_NOOP("WaveMetadata", "Date");
            else if (id == "IGNR") label = QT_TRANSLATE_NOOP("WaveMetadata", "Genre");
            else if (id == "IPRD") label = QT_TRANSLATE_NOOP("WaveMetadata", "Album");
            else if (id == "ITRK" || id == "IPRT") label = QT_TRANSLATE_NOOP("WaveMetadata", "Track");
            else if (id == "ICOP") label = QT_TRANSLATE_NOOP("WaveMetadata", "Copyright");
            else if (id == "IENG") label = QT_TRANSLATE_NOOP("WaveMetadata", "Engineer");
            else if (id == "ISFT") label = QT_TRANSLATE_NOOP("WaveMetadata", "Encoder");
            else if (id == "IKEY") label = QT_TRANSLATE_NOOP("WaveMetadata", "Keywords");
            else if (id == "IARL") label = QT_TRANSLATE_NOOP("WaveMetadata", "Archival Location");
            else if (id == "ICMS") label = QT_TRANSLATE_NOOP("WaveMetadata", "Commissioned");
            else if (id == "ISRC") label = QT_TRANSLATE_NOOP("WaveMetadata", "Source");
            else if (id == "IWRI") label = QT_TRANSLATE_NOOP("WaveMetadata", "Composer");
            if (type == "INFO" && label && length <= maxTagBytes && metadata.tags.size() < maxTags)
                add(label, file.read(length));
            const auto next = offset + length;
            if (!file.seek(next + ((next < end) && (length & 1))))
                return;
        }
    }
};

void readWave(WaveReader &wave)
{
    auto &file = wave.file;
    const auto header = file.read(12);
    if (header.size() != 12 || QByteArrayView(header).last(4) != "WAVE")
        return;
    const auto magic = QByteArrayView(header).first(4);
    const bool rf64 = magic == "RF64" || magic == "BW64";
    if (!rf64 && magic != "RIFF" && magic != "RIFX")
        return;

    wave.bigEndian = magic == "RIFX";
    wave.pcm.bigEndian = wave.bigEndian;
    qint64 end = file.size();
    if (!rf64)
        end = qMin(end, static_cast<qint64>(wave.dword(header.data() + 4)) + 8);
    wave.metadata.available = true;
    for (int chunkIndex = 0; chunkIndex < 10000 && end - file.pos() >= 8; ++chunkIndex) {
        const auto chunk = file.read(8);
        if (chunk.size() != 8)
            break;
        const auto id = QByteArrayView(chunk).first(4);
        const auto offset = file.pos();
        quint64 length = wave.dword(chunk.data() + 4);
        if (rf64 && id == "data" && length == 0xffffffff && wave.hasRf64Sizes)
            length = wave.rf64DataBytes;
        if (length > static_cast<quint64>(end - offset))
            break;

        if (id == "fmt ") {
            wave.format(length);
        } else if (id == "data" && wave.pcm.dataOffset < 0) {
            wave.pcm.dataOffset = offset;
            wave.pcm.dataBytes = static_cast<qint64>(length);
        } else if ((wave.readTags || wave.readMarkers) && id == "LIST") {
            wave.info(offset + static_cast<qint64>(length));
        } else if (wave.readTags && id == "bext") {
            wave.broadcast(length);
        } else if (wave.readTags && id == "iXML") {
            wave.xml(length);
        } else if (wave.readMarkers && id == "cue ") {
            wave.cues(length);
        } else if (wave.readTags && id == "acid") {
            wave.acid(length);
        } else if (wave.readTags && id == "SNDM" && !wave.readSndm) {
            wave.readSndm = true;
            readSoundminerTags(wave.metadata.soundminerTags, file, id, length, wave.encoding, wave.language);
        } else if (wave.readTags && id == "SMED" && !wave.readSmed) {
            wave.readSmed = true;
            readSoundminerTags(wave.metadata.soundminerTags, file, id, length, wave.encoding, wave.language);
        } else if (wave.readTags && (id == "id3 " || id == "ID3 ")) {
            wave.metadata.embeddedId3 = true;
        } else if (rf64 && id == "ds64" && length >= 28) {
            const auto sizes = file.read(28);
            if (sizes.size() != 28)
                break;
            const auto riffSize = qFromLittleEndian<quint64>(sizes.data());
            if (riffSize >= 4 && riffSize < static_cast<quint64>(end - 8))
                end = static_cast<qint64>(riffSize) + 8;
            wave.rf64DataBytes = qFromLittleEndian<quint64>(sizes.data() + 8);
            wave.hasRf64Sizes = true;
        }
        if (!wave.readTags && !wave.readMarkers && wave.pcm.format && wave.pcm.dataOffset >= 0)
            return;
        const auto next = offset + static_cast<qint64>(length);
        if (!file.seek(next + ((next < end) && (length & 1))))
            break;
    }
}

} // namespace

bool isWavePath(const QString &path)
{
    const auto suffix = QFileInfo(path).suffix().toCaseFolded();
    return suffix.isEmpty() || suffix == u"wav" || suffix == u"wave" || suffix == u"bwf" || suffix == u"rf64" || suffix == u"bw64";
}

WaveMetadata readWaveMetadata(const QString &path, TagEncoding fallback, QStringView cjkLanguage, bool retainBroadcast)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    WaveReader wave{file, {}, fallback, cjkLanguage, false, {}};
    wave.retainBroadcast = retainBroadcast;
    readWave(wave);
    const auto &pcm = wave.pcm;
    wave.metadata.format = pcm.format;
    wave.metadata.blockAlign = pcm.blockAlign;
    wave.metadata.speakerMask = pcm.channelMask;
    if ((pcm.format == 1 || pcm.format == 3) && pcm.sampleRate && pcm.blockAlign && pcm.dataBytes >= 0) {
        const qint64 frames = pcm.dataBytes / pcm.blockAlign;
        const qint64 rate = pcm.sampleRate;
        if (frames / rate <= (std::numeric_limits<qint64>::max() - 999) / 1000)
            wave.metadata.durationMs = frames / rate * 1000 + frames % rate * 1000 / rate;
    }
    wave.metadata.markers = wave.markers();
    return wave.metadata;
}

QList<AudioMarker> readWaveMarkers(const QString &path, TagEncoding fallback, QStringView cjkLanguage)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    WaveReader wave{file, {}, fallback, cjkLanguage, false, {}, false};
    readWave(wave);
    return wave.markers();
}

WavePcmLayout readWavePcmLayout(QFile &file)
{
    WaveReader wave{file, {}, TagEncoding::Automatic, {}, false, {}, false, false};
    readWave(wave);
    return wave.pcm;
}

} // namespace somium
