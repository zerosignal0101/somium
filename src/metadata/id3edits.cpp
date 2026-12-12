#include "metadata/id3edits.h"

#include <QCoreApplication>
#include <QFile>
#include <QRegularExpression>
#include <QSet>
#include <QtEndian>

#include <algorithm>
#include <array>

namespace somium {
namespace {

struct Id3Field
{
    TagField field;
    const char *id;
    const char *label;
    const char *version3Id = nullptr;
};

constexpr auto fields = std::to_array<Id3Field>({
    {TagField::Title, "TIT2", QT_TRANSLATE_NOOP("TagWrite", "ID3 Title")},
    {TagField::Artist, "TPE1", QT_TRANSLATE_NOOP("TagWrite", "ID3 Artist")},
    {TagField::Album, "TALB", QT_TRANSLATE_NOOP("TagWrite", "ID3 Album")},
    {TagField::AlbumArtist, "TPE2", QT_TRANSLATE_NOOP("TagWrite", "ID3 Album Artist")},
    {TagField::Genre, "TCON", QT_TRANSLATE_NOOP("TagWrite", "ID3 Genre")},
    {TagField::Date, "TDRC", QT_TRANSLATE_NOOP("TagWrite", "ID3 Recording Year (YYYY)"), "TYER"},
    {TagField::TrackNumber, "TRCK", QT_TRANSLATE_NOOP("TagWrite", "ID3 Track Number")},
    {TagField::Copyright, "TCOP", QT_TRANSLATE_NOOP("TagWrite", "ID3 Copyright")},
});

constexpr qsizetype maxTagBytes = 16 * 1024 * 1024;
constexpr int headerBytes = 10;

struct TagWriteText {
    Q_DECLARE_TR_FUNCTIONS(TagWrite)
};

bool readSize(QByteArrayView data, bool synchsafe, quint32 &size)
{
    size = 0;
    for (const auto character : data) {
        const auto byte = quint8(character);
        if (synchsafe && byte > 0x7f)
            return false;
        size = (size << (synchsafe ? 7 : 8)) | byte;
    }
    return true;
}

QByteArray writeSize(quint32 size, bool synchsafe)
{
    QByteArray data(4, '\0');
    for (int offset = 3; offset >= 0; --offset) {
        data[offset] = char(size & (synchsafe ? 0x7f : 0xff));
        size >>= synchsafe ? 7 : 8;
    }
    return data;
}

bool parseHeader(QByteArrayView header, int &version, quint32 &length)
{
    if (header.size() != headerBytes || !header.startsWith("ID3"))
        return false;
    version = quint8(header[3]);
    return (version == 3 || version == 4) && header[4] == 0 && header[5] == 0
        && readSize(header.last(4), true, length) && length <= maxTagBytes;
}

QByteArray makeFrame(const QByteArray &id, const QString &value, int version)
{
    if (value.isEmpty())
        return {};
    QByteArray text;
    if (version == 3) {
        if (std::all_of(value.begin(), value.end(), [](QChar letter) { return letter.unicode() <= 0xff; })) {
            text = '\0' + value.toLatin1();
        } else {
            text = QByteArray("\x01\xff\xfe", 3);
            const auto start = text.size();
            text.resize(start + value.size() * 2);
            for (qsizetype index = 0; index < value.size(); ++index)
                qToLittleEndian<quint16>(value.at(index).unicode(), text.data() + start + index * 2);
        }
    } else {
        text = '\x03' + value.toUtf8();
    }
    return id + writeSize(text.size(), version == 4) + QByteArray(2, '\0') + text;
}

bool updateFrames(QByteArrayView source, const TagEdits &edits, int version, QByteArray &updated)
{
    QMap<QByteArray, QString> updates;
    for (const auto &field : fields) {
        if (const auto value = edits.constFind(field.field); value != edits.cend())
            updates.insert(version == 3 && field.version3Id ? field.version3Id : field.id, *value);
    }
    QSet<QByteArray> seen;
    while (!source.isEmpty() && source[0] != '\0') {
        if (source.size() < headerBytes)
            return false;
        const auto id = source.first(4);
        if (!std::all_of(id.begin(), id.end(), [](char value) {
            return (value >= 'A' && value <= 'Z') || (value >= '0' && value <= '9');
        }))
            return false;
        quint32 size = 0;
        if (!readSize(source.sliced(4, 4), version == 4, size) || size == 0 || size > source.size() - headerBytes)
            return false;
        const auto frame = source.first(headerBytes + size);
        source = source.sliced(frame.size());
        const auto key = id.toByteArray();
        const auto edit = updates.constFind(key);
        if (edit == updates.cend()) {
            updated.append(frame.data(), frame.size());
        } else {
            if (frame[8] != '\0' || frame[9] != '\0' || seen.contains(key))
                return false;
            seen.insert(key);
            updated += makeFrame(key, *edit, version);
        }
    }
    if (!std::all_of(source.begin(), source.end(), [](char byte) { return byte == '\0'; }))
        return false;
    for (auto edit = updates.cbegin(); edit != updates.cend(); ++edit) {
        if (!seen.contains(edit.key()))
            updated += makeFrame(edit.key(), edit.value(), version);
    }
    return updated.size() <= maxTagBytes;
}

void updateLegacy(QByteArray &legacy, const TagEdits &edits)
{
    const auto assign = [&](TagField field, qsizetype offset, qsizetype width) {
        const auto value = edits.constFind(field);
        if (value == edits.cend())
            return;
        const auto latin = value->toLatin1();
        const auto compatible = latin.size() <= width && QString::fromLatin1(latin) == *value;
        legacy.replace(offset, width, compatible ? latin.leftJustified(width, '\0') : QByteArray(width, '\0'));
    };
    assign(TagField::Title, 3, 30);
    assign(TagField::Artist, 33, 30);
    assign(TagField::Album, 63, 30);
    assign(TagField::Date, 93, 4);
    if (const auto track = edits.constFind(TagField::TrackNumber);
        track != edits.cend() && legacy.at(125) == '\0' && legacy.at(126) != '\0') {
        const auto number = track->section(u'/', 0, 0).toInt();
        legacy[126] = number > 0 && number <= 255 ? char(number) : '\0';
    }
    if (edits.contains(TagField::Genre))
        legacy[127] = char(0xff);
}

bool validMp3Header(QByteArrayView frame)
{
    if (frame.size() != 4)
        return false;
    const auto format = quint8(frame[1]);
    const auto bitrate = quint8(frame[2]) >> 4;
    return quint8(frame[0]) == 0xff && (format & 0xe6) == 0xe2 && (format & 0x18) != 0x08
        && bitrate > 0 && bitrate < 15 && (quint8(frame[2]) & 0x0c) != 0x0c;
}

} // namespace

bool isId3Field(TagField field)
{
    return std::any_of(fields.begin(), fields.end(), [field](const Id3Field &item) { return item.field == field; });
}

QList<TagFieldInfo> id3TagFields()
{
    QList<TagFieldInfo> result;
    for (const auto &field : fields)
        result.append({field.field, TagWriteText::tr(field.label)});
    return result;
}

QString validateId3TagEdits(const TagEdits &edits)
{
    static const QRegularExpression year(QStringLiteral("\\A[0-9]{4}\\z"));
    for (auto edit = edits.cbegin(); edit != edits.cend(); ++edit) {
        const auto field = std::find_if(fields.begin(), fields.end(), [&](const Id3Field &item) {
            return item.field == edit.key();
        });
        if (field == fields.end())
            return TagWriteText::tr("Unknown ID3 field.");
        if (!edit.value().isValidUtf16() || edit.value().contains(QChar::Null) || edit.value().size() > 16384
            || (field->field == TagField::Date && !edit.value().isEmpty() && !year.match(edit.value()).hasMatch()))
            return TagWriteText::tr("Invalid value for %1.").arg(TagWriteText::tr(field->label));
    }
    return {};
}

bool updateId3Tag(QByteArrayView original, const TagEdits &edits, QByteArray &updated, QString &error)
{
    int version = 4;
    quint32 length = 0;
    if (!original.isEmpty() && (!parseHeader(original.first(qMin(original.size(), qsizetype(headerBytes))), version, length)
        || original.size() < headerBytes + length)) {
        error = TagWriteText::tr("The ID3 tag has an unsupported version, flags, or size.");
        return false;
    }
    QByteArray frames;
    if (!original.isEmpty()) {
        const auto tail = original.sliced(headerBytes + length);
        if (!std::all_of(tail.begin(), tail.end(), [](char byte) { return byte == '\0'; })) {
            error = TagWriteText::tr("The ID3 tag has unexpected trailing bytes.");
            return false;
        }
    }
    if (!updateFrames(original.isEmpty() ? QByteArrayView{} : original.sliced(headerBytes, length), edits, version, frames)) {
        error = TagWriteText::tr("The ID3 tag has malformed, flagged or duplicate edited frames.");
        return false;
    }
    if (original.isEmpty() && frames.isEmpty())
        return true;
    if (frames.size() < length)
        frames.resize(length, '\0');
    updated = QByteArrayLiteral("ID3") + char(version) + QByteArray(2, '\0') + writeSize(frames.size(), true) + frames;
    if (!original.isEmpty())
        updated.append(original.data() + headerBytes + length, original.size() - headerBytes - length);
    return true;
}

bool planMp3Edits(QFile &source, const TagEdits &edits, QList<TagPatch> &patches, QString &error)
{
    if (!source.seek(0))
        return false;
    const auto header = source.read(headerBytes);
    QByteArray tag;
    if (header.startsWith("ID3")) {
        int version = 0;
        quint32 length = 0;
        if (!parseHeader(header, version, length) || length > source.size() - source.pos()) {
            error = TagWriteText::tr("The ID3 tag has an unsupported version, flags, or size.");
            return false;
        }
        tag = header + source.read(length);
        if (tag.size() != headerBytes + length)
            return false;
    }
    if (!source.seek(tag.size()) || !validMp3Header(source.read(4))) {
        error = TagWriteText::tr("The file does not begin with a supported MPEG Layer III stream.");
        return false;
    }
    QByteArray updated;
    if (!updateId3Tag(tag, edits, updated, error))
        return false;
    if (updated != tag)
        patches.append({0, tag.size(), std::move(updated)});

    auto audioEnd = source.size();
    if (audioEnd >= tag.size() + 128 && source.seek(audioEnd - 128)) {
        const auto legacy = source.read(128);
        if (legacy.startsWith("TAG")) {
            if (legacy.size() != 128)
                return false;
            audioEnd -= 128;
            auto revised = legacy;
            updateLegacy(revised, edits);
            if (revised != legacy)
                patches.append({audioEnd, 128, std::move(revised)});
        }
    }
    if (audioEnd < tag.size() + 4 || (audioEnd >= 10 && source.seek(audioEnd - 10) && source.read(3) == "3DI")) {
        error = TagWriteText::tr("An appended ID3v2 tag or invalid stream end prevents safe editing.");
        return false;
    }
    return true;
}

} // namespace somium
