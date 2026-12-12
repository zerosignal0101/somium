#include "metadata/flacedits.h"

#include <QCoreApplication>
#include <QFile>
#include <QSet>
#include <QStringConverter>
#include <QtEndian>

#include <algorithm>
#include <array>

namespace somium {
namespace {

constexpr auto fields = std::to_array<std::pair<TagField, const char *>>({
    {TagField::Title, "TITLE"}, {TagField::Artist, "ARTIST"}, {TagField::Album, "ALBUM"},
    {TagField::AlbumArtist, "ALBUMARTIST"}, {TagField::Genre, "GENRE"}, {TagField::Date, "DATE"},
    {TagField::TrackNumber, "TRACKNUMBER"}, {TagField::Description, "DESCRIPTION"},
    {TagField::Comment, "COMMENT"}, {TagField::Copyright, "COPYRIGHT"},
});

constexpr qsizetype maxCommentBytes = 0xffffff;
constexpr qsizetype maxComments = 65536;

struct TagWriteText {
    Q_DECLARE_TR_FUNCTIONS(TagWrite)
};

bool validUtf8(QByteArrayView value)
{
    QStringDecoder decode(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    const QString text = decode(value);
    return !decode.hasError();
}

bool takeCount(QByteArrayView &remaining, quint32 &count)
{
    if (remaining.size() < 4)
        return false;
    count = qFromLittleEndian<quint32>(remaining.data());
    remaining = remaining.sliced(4);
    return true;
}

bool takeText(QByteArrayView &remaining, QByteArrayView &text)
{
    quint32 size = 0;
    if (!takeCount(remaining, size) || size > remaining.size())
        return false;
    text = remaining.first(size);
    remaining = remaining.sliced(size);
    return validUtf8(text);
}

void appendCount(QByteArray &bytes, quint32 value)
{
    const auto offset = bytes.size();
    bytes.resize(offset + 4);
    qToLittleEndian(value, bytes.data() + offset);
}

void appendText(QByteArray &bytes, QByteArrayView text)
{
    appendCount(bytes, text.size());
    bytes.append(text.data(), text.size());
}

struct CommentBlock
{
    qint64 offset = 0;
    bool last = false;
    QByteArray data;
};

bool readMetadata(QFile &source, CommentBlock &comments, qint64 &lastBlock)
{
    if (!source.seek(0) || source.read(4) != "fLaC")
        return false;
    const auto end = source.size();
    for (int block = 0; block < 4096; ++block) {
        const auto offset = source.pos();
        const auto header = source.read(4);
        if (header.size() != 4)
            return false;
        const auto raw = qFromBigEndian<quint32>(header.constData());
        const int type = (raw >> 24) & 0x7f;
        const auto length = raw & 0xffffff;
        const bool last = (raw >> 31) != 0;
        if (length > end - source.pos() || type == 127
            || (block == 0 ? type != 0 || length != 34 : type == 0))
            return false;
        if (type == 4) {
            if (comments.offset)
                return false;
            comments = {offset, last, source.read(length)};
            if (comments.data.size() != length)
                return false;
        } else if (!source.seek(offset + 4 + length)) {
            return false;
        }
        if (last) {
            lastBlock = offset;
            const auto firstFrame = source.read(2);
            return firstFrame.size() == 2 && quint8(firstFrame.at(0)) == 0xff
                && (quint8(firstFrame.at(1)) & 0xfe) == 0xf8;
        }
    }
    return false;
}

} // namespace

bool updateVorbisComments(QByteArrayView original, const TagEdits &edits, QByteArray &output, bool allowSuffix)
{
    QMap<QByteArray, QByteArray> updates;
    for (const auto &[field, name] : fields) {
        if (const auto value = edits.constFind(field); value != edits.cend())
            updates.insert(name, value->toUtf8());
    }
    auto remaining = original;
    QByteArrayView vendor("Somium");
    quint32 count = 0;
    if (!original.isEmpty() && (!takeText(remaining, vendor) || !takeCount(remaining, count) || count > maxComments))
        return false;
    appendText(output, vendor);
    const auto counter = output.size();
    appendCount(output, 0);
    quint32 updatedCount = 0;
    QSet<QByteArray> seen;
    for (quint32 index = 0; index < count; ++index) {
        QByteArrayView entry;
        if (!takeText(remaining, entry))
            return false;
        const auto separator = entry.indexOf('=');
        if (separator < 1)
            return false;
        const auto name = entry.first(separator);
        if (!std::all_of(name.begin(), name.end(), [](char byte) { return byte >= 0x20 && byte <= 0x7e; }))
            return false;
        const auto key = name.toByteArray().toUpper();
        const auto value = updates.constFind(key);
        if (value != updates.cend()) {
            if (seen.contains(key))
                continue;
            seen.insert(key);
            if (value->isEmpty())
                continue;
            appendText(output, name.toByteArray() + '=' + *value);
        } else {
            appendText(output, entry);
        }
        ++updatedCount;
    }
    if (!allowSuffix && !remaining.isEmpty())
        return false;
    for (auto edit = updates.cbegin(); edit != updates.cend(); ++edit) {
        if (!edit->isEmpty() && !seen.contains(edit.key())) {
            appendText(output, edit.key() + '=' + edit.value());
            ++updatedCount;
        }
    }
    if (!remaining.isEmpty())
        output.append(remaining.data(), remaining.size());
    if (output.size() > maxCommentBytes || updatedCount > maxComments)
        return false;
    if (original.isEmpty() && updatedCount == 0) {
        output.clear();
        return true;
    }
    qToLittleEndian(updatedCount, output.data() + counter);
    return true;
}

QList<TagFieldInfo> vorbisTagFields()
{
    QList<TagFieldInfo> result;
    for (const auto &[field, name] : fields)
        result.append({field, TagWriteText::tr("Vorbis %1").arg(QString::fromLatin1(name))});
    return result;
}

QString validateVorbisTagEdits(const TagEdits &edits)
{
    for (auto edit = edits.cbegin(); edit != edits.cend(); ++edit) {
        const auto field = std::find_if(fields.begin(), fields.end(), [&](const auto &item) {
            return item.first == edit.key();
        });
        if (field == fields.end())
            return TagWriteText::tr("Unknown Vorbis comment field.");
        if (!edit.value().isValidUtf16() || edit.value().contains(QChar::Null) || edit.value().size() > 16384)
            return TagWriteText::tr("Invalid or oversized value for %1.").arg(QString::fromLatin1(field->second));
    }
    return {};
}

bool planFlacEdits(QFile &source, const TagEdits &edits, QList<TagPatch> &patches, QString &error)
{
    CommentBlock comments;
    qint64 lastBlock = 0;
    if (!readMetadata(source, comments, lastBlock)) {
        error = TagWriteText::tr("The native FLAC stream has an invalid or unsupported metadata layout.");
        return false;
    }
    const auto audioOffset = source.pos() - 2;
    QByteArray output;
    if ((comments.offset && comments.data.isEmpty()) || !updateVorbisComments(comments.data, edits, output)) {
        error = TagWriteText::tr("The Vorbis comment block is malformed or too large.");
        return false;
    }
    if (output == comments.data)
        return true;
    const bool last = comments.last || !comments.offset;
    QByteArray header(4, Qt::Uninitialized);
    qToBigEndian<quint32>((last ? 0x84000000u : 0x04000000u) | quint32(output.size()), header.data());
    if (comments.offset) {
        patches.append({comments.offset, 4 + comments.data.size(), header + output});
    } else {
        if (!source.seek(lastBlock))
            return false;
        auto lastHeader = source.read(1);
        if (lastHeader.size() != 1)
            return false;
        lastHeader[0] = char(quint8(lastHeader.at(0)) & 0x7f);
        patches.append({lastBlock, 1, std::move(lastHeader)});
        patches.append({audioOffset, 0, header + output});
    }
    return true;
}

} // namespace somium
