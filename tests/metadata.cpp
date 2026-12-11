#include "audio/decoder.h"
#include "audio/recording.h"
#include "metadata/aiffmarkers.h"
#include "metadata/export.h"
#include "metadata/filemetadata.h"
#include "metadata/tagencoding.h"
#include "metadata/wavemetadata.h"
#include "metadata/writeback.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFuture>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>
#include <memory>
#include <optional>

using namespace Qt::StringLiterals;

namespace {

template <class Integer>
QByteArray littleEndian(Integer value)
{
    QByteArray bytes(sizeof(value), Qt::Uninitialized);
    qToLittleEndian(value, bytes.data());
    return bytes;
}

QByteArray chunk(QByteArrayView name, QByteArrayView payload)
{
    QByteArray bytes = name.toByteArray() + littleEndian(static_cast<quint32>(payload.size()));
    bytes.append(payload.data(), payload.size());
    if (payload.size() & 1)
        bytes.append('\0');
    return bytes;
}

bool write(const QString &path, const QByteArray &bytes)
{
    QFile fixture(path);
    return fixture.open(QIODevice::WriteOnly) && fixture.write(bytes) == bytes.size();
}

bool exerciseDecoding()
{
    using namespace somium;
    const auto gbk = QByteArray::fromHex("bdf0caf4");
    const auto shiftJis = QByteArray::fromHex("8381835e838b");
    const auto latin1 = QByteArray::fromHex("436166e9");
    const auto utf8 = QStringLiteral("金属 café").toUtf8();
    const auto utf16 = QByteArray::fromHex("fffe4100e9000000");
    for (const auto encoding : {TagEncoding::Automatic, TagEncoding::Gbk, TagEncoding::ShiftJis, TagEncoding::Latin1}) {
        if (decodeTag(utf8, encoding, u"zh-Hans").text != QStringLiteral("金属 café")
            || decodeTag(utf16, encoding, u"ja").text != QStringLiteral("Aé"))
            return false;
    }
    return decodeTag(gbk, TagEncoding::Gbk, u"ja").text == QStringLiteral("金属")
        && decodeTag(gbk, TagEncoding::Automatic, u"zh-Hans").text == QStringLiteral("金属")
        && decodeTag(shiftJis, TagEncoding::ShiftJis, u"zh-Hans").text == QStringLiteral("メタル")
        && decodeTag(shiftJis, TagEncoding::Automatic, u"ja").text == QStringLiteral("メタル")
        && decodeTag(latin1, TagEncoding::Latin1, u"ja").text == QStringLiteral("Café")
        && decodeTag(latin1, TagEncoding::Automatic, u"zh-Hans").text == QStringLiteral("Café")
        && decodeTag(latin1, TagEncoding::Gbk, u"ja").replaced;
}

bool exerciseWaveTags(const QDir &root)
{
    using namespace somium;
    const auto header = QByteArrayLiteral("WAVE") + chunk("fmt ", QByteArray::fromHex("0100010080bb00000077010002001000"));
    const auto title = chunk("INAM", QByteArray::fromHex("bdf0caf400"));
    const auto info = chunk("LIST", QByteArrayLiteral("INFO") + title);
    auto description = QByteArray::fromHex("bdf0caf4");
    description.resize(338, '\0');
    const auto broadcast = chunk("bext", description);
    const auto signal = chunk("data", QByteArray(960, '\0'));
    const auto body = header + broadcast + info + signal;
    const auto path = root.filePath(QStringLiteral("子/金属.wav"));
    if (!root.mkpath(QStringLiteral("子"))
        || !write(path, QByteArrayLiteral("RIFF") + littleEndian(static_cast<quint32>(body.size())) + body))
        return false;
    const auto expected = TagEncoding::Gbk;
    Preferences preferences;
    preferences.tagEncoding = TagEncoding::Latin1;
    preferences.folderEncodings.insert(root.absolutePath(), expected);
    const auto selected = tagEncodingForFile(preferences, path);
    const auto metadata = readWaveMetadata(path, selected, u"ja");
    return selected == expected && metadata.available && metadata.sampleRate == 48000
        && metadata.channels == 1 && metadata.bitDepth == 16 && metadata.durationMs == 10
        && metadata.tags.size() == 2 && metadata.tags.at(0).text == QStringLiteral("金属")
        && metadata.tags.at(1).text == QStringLiteral("金属") && !metadata.tags.at(1).replaced;
}

bool exerciseExport(const QDir &root)
{
    using namespace somium;
    const auto description = QStringLiteral("金属, \"scrape\"\tfast\npipe | <live>");
    const QList<MetadataField> row = {
        {QStringLiteral("file_name"), QStringLiteral("File Name"), QStringLiteral("切片.wav")},
        {QStringLiteral("description"), QStringLiteral("Description"), description},
        {QStringLiteral("hz"), QStringLiteral("Rate"), 48000},
        {QStringLiteral("bits"), QStringLiteral("Depth"), {}},
    };
    const QList<QList<MetadataField>> rows{row, row};
    const auto tsv = formatMetadata(rows, MetadataFormat::Tsv, true);
    const auto csv = formatMetadata(rows, MetadataFormat::Csv, true);
    const auto markdown = formatMetadata(rows, MetadataFormat::Markdown, true);
    const auto json = QJsonDocument::fromJson(formatMetadata({row}, MetadataFormat::Json, false).text.toUtf8());
    const auto single = QJsonDocument::fromJson(formatMetadata({row}, MetadataFormat::Json, false, true).text.toUtf8());
    if (tsv.rows != 2 || tsv.columns != 4 || !tsv.text.startsWith(u"File Name\tDescription\tRate\tDepth\n")
        || !tsv.text.contains(u"切片.wav\t\"金属, \"\"scrape\"\"\tfast\npipe | <live>\"\t48000\t")
        || !csv.text.startsWith(u"File Name,Description,Rate,Depth\r\n")
        || !csv.text.contains(u"\"金属, \"\"scrape\"\"\tfast\npipe | <live>\",48000,\r\n")
        || !markdown.text.contains(u"fast<br>pipe \\| &lt;live&gt;")
        || !json.isArray() || json.array().size() != 1 || !single.isObject()
        || single.object().value(QStringLiteral("description")).toString() != description
        || single.object().value(QStringLiteral("hz")).toInt() != 48000
        || !single.object().value(QStringLiteral("bits")).isNull())
        return false;

    const auto pattern = QStringLiteral("{{{file_name}}} | {hz} Hz | {bits} | {description} | {missing}");
    const auto expected = QStringLiteral("{切片.wav} | 48000 Hz |  | ") + description + QStringLiteral(" | ");
    const auto custom = formatMetadata(rows, MetadataFormat::Template, true, false, pattern);
    if (!custom.error.isEmpty() || custom.rows != 2 || custom.columns != 5
        || custom.text != expected + u'\n' + expected || validateMetadataTemplate(QStringLiteral("{hz")).isEmpty())
        return false;

    const QList<AudioFile> offline{{root.filePath(QStringLiteral("切片.wav")), 100, 0, true}};
    QPromise<MetadataExport> fieldSet;
    fieldSet.start();
    exportMetadata(fieldSet, offline, MetadataFormat::Tsv, MetadataScope::Custom,
        {QStringLiteral("hz"), QStringLiteral("file_name"), QStringLiteral("bits")}, false, {}, {}, {}, {row});
    fieldSet.finish();
    if (fieldSet.future().result().text != QStringLiteral("48000\t切片.wav\t"))
        return false;

    const auto customDestination = root.filePath(QStringLiteral("metadata.txt"));
    QPromise<MetadataExport> customFile;
    customFile.start();
    exportMetadata(customFile, offline, MetadataFormat::Template, MetadataScope::Custom, {}, true, {}, {},
                   customDestination, {row}, pattern);
    customFile.finish();
    QFile savedCustom(customDestination);
    if (!customFile.future().result().error.isEmpty() || !savedCustom.open(QIODevice::ReadOnly)
        || QString::fromUtf8(savedCustom.readAll()) != expected)
        return false;

    const auto destination = root.filePath(QStringLiteral("metadata.tsv"));
    QList<AudioFile> files;
    for (int index = 0; index < 500; ++index)
        files.append({root.filePath(QStringLiteral("声音_%1.wav").arg(index)), index, 0});
    const QStringList columns = {QStringLiteral("file_name"), QStringLiteral("size"), QStringLiteral("full_path")};
    QPromise<MetadataExport> promise;
    promise.start();
    exportMetadata(promise, files, MetadataFormat::Tsv, MetadataScope::VisibleColumns, columns, true, {},
                   QStringLiteral("zh-Hans"), destination);
    promise.finish();
    const auto result = promise.future().result();
    QFile saved(destination);
    if (!result.error.isEmpty() || result.rows != 500 || result.columns != 3 || !saved.open(QIODevice::ReadOnly))
        return false;
    const auto lines = QString::fromUtf8(saved.readAll()).split(u'\n');
    return lines.size() == 501 && lines.first().split(u'\t').size() == 3
        && lines.last().startsWith(u"声音_499.wav\t499\t");
}

bool exerciseProfessionalWaveTags(const QDir &root)
{
    using namespace somium;
    auto broadcast = QByteArray(602, '\0');
    qToLittleEndian(quint64{281474976710674}, broadcast.data() + 338);
    qToLittleEndian(quint16{1}, broadcast.data() + 346);
    broadcast[348] = 6;
    const auto point = littleEndian(quint32{1}) + littleEndian(quint32{7}) + littleEndian(quint32{0})
        + QByteArrayLiteral("data") + littleEndian(quint64{0}) + littleEndian(quint32{240});
    const auto label = littleEndian(quint32{7}) + QStringLiteral("切片").toUtf8() + '\0';
    const auto xml = QStringLiteral("<BWFXML><IXML_VERSION>2.0</IXML_VERSION>"
        "<PROJECT>Film</PROJECT><SCENE>42A</SCENE><TAKE>4</TAKE>"
        "<BWF_UID>urn:uuid:6b3c</BWF_UID><FAMILY_UID>family-7</FAMILY_UID><UBITS>0A0B0C0D</UBITS>"
        "<LOCATION_TYPE>Exterior</LOCATION_TYPE><LOCATION_TIME>10:31:00</LOCATION_TIME>"
        "<TAKE_TYPE>Wild track</TAKE_TYPE>"
        "<SPEED><TIMECODE_RATE>24000/1001</TIMECODE_RATE></SPEED>"
        "<TRACK_LIST><TRACK><NAME>左</NAME><LOCATION_TYPE>Interior</LOCATION_TYPE></TRACK>"
        "<TRACK><NAME>右</NAME></TRACK></TRACK_LIST></BWFXML>").toUtf8();
    const auto body = QByteArrayLiteral("WAVE")
        + chunk("fmt ", QByteArray::fromHex("0100010080bb00000077010002001000"))
        + chunk("LIST", QByteArrayLiteral("adtl") + chunk("labl", label))
        + chunk("bext", broadcast) + chunk("iXML", xml) + chunk("cue ", point)
        + chunk("data", QByteArray(960, '\0'));
    const auto path = root.filePath(QStringLiteral("broadcast.wav"));
    if (!write(path, QByteArrayLiteral("RIFF") + littleEndian(static_cast<quint32>(body.size())) + body))
        return false;
    const auto wave = readWaveMetadata(path, TagEncoding::Automatic, u"zh-Hans");
    const auto markers = readWaveMarkers(path, TagEncoding::Automatic, u"zh-Hans");
    QHash<QString, QString> tags;
    for (const auto &field : wave.tags)
        tags.insert(QString::fromLatin1(field.label), field.text);
    return markers.size() == 1 && markers.first().positionMs == 5 && markers.first().label == u"切片"
        && wave.markers.size() == 1 && wave.markers.first().positionMs == 5
        && wave.markers.first().label == u"切片" && tags.value(QStringLiteral("Project")) == u"Film"
        && tags.value(QStringLiteral("Scene")) == u"42A" && tags.value(QStringLiteral("Take")) == u"4"
        && tags.value(QStringLiteral("Timecode Rate")) == u"24000/1001"
        && tags.value(QStringLiteral("Track List")) == u"左\n右"
        && tags.value(QStringLiteral("iXML Version")) == u"2.0"
        && tags.value(QStringLiteral("BWF UID")) == u"urn:uuid:6b3c"
        && tags.value(QStringLiteral("Family UID")) == u"family-7"
        && tags.value(QStringLiteral("User Bits")) == u"0A0B0C0D"
        && tags.value(QStringLiteral("Location Type")) == u"Exterior, Interior"
        && tags.value(QStringLiteral("Location Time")) == u"10:31:00"
        && tags.value(QStringLiteral("Take Type")) == u"Wild track"
        && tags.value(QStringLiteral("Time Reference")) == u"281474976710674"
        && tags.value(QStringLiteral("UMID")).size() == 64 && tags.value(QStringLiteral("UMID")).startsWith(u"06");
}

bool exerciseReplayGain()
{
    using namespace somium;
    MediaProperties properties;
    properties.tags = {
        {QStringLiteral("replaygain_track_gain"), QStringLiteral("ReplayGain Track Gain"), QStringLiteral("-7.23 dB")},
        {QStringLiteral("replaygain_track_peak"), QStringLiteral("ReplayGain Track Peak"), QStringLiteral("0.988525")},
        {QStringLiteral("replaygain_album_gain"), QStringLiteral("ReplayGain Album Gain"), QStringLiteral("+1.50 dB")},
        {QStringLiteral("replaygain_album_peak"), QStringLiteral("ReplayGain Album Peak"), QStringLiteral("1.2")},
        {QStringLiteral("replaygain_reference_loudness"), QStringLiteral("ReplayGain Reference"),
         QStringLiteral("89.0 dB")},
        {QStringLiteral("r128_track_gain"), QStringLiteral("R128 Track Gain"), QStringLiteral("-2000")},
        {QStringLiteral("r128_album_gain"), QStringLiteral("R128 Album Gain"), QStringLiteral("-1536")},
    };
    const auto fields = streamMetadata(properties);
    const auto field = [&fields](QStringView key) -> const MetadataField * {
        const auto match = std::find_if(fields.cbegin(), fields.cend(), [key](const MetadataField &value) {
            return value.key == key.toString();
        });
        return match == fields.cend() ? nullptr : &*match;
    };
    const auto trackGain = field(u"replaygain_track_gain");
    const auto trackPeak = field(u"replaygain_track_peak");
    const auto albumGain = field(u"replaygain_album_gain");
    const auto reference = field(u"replaygain_reference_loudness");
    const auto r128Gain = field(u"r128_track_gain");
    const auto r128Album = field(u"r128_album_gain");
    return trackGain && trackPeak && albumGain && reference && r128Gain && r128Album
        && trackGain->value.toDouble() == -7.23 && trackPeak->value.toDouble() == 0.988525
        && albumGain->value.toDouble() == 1.5 && reference->value.toDouble() == 89.0
        && r128Gain->value.toDouble() == -7.8125 && r128Album->value.toDouble() == -6.0
        && metadataText(*trackGain, false).contains(u"dB") && metadataText(*trackPeak, false) == u"0.988525"
        && metadataText(*r128Gain, false).contains(u"-7.81");
}

bool exerciseAppleLoop(const QDir &root)
{
    using namespace somium;
    const QByteArray markers = QByteArray::fromHex("4d41524b0000001400020001000000f0024142000002000001e00143");
    const QByteArray common = QByteArray::fromHex("434f4d4d000000120001000177000010400ebb80000000000000");
    const auto basic = QByteArray::fromHex("6261736300000054000000010000000400420001000400040001") + QByteArray(66, '\0');
    QByteArray transients(76, '\0');
    qToBigEndian(quint32{4}, transients.data() + 72);
    for (const auto frame : {0, 240, 24000, 100000}) {
        auto record = QByteArray(24, '\0');
        record[1] = 1;
        qToBigEndian(quint32(frame), record.data() + 4);
        transients += record;
    }
    auto transientChunk = QByteArrayLiteral("trns") + QByteArray(4, '\0');
    qToBigEndian(quint32(transients.size()), transientChunk.data() + 4);
    const auto signal = QByteArray::fromHex("53534e440002ee080000000000000000") + QByteArray(192000, '\0');
    auto writeAiff = [&](const QString &path, const QByteArray &transientData) {
        const auto body = QByteArrayLiteral("AIFF") + transientChunk + transientData + markers + basic + common + signal;
        auto header = QByteArrayLiteral("FORM") + QByteArray(4, '\0');
        qToBigEndian(quint32(body.size()), header.data() + 4);
        return write(path, header + body);
    };
    const auto path = root.filePath(QStringLiteral("loop.aiff"));
    const auto invalid = root.filePath(QStringLiteral("invalid-transients.aiff"));
    if (!writeAiff(path, transients))
        return false;
    qToBigEndian(quint32{5}, transients.data() + 72);
    if (!writeAiff(invalid, transients) || readAiffMetadata(invalid, TagEncoding::Automatic, u"en").markers.size() != 2)
        return false;
    const auto metadata = mediaProperties(path, TagEncoding::Automatic, u"en"_s, true);
    const auto &cues = metadata.markers;
    QHash<QString, QVariant> tags;
    for (const auto &field : metadata.tags)
        tags.insert(field.key, field.value);
    return metadata.sampleRate == 48000 && cues.size() == 4 && cues.at(0).sourceFrame == 0
        && cues.at(0).label == u"Transient" && cues.at(1).positionMs == 5 && cues.at(1).label == u"AB"
        && cues.at(2).positionMs == 10 && cues.at(2).label == u"C" && cues.at(3).sourceFrame == 24000
        && cues.at(3).positionMs == 500 && tags.value(u"bpm"_s).toDouble() == 120
        && tags.value(u"loop_type"_s).toString() == u"Loop" && tags.value(u"beat_count"_s).toUInt() == 4
        && tags.value(u"time_signature"_s).toString() == u"4/4" && tags.value(u"root_note"_s).toString() == u"F#"
        && tags.value(u"key"_s).toString() == u"F# minor";
}

QByteArray read(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QByteArray waveForEditing(const QByteArray &audio, const QByteArray &metadata = {}, QByteArrayView extended = {})
{
    const auto format = chunk("fmt ", QByteArray::fromHex("0100010080bb00000077010002001000"));
    auto signal = chunk("data", audio);
    const auto extra = chunk("JUNK", "Preserve this chunk");
    const auto body = format + metadata + signal + extra;
    if (extended.isEmpty())
        return QByteArrayLiteral("RIFF") + littleEndian(quint32(body.size() + 4)) + "WAVE" + body;
    signal.replace(4, 4, QByteArray::fromHex("ffffffff"));
    const auto sizes = littleEndian(quint64(body.size() + 4 + 36)) + littleEndian(quint64(audio.size()))
        + littleEndian(quint64(audio.size() / 2)) + littleEndian(quint32(0));
    return extended.toByteArray() + QByteArray::fromHex("ffffffff") + "WAVE" + chunk("ds64", sizes)
        + format + metadata + signal + extra;
}

bool exerciseAcidLoop(const QDir &root)
{
    using namespace somium;
    auto acid = QByteArray::fromHex("02000000370000800000000008000000080007000000f742");
    const auto path = root.filePath(u"acid-loop.wav"_s);
    const auto check = [&](const QByteArray &data, const QHash<QString, QVariant> &expected) {
        if (!write(path, waveForEditing(QByteArray(960, '\0'), chunk("acid", data))))
            return false;
        const auto metadata = mediaProperties(path, TagEncoding::Automatic, u"en"_s);
        QHash<QString, QVariant> tags;
        for (const auto &field : metadata.tags)
            tags.insert(field.key, field.value);
        return metadata.sampleRate == 48000 && tags == expected;
    };
    if (!check(acid, {{u"loop_type"_s, u"Loop"_s}, {u"beat_count"_s, quint32(8)},
                      {u"time_signature"_s, u"7/8"_s}, {u"bpm"_s, 123.5}, {u"root_note"_s, u"G"_s}}))
        return false;
    acid.replace(0, 4, littleEndian(quint32(1)));
    acid.replace(20, 4, littleEndian(quint32(0x7fc00000)));
    return check(acid, {{u"loop_type"_s, u"One-shot"_s}, {u"beat_count"_s, quint32(8)},
                        {u"time_signature"_s, u"7/8"_s}})
        && check(acid.chopped(1), {});
}

bool exerciseSoundminer(const QDir &root)
{
    using namespace somium;
    const auto sndmRecord = [](QByteArrayView key, QByteArrayView value) {
        auto header = QByteArray(12, '\0');
        qToBigEndian(quint32(header.size() + value.size()), header.data());
        header[4] = '\xa9';
        header.replace(5, 3, key.data(), key.size());
        qToBigEndian(quint16(value.size()), header.data() + 8);
        return header + value.toByteArray();
    };
    const auto sndm = sndmRecord("des", "Legacy description") + sndmRecord("gen", "Impacts")
        + sndmRecord("xxx", "IGNORE SNDM");
    const auto smed = QByteArray::fromHex(
        "00000128e3fd75fc6f1448f2b7fd67ecea6c4a70154e0671d2a4a05a21e650a6601003c100d3aa6e30587ed95ef045a697"
        "3b6328576a4f590913ee85637e45720572ebd4955ac4190478141721e650a6601003c100d3aa6e30587ed999f7c778eef"
        "68399368c73dd73b0b43a86a461f3e77b56751faaa8638f0206674b7e08d3c20d3b79d11ce8d3ed1d355ffe34679def"
        "3745eac506c58df27f2dac27cea5e69bad1c5429a578dc4180c9226ce7f2fb205d83e86ac15d066e0cad370b7d6787b"
        "63b13b030d71f03c516c372fd300b3a5ef818b007a0ce0ad72c5e2ff7c810667a43bbfd75f6f4fc57f106ef4e896057"
        "fb368080869ab3404c773ccbac8f6dc817d3eb346ed21b05fa400593fd300b3a5ef818b04b3d8fd26b83f8ccdfb651e"
        "e41adb5a0b7fd67ecea6c4a70");
    const auto audio = QByteArray::fromHex("002000c0");
    const auto common = chunk("bext", QByteArray("Broadcast description").leftJustified(602, '\0'));
    const auto path = root.filePath(u"soundminer.bwf"_s);
    if (!write(path, waveForEditing(audio, common + chunk("SNDM", sndm) + chunk("SMED", smed))))
        return false;
    const auto before = read(path);
    const auto metadata = mediaProperties(path, TagEncoding::Automatic, u"zh-Hans"_s);
    QMultiHash<QString, QString> tags;
    for (const auto &field : metadata.tags)
        tags.insert(field.key, field.value.toString());
    QString error;
    const auto decoder = openAudio(path, error);
    std::array<float, 2> samples{};
    if (!tags.contains(u"description"_s, u"Broadcast description"_s)
        || !tags.contains(u"description"_s, u"Legacy description"_s)
        || !tags.contains(u"description"_s, u"金属 impacts"_s) || tags.value(u"library"_s) != u"Somium Foley"
        || tags.value(u"category"_s) != u"Impacts" || tags.value(u"category_id"_s) != u"METLImpt"
        || tags.contains(u"picture"_s) || tags.values().contains(u"IGNORE SNDM"_s)
        || !decoder || decoder->read(0, samples) != 2 || samples[0] != 0.25f || samples[1] != -0.5f
        || before.isEmpty() || read(path) != before)
        return false;
    return write(path, waveForEditing(audio, common + chunk("SNDM", sndm.chopped(1)) + chunk("SMED", smed.chopped(1))))
        && readWaveMetadata(path, TagEncoding::Automatic, u"en").soundminerTags.isEmpty();
}

bool writeResultOk(const somium::TagWriteResult &result, const QStringList &changed)
{
    if (result.errors.isEmpty() && result.changed == changed && !result.recoveryPending)
        return true;
    qCritical().noquote() << "Unexpected write result" << result.changed.size() << result.errors;
    return false;
}

bool exerciseMetadataWrite(const QDir &root)
{
    using namespace somium;
    const auto journal = root.filePath(u"metadata.json"_s);
    const auto path = root.filePath(u"编辑.wav"_s);
    const auto rf64 = root.filePath(u"edit.rf64"_s);
    const auto bw64 = root.filePath(u"edit.bw64"_s);
    const auto bad = root.filePath(u"bad.wav"_s);
    const auto audio = QByteArray::fromHex("78563412abcdef6480fe86411d028822");
    auto broadcast = QByteArray(602, '\0');
    broadcast.replace(256, 4, "Orig");
    broadcast.replace(346, 2, QByteArray::fromHex("0200"));
    broadcast.replace(412, 2, littleEndian(qint16(-2321)));
    broadcast.append("A=PCM,F=48000,W=16,M=mono\r\n");
    const auto xml = u"<BWFXML><PROJECT>Original</PROJECT><TAKE>1</TAKE>"
                     u"<CUSTOM xmlns:z=\"urn:example\"><z:OTHER role=\"keep\">留</z:OTHER></CUSTOM>"
                     u"<TRACK_LIST><TRACK><NAME>左</NAME></TRACK></TRACK_LIST></BWFXML>"_s.toUtf8();
    const auto tags = chunk("bext", broadcast) + chunk("iXML", xml);
    const auto original = waveForEditing(audio, tags);
    const auto unknown = chunk("smpl", "keep every byte");
    if (!write(path, original) || !write(rf64, waveForEditing(audio, unknown, "RF64"))
        || !write(bw64, waveForEditing(audio, {}, "BW64")) || !write(bad, original.chopped(1)))
        return false;
    const TagEdits edits{
        {TagField::Description, u"Bootsteps"_s}, {TagField::Project, u"金属 & <商>"_s},
        {TagField::TimeReference, u"281474976710674"_s}, {TagField::Take, {}},
        {TagField::Note, u"Line one\nLine two"_s}, {TagField::Title, u"Embedded ID3"_s},
    };
    const auto result = writeTags(journal, {path, bad, rf64, bw64}, edits, true);
    if (result.errors.size() != 1 || result.recoveryPending || result.changed != QStringList{path, rf64, bw64}
        || QFileInfo::exists(journal) || read(bad) != original.chopped(1)) {
        qCritical().noquote() << result.errors << result.changed;
        return false;
    }
    const auto verified = verifyEmbeddedTags({path, bad, rf64, bw64});
    if (!verified.inspection || verified.verified != 3 || verified.errors.size() != 1)
        return false;
    const auto after = read(path);
    if (!after.contains(chunk("data", audio)) || !after.contains(chunk("JUNK", "Preserve this chunk"))
        || !after.contains("<z:OTHER role=\"keep\">") || !after.contains("A=PCM,F=48000,W=16,M=mono\r\n")
        || !read(rf64).contains(unknown))
        return false;
    for (const auto &input : {path, rf64, bw64}) {
        const auto metadata = readWaveMetadata(input, TagEncoding::Automatic, u"zh-Hans");
        QHash<QString, QString> values;
        for (const auto &field : metadata.tags)
            values.insert(QString::fromLatin1(field.label), field.text);
        if (metadata.sampleRate != 48000 || values.value(u"Description"_s) != u"Bootsteps"
            || values.value(u"Project"_s) != u"金属 & <商>" || values.value(u"Time Reference"_s) != u"281474976710674"
            || values.value(u"Note"_s) != u"Line one\nLine two" || values.contains(u"Take"_s)
            || !metadata.embeddedId3 || !read(input).contains("Embedded ID3"))
            return false;
        if (input == path && (values.value(u"Track List"_s) != u"左" || values.value(u"Originator"_s) != u"Orig"
                             || values.value(u"Integrated Loudness"_s) != u"-23.21"))
            return false;
        QFile stream(input);
        if (!stream.open(QIODevice::ReadOnly))
            return false;
        const auto pcm = readWavePcmLayout(stream);
        if (pcm.dataBytes != audio.size() || !stream.seek(pcm.dataOffset) || stream.read(pcm.dataBytes) != audio)
            return false;
    }
    const auto backups = root.entryList({u"编辑.wav.somium-*.bak"_s}, QDir::Files);
    if (backups.size() != 1 || read(root.filePath(backups.constFirst())) != original)
        return false;
    const auto noChange = writeTags(journal, {path, path, rf64, bw64}, edits, true);
    if (!writeResultOk(noChange, {}) || noChange.unchanged != 3 || read(path) != after
        || root.entryList({u"编辑.wav.somium-*.bak"_s}, QDir::Files) != backups)
        return false;
    const auto invalid = writeTags(journal, {path}, {{TagField::Description, u"金属"_s}}, false);
    if (invalid.errors.isEmpty() || read(path) != after)
        return false;

    const auto duplicate = waveForEditing(audio, chunk("iXML", "<BWFXML><PROJECT>A</PROJECT><PROJECT>B</PROJECT></BWFXML>"));
    const auto unsafe = waveForEditing(audio, chunk("iXML", "<!DOCTYPE BWFXML [<!ENTITY data SYSTEM '/tmp/test'>]>"
                                                           "<BWFXML><PROJECT>&data;</PROJECT></BWFXML>"));
    for (const auto &malformed : {duplicate, unsafe}) {
        if (!write(bad, malformed) || writeTags(journal, {bad}, {{TagField::Project, u"New"_s}}, false).errors.isEmpty()
            || read(bad) != malformed)
            return false;
    }
    const auto conflict = waveForEditing(audio, chunk("iXML", "<BWFXML><PROJECT>External</PROJECT></BWFXML>"));
    const auto revisionChanged = writeTags(journal, {path}, {{TagField::Project, u"Conflict"_s}}, false,
        {{}, {}, [&](TagWriteBoundary boundary) {
            if (boundary == TagWriteBoundary::Prepared)
                write(path, conflict);
        }});
    return !revisionChanged.errors.isEmpty() && !revisionChanged.recoveryPending && read(path) == conflict
        && !QFileInfo::exists(journal);
}

bool exerciseGroupedWrite(const QDir &root)
{
    using namespace somium;
    const auto journal = root.filePath(u"grouped.json"_s);
    const auto first = root.filePath(u"grouped-a.wav"_s);
    const auto second = root.filePath(u"grouped-b.wav"_s);
    const auto plain = root.filePath(u"grouped.txt"_s);
    const auto audio = QByteArray::fromHex("78563412abcdef6480fe86411d028822");
    const auto original = waveForEditing(audio);
    if (!write(first, original) || !write(second, original) || !write(plain, "not audio"))
        return false;

    // A field key has to reach the value the readers report, otherwise the
    // editor would have nothing to echo for the field being overwritten.
    const auto descriptionKeys = tagFieldKeys(TagField::Description);
    if (descriptionKeys.isEmpty() || descriptionKeys.constFirst() != u"description"_s)
        return false;

    const QList<TagWriteGroup> mixed{
        {TagFormat::Wave, {first, second}, {{TagField::Description, u"Grouped"_s}}},
        {TagFormat::Unsupported, {plain}, {{TagField::Title, u"Skip"_s}}},
    };
    const auto rejected = writeTagGroups(journal, mixed, false);
    if (rejected.errors.isEmpty() || read(first) != original || read(second) != original)
        return false;

    const auto result = writeTagGroups(journal,
        {{TagFormat::Wave, {first, second}, {{TagField::Description, u"Grouped"_s}}}}, false);
    if (!writeResultOk(result, {first, second}) || read(plain) != "not audio")
        return false;
    for (const auto &path : {first, second}) {
        const auto properties = mediaProperties(path, TagEncoding::Automatic, u"zh-Hans"_s);
        QString value;
        for (const auto &tag : properties.tags) {
            if (tag.key == descriptionKeys.constFirst())
                value = tag.value.toString();
        }
        if (value != u"Grouped")
            return false;
    }
    return true;
}

bool killAtBoundary(const QStringList &arguments)
{
    QProcess child;
    child.setProgram(QCoreApplication::applicationFilePath());
    child.setArguments(arguments);
    child.start();
    if (!child.waitForStarted(5000))
        return false;
    const bool stopped = child.waitForReadyRead(5000) && child.readAllStandardOutput().startsWith("boundary");
    child.kill();
    const bool killed = child.waitForFinished(5000) && child.exitStatus() == QProcess::CrashExit;
    return stopped && killed;
}

bool exerciseMetadataRecovery(const QDir &root)
{
    using namespace somium;
    const auto working = root.filePath(u"recovery"_s);
    const auto audio = QByteArray::fromHex("78563412abcdef6480fe86411d028822");
    const auto original = waveForEditing(audio);
    const auto run = [&](TagWriteBoundary boundary, bool keep, std::optional<TagWriteBoundary> recoveryBoundary) {
        const auto label = QString::number(int(boundary)) + QString::number(keep)
            + QString::number(recoveryBoundary ? int(*recoveryBoundary) : -1);
        const auto folder = QDir(working).filePath(label);
        const auto path = QDir(folder).filePath(u"source.wav"_s);
        const auto journal = QDir(folder).filePath(u"tags.json"_s);
        if (!QDir().mkpath(folder) || !write(path, original)
            || !killAtBoundary({u"--kill-write"_s, journal, path, QString::number(int(boundary)), QString::number(keep)})
            || !QFileInfo::exists(journal))
            return false;
        if (recoveryBoundary
            && !killAtBoundary({u"--kill-recovery"_s, journal, path, QString::number(int(*recoveryBoundary)), u"0"_s}))
            return false;
        const auto result = recoverTagWrite(journal);
        const auto replaced = boundary == TagWriteBoundary::Replaced || boundary == TagWriteBoundary::OriginalReleased;
        const auto backup = QDir(folder).entryList({u"*.bak"_s}, QDir::Files);
        const auto bytes = read(path);
        const auto stage = QDir(folder).entryList({u".somium-tag-*"_s}, QDir::Files | QDir::Hidden);
        return writeResultOk(result, replaced ? QStringList{path} : QStringList{})
            && !QFileInfo::exists(journal) && stage.isEmpty()
            && (replaced ? bytes.contains("Updated") && bytes.contains(chunk("data", audio)) : bytes == original)
            && (replaced && keep ? backup.size() == 1 && read(QDir(folder).filePath(backup.constFirst())) == original
                                : backup.isEmpty());
    };
    return run(TagWriteBoundary::StageCreated, false, {})
        && run(TagWriteBoundary::Prepared, false, TagWriteBoundary::RecoveryStarted)
        && run(TagWriteBoundary::Replaced, true, TagWriteBoundary::OriginalReleased)
        && run(TagWriteBoundary::Replaced, false, TagWriteBoundary::OriginalReleased)
        && run(TagWriteBoundary::OriginalReleased, true, {});
}

bool exerciseLateConflict(const QDir &root)
{
    using namespace somium;
    const auto folder = QDir(root.filePath(u"late-conflict"_s));
    const auto path = folder.filePath(u"source.wav"_s);
    const auto journal = folder.filePath(u"recovery.json"_s);
    const auto original = waveForEditing(QByteArray(960, '\0'));
    const auto external = waveForEditing(QByteArray(960, '\x19'));
    if (!QDir().mkpath(folder.absolutePath()) || !write(path, original))
        return false;
    bool modifiedDisplaced = false;
    const auto result = writeTags(journal, {path}, {{TagField::Description, u"Somium"_s}}, false,
        {{}, {}, [&](TagWriteBoundary boundary) {
            if (boundary != TagWriteBoundary::Replaced)
                return;
#ifdef Q_OS_WIN
            const QString pattern = u".somium-tag-*.old"_s;
#else
            const QString pattern = u".somium-tag-*.new"_s;
#endif
            const auto displaced = folder.entryList({pattern}, QDir::Files | QDir::Hidden);
            if (displaced.size() == 1)
                modifiedDisplaced = write(folder.filePath(displaced.constFirst()), external);
        }});
    return modifiedDisplaced && result.changed.isEmpty() && result.errors.size() == 1 && !result.recoveryPending
        && read(path) == external && !QFileInfo::exists(journal)
        && folder.entryList({u".somium-tag-*"_s}, QDir::Files | QDir::Hidden).isEmpty();
}

QByteArray flacFrames(QByteArrayView file)
{
    if (!file.startsWith("fLaC"))
        return {};
    auto rest = file.sliced(4);
    while (rest.size() >= 4) {
        const auto header = qFromBigEndian<quint32>(rest.data());
        const auto length = header & 0xffffff;
        if (rest.size() - 4 < length)
            return {};
        rest = rest.sliced(length + 4);
        if (header & 0x80000000u)
            return rest.toByteArray();
    }
    return {};
}

bool exerciseFlacWrite(const QDir &root)
{
    using namespace somium;
    const auto factory = reinterpret_cast<OpenRecordingEncoder>(resolveMediaSymbol("somium_open_recording_encoder"));
    const auto path = root.filePath(u"comment.flac"_s);
    const auto journal = root.filePath(u"flac.json"_s);
    QFile output(path);
    if (!factory || !output.open(QIODevice::ReadWrite))
        return false;
    QString error;
    std::unique_ptr<RecordingEncoder> encoder(factory(output, {0, 48000, 1, 0, 4}, RecordingFormat::Flac, error));
    std::array<float, 4800> samples{};
    samples[1] = 0.5f;
    if (!encoder || !encoder->append(samples, error) || !encoder->finalize(error)) {
        qCritical().noquote() << error;
        return false;
    }
    encoder.reset();
    output.close();
    const auto bytes = read(path);
    const auto audio = flacFrames(bytes);
    if (audio.isEmpty())
        return false;
    const auto title = u"中文 title"_s;
    const auto first = writeTags(journal, {path}, {{TagField::Title, title}, {TagField::Artist, u"Artist"_s}}, false);
    if (!writeResultOk(first, {path}))
        return false;
    const auto edited = read(path);
    if (!edited.contains("TITLE=" + title.toUtf8()) || !edited.contains("ARTIST=Artist")
        || flacFrames(edited) != audio)
        return false;
    const auto second = writeTags(journal, {path}, {{TagField::Title, {}}, {TagField::Album, u"New album"_s}}, true);
    if (!writeResultOk(second, {path}))
        return false;
    const auto after = read(path);
    const auto backups = root.entryList({u"comment.flac.somium-*.bak"_s}, QDir::Files);
    if (after.contains("TITLE=") || !after.contains("ARTIST=Artist") || !after.contains("ALBUM=New album")
        || flacFrames(after) != audio || backups.size() != 1 || read(root.filePath(backups.constFirst())) != edited)
        return false;
    auto decoder = openAudio(path, error);
    std::array<float, 4800> decoded{};
    if (!decoder || decoder->read(0, decoded) != decoded.size() || samples != decoded)
        return false;
    decoder.reset();

    auto withoutComments = bytes.first(42);
    withoutComments[4] = char(0x80);
    withoutComments += audio;
    if (!write(path, withoutComments))
        return false;
    const auto inserted = writeTags(journal, {path}, {{TagField::Title, title}}, false);
    const auto insertedBytes = read(path);
    if (!writeResultOk(inserted, {path}) || !insertedBytes.contains("TITLE=" + title.toUtf8())
        || flacFrames(insertedBytes) != audio)
        return false;
    const auto malformed = withoutComments.first(42) + QByteArray("broken");
    return write(path, malformed) && !writeTags(journal, {path}, {{TagField::Title, title}}, true).errors.isEmpty()
        && read(path) == malformed;
}

bool exerciseMp3Write(const QDir &root, const QString &ffmpeg)
{
    using namespace somium;
    const auto payload = [](QByteArray bytes) {
        if (bytes.startsWith("ID3") && bytes.size() >= 10) {
            const auto tagLength = (quint32(bytes.at(6)) << 21) | (quint32(bytes.at(7)) << 14)
                | (quint32(bytes.at(8)) << 7) | quint32(bytes.at(9));
            bytes.remove(0, 10 + tagLength);
        }
        if (bytes.size() >= 128 && QByteArrayView(bytes).sliced(bytes.size() - 128).startsWith("TAG"))
            bytes.chop(128);
        return bytes;
    };
    const auto journal = root.filePath(u"mp3.json"_s);
    for (const auto version : {0, 3, 4}) {
        const auto path = root.filePath(u"v%1.mp3"_s.arg(version));
        QProcess generate;
        generate.start(ffmpeg, {u"-v"_s, u"error"_s, u"-f"_s, u"lavfi"_s, u"-i"_s,
            u"sine=frequency=440:duration=0.1"_s, u"-metadata"_s, u"title=Original"_s,
            u"-metadata"_s, u"artist=Keep me"_s, u"-id3v2_version"_s, QString::number(version),
            u"-write_id3v1"_s, u"1"_s, path});
        if (!generate.waitForFinished(5000) || generate.exitCode() != 0) {
            qCritical().noquote() << generate.readAllStandardError();
            return false;
        }
        const auto original = read(path);
        const auto audio = payload(original);
        if (audio.isEmpty())
            return false;
        const TagEdits edits{{TagField::Title, u"新しい音"_s}, {TagField::Date, u"2024"_s}, {TagField::TrackNumber, u"3/8"_s}};
        if (!writeResultOk(writeTags(journal, {path}, edits, false), {path}))
            return false;
        const auto encoded = read(path);
        if (payload(encoded) != audio || !encoded.startsWith("ID3") || encoded.at(3) != (version == 3 ? 3 : 4))
            return false;
        const auto properties = mediaProperties(path, TagEncoding::Automatic, u"ja"_s);
        const auto title = std::find_if(properties.tags.cbegin(), properties.tags.cend(), [](const auto &field) {
            return field.label.compare(u"Title"_s, Qt::CaseInsensitive) == 0;
        });
        if (title == properties.tags.cend() || title->value.toString() != u"新しい音")
            return false;
        const auto unchanged = writeTags(journal, {path}, edits, true);
        if (!writeResultOk(unchanged, {}) || unchanged.unchanged != 1)
            return false;
        if (!writeResultOk(writeTags(journal, {path}, {{TagField::Title, {}}}, true), {path}))
            return false;
        const auto cleared = read(path);
        if (payload(cleared) != audio || cleared.contains("TIT2") || (version && !cleared.contains("Keep me")))
            return false;
        auto invalid = encoded;
        invalid[5] = char(0x80);
        if (!write(path, invalid) || writeTags(journal, {path}, edits, false).errors.isEmpty() || read(path) != invalid)
            return false;
    }
    return true;
}

QByteArray oggAudio(QByteArrayView bytes)
{
    while (bytes.size() >= 27 && bytes.startsWith("OggS")) {
        if (qFromLittleEndian<quint64>(bytes.data() + 6) > 0
            && qFromLittleEndian<quint64>(bytes.data() + 6) != std::numeric_limits<quint64>::max())
            return bytes.toByteArray();
        const auto segments = quint8(bytes.at(26));
        if (bytes.size() < 27 + segments)
            return {};
        qsizetype length = 27 + segments;
        for (char segment : bytes.sliced(27, segments))
            length += quint8(segment);
        if (length > bytes.size())
            return {};
        bytes = bytes.sliced(length);
    }
    return {};
}

bool exerciseOggWrite(const QDir &root, const QString &ffmpeg)
{
    using namespace somium;
    const auto journal = root.filePath(u"ogg.json"_s);
    for (const auto opus : {false, true}) {
        const auto path = root.filePath(opus ? u"comments.opus"_s : u"comments.ogg"_s);
        QProcess generate;
        generate.start(ffmpeg, {u"-v"_s, u"error"_s, u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=frequency=440:duration=0.4"_s,
            u"-c:a"_s, opus ? u"libopus"_s : u"libvorbis"_s, u"-metadata"_s, u"title=Before"_s,
            u"-metadata"_s, u"artist=Keep me"_s, path});
        if (!generate.waitForFinished(5000) || generate.exitCode() != 0) {
            qCritical().noquote() << generate.readAllStandardError();
            return false;
        }
        const auto original = read(path);
        const auto originalPages = oggAudio(original);
        const auto title = QString(8000, u'声');
        if (originalPages.isEmpty() || !writeResultOk(writeTags(journal, {path}, {{TagField::Title, title}}, true), {path}))
            return false;
        const auto updated = read(path);
        if (!updated.contains(title.toUtf8()) || !updated.contains("Keep me") || oggAudio(updated) != originalPages)
            return false;
        QString error;
        auto decoder = openAudio(path, error);
        std::array<float, 4096> samples{};
        if (!decoder || decoder->read(0, samples) != samples.size())
            return false;
        decoder.reset();
        const auto repeated = writeTags(journal, {path}, {{TagField::Title, title}}, false);
        if (!writeResultOk(repeated, {}) || repeated.unchanged != 1)
            return false;
        if (!writeResultOk(writeTags(journal, {path}, {{TagField::Title, {}}}, false), {path}))
            return false;
        const auto cleared = read(path);
        if (cleared.contains("title=") || cleared.contains("TITLE=") || oggAudio(cleared) != originalPages)
            return false;
        auto corrupt = updated;
        corrupt[22] = char(quint8(corrupt.at(22)) ^ 1);
        if (!write(path, corrupt) || writeTags(journal, {path}, {{TagField::Title, title}}, false).errors.isEmpty()
            || read(path) != corrupt)
            return false;
    }
    return true;
}

bool exerciseLargeWrite(const QDir &root)
{
    using namespace somium;
    constexpr int count = 1000;
    QByteArray audio(24 * 1024 * 1024, Qt::Uninitialized);
    for (qsizetype index = 0; index < audio.size(); ++index)
        audio[index] = char((index ^ (index >> 8)) & 0xff);
    QStringList paths;
    QList<QByteArray> expected;
    for (int index = 0; index < count; ++index) {
        audio.replace(0, 4, littleEndian(quint32(index)));
        expected.append(QCryptographicHash::hash(audio, QCryptographicHash::Sha256));
        const auto path = root.filePath(u"large-%1.wav"_s.arg(index));
        const auto contents = index % 3 == 0 ? waveForEditing(audio) : waveForEditing(audio, {}, index % 3 == 1 ? "RF64" : "BW64");
        if (!write(path, contents))
            return false;
        paths.append(path);
    }
    const auto result = writeTags(root.filePath(u"large-write.json"_s), paths,
                                  {{TagField::Description, u"Batch verified"_s}, {TagField::Project, u"收音"_s}}, false,
                                  {{}, [](int done, int) {
                                      if (done && done % 100 == 0)
                                          qInfo() << "Edited" << done << "files";
                                  }, {}});
    if (!writeResultOk(result, paths))
        return false;
    for (int index = 0; index < count; ++index) {
        QFile file(paths.at(index));
        if (!file.open(QIODevice::ReadOnly))
            return false;
        const auto pcm = readWavePcmLayout(file);
        if (pcm.dataBytes != audio.size() || !file.seek(pcm.dataOffset)
            || QCryptographicHash::hash(file.read(pcm.dataBytes), QCryptographicHash::Sha256) != expected.at(index))
            return false;
        const auto metadata = readWaveMetadata(paths.at(index), TagEncoding::Automatic, u"zh-Hans");
        if (std::none_of(metadata.tags.cbegin(), metadata.tags.cend(), [](const WaveTag &tag) { return tag.text == u"收音"; }))
            return false;
    }
    return true;
}

bool exerciseRf64Write(const QDir &root)
{
    using namespace somium;
    constexpr qint64 audioBytes = (qint64{1} << 32) + 512;
    const auto path = root.filePath(u"long.rf64"_s);
    const auto journal = root.filePath(u"long.json"_s);
    const auto sizes = littleEndian(quint64(audioBytes + 72)) + littleEndian(quint64(audioBytes))
        + littleEndian(quint64(audioBytes / 2)) + littleEndian(quint32(0));
    const auto format = chunk("fmt ", QByteArray::fromHex("0100010080bb00000077010002001000"));
    const auto fileHeader = QByteArrayLiteral("RF64") + QByteArray::fromHex("ffffffff") + "WAVE" + chunk("ds64", sizes)
        + format + QByteArrayLiteral("data") + QByteArray::fromHex("ffffffff");
    QFile file(path);
    const auto head = QByteArray::fromHex("ffff4200");
    const auto tail = QByteArray::fromHex("23001040fffe");
    if (!file.open(QIODevice::ReadWrite) || file.write(fileHeader) != fileHeader.size()
        || file.write(head) != head.size() || !file.seek(fileHeader.size() + audioBytes - tail.size())
        || file.write(tail) != tail.size())
        return false;
    file.close();
    const auto result = writeTags(journal, {path}, {{TagField::Description, u"RF64 long write"_s}}, false);
    if (!writeResultOk(result, {path}) || !file.open(QIODevice::ReadOnly))
        return false;
    const auto wave = readWavePcmLayout(file);
    if (wave.dataBytes != audioBytes || !file.seek(wave.dataOffset) || file.read(head.size()) != head
        || !file.seek(wave.dataOffset + wave.dataBytes - tail.size()) || file.read(tail.size()) != tail)
        return false;
    const auto tags = readWaveMetadata(path, TagEncoding::Automatic, u"en").tags;
    return std::any_of(tags.cbegin(), tags.cend(), [](const WaveTag &tag) { return tag.text == u"RF64 long write"; });
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication application(argc, argv);
    const auto args = application.arguments();
    if (args.size() == 6 && (args.at(1) == u"--kill-write" || args.at(1) == u"--kill-recovery")) {
        using namespace somium;
        const auto stop = static_cast<TagWriteBoundary>(args.at(4).toInt());
        const TagWriteCallbacks callbacks{{}, {}, [stop](TagWriteBoundary boundary) {
            if (stop == boundary) {
                std::puts("boundary");
                std::fflush(stdout);
                QThread::sleep(30);
            }
        }};
        if (args.at(1) == u"--kill-recovery")
            return recoverTagWrite(args.at(2), callbacks).recoveryPending ? 1 : 0;
        return writeTags(args.at(2), {args.at(3)}, {{TagField::Description, u"Updated"_s}}, args.at(5) == u"1", callbacks)
            .errors.isEmpty() ? 0 : 1;
    }
    if (args.size() == 2 && args.at(1) == u"--write-large") {
        const QTemporaryDir directory;
        return directory.isValid() && exerciseLargeWrite(QDir(directory.path())) ? 0 : 1;
    }
    if (args.size() == 2 && args.at(1) == u"--write-rf64") {
        const QTemporaryDir directory;
        if (directory.isValid() && exerciseRf64Write(QDir(directory.path())))
            return 0;
        qCritical("RF64 metadata write-back fixture failed.");
        return 1;
    }
    if (args.size() == 3 && args.at(1) == u"--write-compressed") {
        const QTemporaryDir directory;
        if (directory.isValid() && exerciseMp3Write(QDir(directory.path()), args.at(2))
            && exerciseOggWrite(QDir(directory.path()), args.at(2)))
            return 0;
        qCritical("MP3 or Ogg metadata write-back fixture failed.");
        return 1;
    }
    if (!exerciseDecoding()) {
        qCritical("UTF and legacy metadata encoding fixture failed.");
        return 1;
    }
    const QTemporaryDir directory;
    if (!directory.isValid() || !exerciseWaveTags(QDir(directory.path()))
        || !exerciseProfessionalWaveTags(QDir(directory.path())) || !exerciseAcidLoop(QDir(directory.path()))
        || !exerciseAppleLoop(QDir(directory.path())) || !exerciseSoundminer(QDir(directory.path()))
        || !exerciseReplayGain()) {
        qCritical("WAV metadata fixture failed.");
        return 1;
    }
    if (!exerciseExport(QDir(directory.path()))) {
        qCritical("Metadata export verification failed.");
        return 1;
    }
#if defined(Q_OS_LINUX) || defined(Q_OS_WIN)
    if (!exerciseMetadataWrite(QDir(directory.path())) || !exerciseMetadataRecovery(QDir(directory.path()))
        || !exerciseLateConflict(QDir(directory.path())) || !exerciseGroupedWrite(QDir(directory.path()))
        || !exerciseFlacWrite(QDir(directory.path()))) {
        qCritical("Metadata write-back or recovery fixture failed.");
        return 1;
    }
#endif
    return 0;
}
