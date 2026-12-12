#include "metadata/waveedits.h"

#include "metadata/id3edits.h"

#include <QCoreApplication>
#include <QDate>
#include <QFile>
#include <QRegularExpression>
#include <QSet>
#include <QTime>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <limits>

namespace somium {
namespace {

constexpr qint64 maxTagBytes = 128 * 1024;
constexpr quint32 sizeSentinel = std::numeric_limits<quint32>::max();

struct WaveField
{
    TagField field;
    const char *label;
    int offset;
    int width;
    const char *xmlName = nullptr;
};

constexpr auto fields = std::to_array<WaveField>({
    {TagField::Description, QT_TRANSLATE_NOOP("TagWrite", "BWF Description"), 0, 256},
    {TagField::Originator, QT_TRANSLATE_NOOP("TagWrite", "BWF Originator"), 256, 32},
    {TagField::OriginatorReference, QT_TRANSLATE_NOOP("TagWrite", "BWF Originator Reference"), 288, 32},
    {TagField::OriginationDate, QT_TRANSLATE_NOOP("TagWrite", "BWF Origination Date (YYYY-MM-DD)"), 320, 10},
    {TagField::OriginationTime, QT_TRANSLATE_NOOP("TagWrite", "BWF Origination Time (HH:MM:SS)"), 330, 8},
    {TagField::TimeReference, QT_TRANSLATE_NOOP("TagWrite", "BWF Time Reference (samples)"), 338, 8},
    {TagField::Umid, QT_TRANSLATE_NOOP("TagWrite", "BWF UMID (hexadecimal)"), 348, 64},
    {TagField::Project, QT_TRANSLATE_NOOP("TagWrite", "iXML Project"), 0, 0, "PROJECT"},
    {TagField::Scene, QT_TRANSLATE_NOOP("TagWrite", "iXML Scene"), 0, 0, "SCENE"},
    {TagField::Take, QT_TRANSLATE_NOOP("TagWrite", "iXML Take"), 0, 0, "TAKE"},
    {TagField::Tape, QT_TRANSLATE_NOOP("TagWrite", "iXML Tape"), 0, 0, "TAPE"},
    {TagField::Note, QT_TRANSLATE_NOOP("TagWrite", "iXML Note"), 0, 0, "NOTE"},
});

struct TagWriteText {
    Q_DECLARE_TR_FUNCTIONS(TagWrite)
};

template<typename Integer>
QByteArray littleEndian(Integer value)
{
    QByteArray bytes(sizeof(value), Qt::Uninitialized);
    qToLittleEndian(value, bytes.data());
    return bytes;
}

bool validValue(const WaveField &field, const QString &value)
{
    if (value.isEmpty())
        return true;
    if (field.xmlName) {
        static const QRegularExpression invalid(QStringLiteral("[\\x00-\\x08\\x0B\\x0C\\x0E-\\x1F\\x{FFFE}\\x{FFFF}]"));
        return value.isValidUtf16() && value.size() <= 16384 && !invalid.match(value).hasMatch();
    }
    if (field.field == TagField::Umid) {
        static const QRegularExpression hex(QStringLiteral("\\A(?:[0-9a-fA-F]{64}|[0-9a-fA-F]{128})\\z"));
        return hex.match(value).hasMatch();
    }
    if (field.field == TagField::TimeReference) {
        bool valid = false;
        value.toULongLong(&valid);
        return valid && std::all_of(value.begin(), value.end(), [](QChar character) {
            return character >= u'0' && character <= u'9';
        });
    }
    if (field.field == TagField::OriginationDate)
        return value.size() == 10 && QDate::fromString(value, Qt::ISODate).toString(Qt::ISODate) == value;
    if (field.field == TagField::OriginationTime)
        return value.size() == 8 && QTime::fromString(value, Qt::ISODate).toString(Qt::ISODate) == value;
    return value.size() <= field.width && std::all_of(value.begin(), value.end(), [](QChar character) {
        return character >= u' ' && character <= u'~';
    });
}

QByteArray updateBroadcast(QByteArray bytes, const TagEdits &edits)
{
    if (bytes.isEmpty())
        bytes = QByteArray(602, '\0');
    for (const auto &field : fields) {
        const auto value = edits.constFind(field.field);
        if (field.xmlName || value == edits.cend())
            continue;
        QByteArray encoded;
        switch (field.field) {
        case TagField::TimeReference:
            encoded = littleEndian<quint64>(value->toULongLong());
            break;
        case TagField::Umid:
            if (value->isEmpty() && qFromLittleEndian<quint16>(bytes.constData() + 346) == 0)
                continue;
            encoded = QByteArray::fromHex(value->toLatin1());
            if (!value->isEmpty() && qFromLittleEndian<quint16>(bytes.constData() + 346) == 0) {
                const auto version = littleEndian<quint16>(1);
                bytes.replace(346, version.size(), version);
            }
            break;
        default:
            encoded = value->toLatin1();
            break;
        }
        encoded = encoded.leftJustified(field.width, '\0');
        bytes.replace(field.offset, field.width, encoded);
    }
    return bytes;
}

bool updateXml(QByteArray source, const TagEdits &edits, QByteArray &output)
{
    if (source.isEmpty())
        source = QByteArrayLiteral("<?xml version=\"1.0\"?><BWFXML><IXML_VERSION>1.5</IXML_VERSION></BWFXML>");
    if (!source.startsWith("\xff\xfe") && !source.startsWith("\xfe\xff")) {
        while (source.endsWith('\0'))
            source.chop(1);
    }
    QXmlStreamReader reader(source);
    reader.setEntityExpansionLimit(256);
    QXmlStreamWriter writer(&output);
    const WaveField *editing = nullptr;
    QSet<TagField> found;
    int depth = 0;
    bool root = false;
    bool changed = false;
    QString previous;
    while (!reader.atEnd()) {
        const auto token = reader.readNext();
        if (token == QXmlStreamReader::DTD || token == QXmlStreamReader::EntityReference)
            return false;
        if (token == QXmlStreamReader::StartElement) {
            if (++depth > 32)
                return false;
            if (depth == 1) {
                root = reader.name().compare(u"BWFXML", Qt::CaseInsensitive) == 0 && reader.namespaceUri().isEmpty();
                if (!root)
                    return false;
            }
            if (editing)
                return false;
            if (depth == 2 && reader.namespaceUri().isEmpty()) {
                const auto field = std::find_if(fields.begin(), fields.end(), [&](const WaveField &item) {
                    return item.xmlName && reader.name().compare(QLatin1StringView(item.xmlName), Qt::CaseInsensitive) == 0
                        && edits.contains(item.field);
                });
                if (field != fields.end()) {
                    if (found.contains(field->field))
                        return false;
                    found.insert(field->field);
                    editing = &*field;
                    previous.clear();
                }
            }
        } else if (token == QXmlStreamReader::EndElement) {
            if (editing) {
                const auto value = edits.value(editing->field);
                changed |= value != previous;
                writer.writeCharacters(value);
                editing = nullptr;
            }
            if (depth == 1) {
                for (const auto &field : fields) {
                    const auto value = edits.value(field.field);
                    if (field.xmlName && !value.isEmpty() && !found.contains(field.field)) {
                        writer.writeTextElement(QString::fromLatin1(field.xmlName), value);
                        changed = true;
                    }
                }
            }
            --depth;
        } else if (editing && token == QXmlStreamReader::Characters) {
            previous += reader.text();
            continue;
        }
        writer.writeCurrentToken(reader);
    }
    if (reader.hasError() || writer.hasError() || !root || output.size() > maxTagBytes)
        return false;
    if (!changed)
        output.clear();
    return true;
}

QByteArray chunkBytes(QByteArrayView id, QByteArray data)
{
    const auto header = id.toByteArray() + littleEndian<quint32>(data.size());
    if (data.size() & 1)
        data.append('\0');
    return header + data;
}

struct Chunk
{
    qint64 offset = 0;
    QByteArray bytes;
    QByteArray id;
};

bool readWaveChunks(QFile &source, bool editBwf, bool editXml, bool editId3, bool &extended,
                    Chunk &broadcast, Chunk &xml, Chunk &id3, qint64 &insertOffset)
{
    const auto end = source.size();
    const auto header = source.read(12);
    if (header.size() != 12 || QByteArrayView(header).last(4) != "WAVE")
        return false;
    const auto magic = QByteArrayView(header).first(4);
    extended = magic == "RF64" || magic == "BW64";
    const auto outerSize = qFromLittleEndian<quint32>(header.constData() + 4);
    if (extended ? outerSize != sizeSentinel : magic != "RIFF" || outerSize != quint64(end - 8))
        return false;

    quint64 dataLength = 0;
    QMap<QByteArray, QList<quint64>> extendedLengths;
    if (extended) {
        const auto chunk = source.read(8);
        if (chunk.size() != 8 || !chunk.startsWith("ds64"))
            return false;
        const auto length = qFromLittleEndian<quint32>(chunk.constData() + 4);
        if (length < 28 || length > maxTagBytes || length > end - 20)
            return false;
        const auto sizes = source.read(length);
        if (sizes.size() != length || qFromLittleEndian<quint64>(sizes.constData()) != quint64(end - 8))
            return false;
        dataLength = qFromLittleEndian<quint64>(sizes.constData() + 8);
        const auto count = qFromLittleEndian<quint32>(sizes.constData() + 24);
        if (count > (length - 28) / 12 || !source.seek(20 + length + (length & 1)))
            return false;
        for (quint32 index = 0; index < count; ++index) {
            const auto *row = sizes.constData() + 28 + index * 12;
            extendedLengths[QByteArray(row, 4)].append(qFromLittleEndian<quint64>(row + 4));
        }
    }

    bool format = false;
    bool audio = false;
    quint16 blockAlign = 0;
    bool pcm = false;
    int chunkCount = 0;
    while (source.pos() < end && ++chunkCount <= 10000) {
        const auto offset = source.pos();
        const auto chunk = source.read(8);
        if (chunk.size() != 8)
            return false;
        const auto id = chunk.first(4);
        quint64 length = qFromLittleEndian<quint32>(chunk.constData() + 4);
        if (extended && length == sizeSentinel) {
            if (id == "data" && !audio) {
                length = dataLength;
            } else {
                auto sizes = extendedLengths.find(id);
                if (sizes == extendedLengths.end())
                    return false;
                length = sizes->takeFirst();
                if (sizes->isEmpty())
                    extendedLengths.erase(sizes);
            }
        }
        if (length > quint64(end - source.pos()) || (length & 1) > quint64(end - source.pos()) - length)
            return false;
        const auto next = source.pos() + qint64(length) + qint64(length & 1);
        if (id == "fmt ") {
            if (format || length < 16)
                return false;
            const auto properties = source.read(16);
            if (properties.size() != 16 || qFromLittleEndian<quint16>(properties.constData() + 2) == 0
                || qFromLittleEndian<quint32>(properties.constData() + 4) == 0)
                return false;
            const auto codec = qFromLittleEndian<quint16>(properties.constData());
            blockAlign = qFromLittleEndian<quint16>(properties.constData() + 12);
            if (!blockAlign)
                return false;
            pcm = codec == 1 || codec == 3 || codec == 0xfffe;
            format = true;
        } else if (id == "data") {
            if (audio || !format || (pcm && length % blockAlign != 0))
                return false;
            audio = true;
            insertOffset = offset;
        } else if ((editBwf && id == "bext") || (editXml && id == "iXML")
                   || (editId3 && (id == "id3 " || id == "ID3 "))) {
            const bool id3Chunk = id == "id3 " || id == "ID3 ";
            auto &target = id3Chunk ? id3 : id == "bext" ? broadcast : xml;
            const auto limit = id3Chunk ? 16 * 1024 * 1024 + 10 : maxTagBytes;
            if (target.offset || length > quint64(limit) || (id == "bext" ? length < 602 : length == 0)
                || (extended && qFromLittleEndian<quint32>(chunk.constData() + 4) == sizeSentinel))
                return false;
            target = {offset, source.read(static_cast<qint64>(length)), id};
            if (quint64(target.bytes.size()) != length)
                return false;
        }
        if (!source.seek(next))
            return false;
    }
    return source.pos() == end && format && audio && extendedLengths.isEmpty();
}

} // namespace

QList<TagFieldInfo> waveTagFields()
{
    QList<TagFieldInfo> result;
    for (const auto &field : fields)
        result.append({field.field, TagWriteText::tr(field.label)});
    result.append(id3TagFields());
    return result;
}

QString validateWaveTagEdits(const TagEdits &edits)
{
    TagEdits id3;
    for (auto edit = edits.begin(); edit != edits.end(); ++edit) {
        if (isId3Field(edit.key())) {
            id3.insert(edit.key(), edit.value());
            continue;
        }
        const auto field = std::find_if(fields.begin(), fields.end(), [&](const WaveField &item) {
            return item.field == edit.key();
        });
        if (field == fields.end())
            return TagWriteText::tr("Unknown metadata field.");
        if (!validValue(*field, edit.value())) {
            if (field->xmlName || field->field == TagField::TimeReference || field->field == TagField::Umid
                || field->field == TagField::OriginationDate || field->field == TagField::OriginationTime)
                return TagWriteText::tr("Invalid value for %1.").arg(TagWriteText::tr(field->label));
            return TagWriteText::tr("Use up to %1 printable ASCII characters for %2.")
                .arg(field->width)
                .arg(TagWriteText::tr(field->label));
        }
    }
    return validateId3TagEdits(id3);
}

bool planWaveEdits(QFile &source, const TagEdits &edits, QList<TagPatch> &patches, QString &error)
{
    bool editBwf = false;
    bool editXml = false;
    bool addBwf = false;
    TagEdits id3Edits;
    for (auto edit = edits.cbegin(); edit != edits.cend(); ++edit) {
        if (isId3Field(edit.key()))
            id3Edits.insert(edit.key(), edit.value());
    }
    for (const auto &field : fields) {
        if (const auto value = edits.constFind(field.field); value != edits.cend()) {
            editXml |= field.xmlName != nullptr;
            editBwf |= field.xmlName == nullptr;
            addBwf |= field.xmlName == nullptr && !value->isEmpty()
                && (field.field != TagField::TimeReference || value->toULongLong() != 0);
        }
    }
    bool extended = false;
    Chunk broadcast;
    Chunk xml;
    Chunk id3;
    qint64 insertOffset = 0;
    if (!source.seek(0) || !readWaveChunks(source, editBwf, editXml, !id3Edits.isEmpty(), extended,
                                          broadcast, xml, id3, insertOffset)) {
        error = TagWriteText::tr("The WAVE container is unsupported or has an invalid or ambiguous chunk layout.");
        return false;
    }
    QByteArray insert;
    const auto addPatch = [&](const Chunk &old, QByteArrayView id, const QByteArray &data) {
        auto bytes = chunkBytes(id, data);
        if (old.offset)
            patches.append({old.offset, 8 + old.bytes.size() + (old.bytes.size() & 1), std::move(bytes)});
        else
            insert += bytes;
    };
    if (editBwf && (broadcast.offset || addBwf)) {
        const auto updated = updateBroadcast(broadcast.bytes, edits);
        if (updated != broadcast.bytes)
            addPatch(broadcast, "bext", updated);
    }
    if (editXml) {
        QByteArray updated;
        if (!updateXml(xml.bytes, edits, updated)) {
            error = TagWriteText::tr("The iXML chunk is invalid, too large, or contains ambiguous fields.");
            return false;
        }
        if (!updated.isEmpty())
            addPatch(xml, "iXML", updated);
    }
    if (!id3Edits.isEmpty()) {
        QByteArray updated;
        if (!updateId3Tag(id3.bytes, id3Edits, updated, error))
            return false;
        if (updated != id3.bytes)
            addPatch(id3, id3.offset ? QByteArrayView(id3.id) : QByteArrayView("id3 "), updated);
    }
    if (!insert.isEmpty())
        patches.append({insertOffset, 0, std::move(insert)});
    qint64 delta = 0;
    for (const auto &patch : patches)
        delta += patch.bytes.size() - patch.length;
    if (delta != 0) {
        const qint64 size = source.size() - 8 + delta;
        if (!extended && size >= sizeSentinel) {
            error = TagWriteText::tr("This edit would exceed the RIFF size limit.");
            return false;
        }
        patches.append(extended ? TagPatch{20, 8, littleEndian<quint64>(size)}
                                : TagPatch{4, 4, littleEndian<quint32>(size)});
    }
    std::sort(patches.begin(), patches.end(), [](const TagPatch &left, const TagPatch &right) {
        return left.offset < right.offset;
    });
    return true;
}

bool verifyWaveTags(QFile &source, QString &error)
{
    bool extended = false;
    Chunk broadcast;
    Chunk xml;
    Chunk id3;
    qint64 insertion = 0;
    if (!source.seek(0) || !readWaveChunks(source, true, true, true, extended, broadcast, xml, id3, insertion)) {
        error = TagWriteText::tr("The WAVE container or an embedded chunk is malformed or unsupported.");
        return false;
    }
    if (!broadcast.bytes.isEmpty()) {
        if (qFromLittleEndian<quint16>(broadcast.bytes.constData() + 346) > 2) {
            error = TagWriteText::tr("The BWF version is unsupported.");
            return false;
        }
        for (const auto &field : fields) {
            if (field.xmlName || field.field == TagField::Umid || field.field == TagField::TimeReference)
                continue;
            auto bytes = QByteArrayView(broadcast.bytes).sliced(field.offset, field.width);
            const auto end = bytes.indexOf('\0');
            if (end >= 0) {
                const auto tail = bytes.sliced(end);
                if (!std::all_of(tail.begin(), tail.end(), [](char byte) { return byte == '\0'; })) {
                    error = TagWriteText::tr("Unexpected bytes after %1.").arg(TagWriteText::tr(field.label));
                    return false;
                }
                bytes = bytes.first(end);
            }
            if (!validValue(field, QString::fromLatin1(bytes))) {
                error = TagWriteText::tr("Invalid embedded value for %1.").arg(TagWriteText::tr(field.label));
                return false;
            }
        }
    }
    QByteArray discard;
    if (!xml.bytes.isEmpty() && !updateXml(xml.bytes, {}, discard)) {
        error = TagWriteText::tr("The iXML chunk is malformed or unsupported.");
        return false;
    }
    return id3.bytes.isEmpty() || updateId3Tag(id3.bytes, {}, discard, error);
}

} // namespace somium
