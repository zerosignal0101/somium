#include "metadata/oggedits.h"

#include "metadata/flacedits.h"

#include <QCoreApplication>
#include <QFile>
#include <QtEndian>

#include <array>
#include <numeric>

namespace somium {
namespace {

constexpr int headerBytes = 27;
constexpr qsizetype maxHeaderBytes = 16 * 1024 * 1024;

constexpr auto crcTable = [] {
    std::array<quint32, 256> table{};
    for (quint32 index = 0; index < table.size(); ++index) {
        auto value = index << 24;
        for (int bit = 0; bit < 8; ++bit)
            value = (value << 1) ^ ((value & 0x80000000u) ? 0x04c11db7u : 0u);
        table[index] = value;
    }
    return table;
}();

quint32 crc(QByteArrayView bytes)
{
    quint32 value = 0;
    for (const auto byte : bytes)
        value = (value << 8) ^ crcTable[(value >> 24) ^ quint8(byte)];
    return value;
}

struct HeaderPages
{
    QByteArray comment;
    QByteArray setup;
    qint64 offset = 0;
    qint64 end = 0;
    quint32 serial = 0;
    int pageCount = 0;
    bool opus = false;
};

bool readPage(QFile &source, QByteArray &page, QByteArrayView &segments, QByteArrayView &payload)
{
    page = source.read(headerBytes);
    if (page.size() != headerBytes || !page.startsWith("OggS") || page.at(4) != '\0')
        return false;
    const auto count = quint8(page.at(26));
    if (count == 0)
        return false;
    const auto lengths = source.read(count);
    if (lengths.size() != count)
        return false;
    const auto length = std::accumulate(lengths.cbegin(), lengths.cend(), 0, [](int total, char item) {
        return total + quint8(item);
    });
    const auto data = source.read(length);
    if (data.size() != length)
        return false;
    const auto checksum = qFromLittleEndian<quint32>(page.constData() + 22);
    page.replace(22, 4, QByteArray(4, '\0'));
    page += lengths;
    page += data;
    if (crc(page) != checksum)
        return false;
    segments = QByteArrayView(page).sliced(headerBytes, count);
    payload = QByteArrayView(page).sliced(headerBytes + count);
    return true;
}

bool readHeaders(QFile &source, HeaderPages &headers)
{
    if (!source.seek(0))
        return false;
    QByteArray page;
    QByteArrayView segments, payload;
    if (!readPage(source, page, segments, payload) || page.at(5) != 2
        || qFromLittleEndian<quint32>(page.constData() + 18) != 0
        || qFromLittleEndian<quint64>(page.constData() + 6) != 0 || segments.size() != 1)
        return false;
    headers.opus = payload.startsWith("OpusHead") && payload.size() >= 19;
    if (!headers.opus && !(payload.size() == 30 && payload.startsWith("\x01vorbis")))
        return false;
    if (quint8(segments[0]) == 255)
        return false;
    headers.serial = qFromLittleEndian<quint32>(page.constData() + 14);
    headers.offset = source.pos();
    QByteArray *packet = &headers.comment;
    bool continued = false;
    while (packet && source.pos() - headers.offset < maxHeaderBytes) {
        if (!readPage(source, page, segments, payload) || page.at(5) != (continued ? 1 : 0)
            || qFromLittleEndian<quint32>(page.constData() + 14) != headers.serial
            || qFromLittleEndian<quint32>(page.constData() + 18) != quint32(++headers.pageCount))
            return false;
        for (const auto segment : segments) {
            if (!packet)
                return false;
            const auto length = quint8(segment);
            packet->append(payload.data(), length);
            payload = payload.sliced(length);
            continued = length == 255;
            if (!continued)
                packet = !headers.opus && packet == &headers.comment ? &headers.setup : nullptr;
        }
    }
    headers.end = source.pos();
    if (packet || headers.end - headers.offset > maxHeaderBytes
        || (!headers.opus && !headers.setup.startsWith("\x05vorbis")))
        return false;
    if (!readPage(source, page, segments, payload) || (page.at(5) & ~4) != 0
        || qFromLittleEndian<quint32>(page.constData() + 14) != headers.serial
        || qFromLittleEndian<quint32>(page.constData() + 18) != quint32(headers.pageCount + 1))
        return false;
    return true;
}

QByteArray lacing(qsizetype packetSize)
{
    return QByteArray(packetSize / 255, char(255)) + char(packetSize % 255);
}

QByteArray repaginate(const HeaderPages &headers, const QByteArray &comment)
{
    auto lengths = lacing(comment.size());
    QByteArray packets = comment;
    if (!headers.opus) {
        lengths += lacing(headers.setup.size());
        packets += headers.setup;
    }
    if (lengths.size() > headers.pageCount * 255 || lengths.size() < headers.pageCount)
        return {};
    QByteArray result;
    qsizetype offset = 0;
    qsizetype segment = 0;
    for (int sequence = 1; sequence <= headers.pageCount; ++sequence) {
        const auto count = qMin<qsizetype>(255, lengths.size() - segment - (headers.pageCount - sequence));
        const auto sizes = QByteArrayView(lengths).sliced(segment, count);
        QByteArray page(headerBytes, '\0');
        page.replace(0, 4, "OggS");
        if (segment && quint8(lengths.at(segment - 1)) == 255)
            page[5] = 1;
        if (headers.opus && quint8(sizes.back()) == 255)
            page.replace(6, 8, QByteArray(8, char(0xff)));
        qToLittleEndian(headers.serial, page.data() + 14);
        qToLittleEndian<quint32>(sequence, page.data() + 18);
        page[26] = char(count);
        const auto size = std::accumulate(sizes.begin(), sizes.end(), 0, [](int total, char item) {
            return total + quint8(item);
        });
        page.append(sizes.data(), sizes.size());
        page.append(packets.constData() + offset, size);
        qToLittleEndian(crc(page), page.data() + 22);
        result += page;
        segment += count;
        offset += size;
    }
    return result;
}

struct TagWriteText {
    Q_DECLARE_TR_FUNCTIONS(TagWrite)
};

} // namespace

bool planOggEdits(QFile &source, const TagEdits &edits, QList<TagPatch> &patches, QString &error)
{
    HeaderPages headers;
    if (!readHeaders(source, headers)) {
        error = TagWriteText::tr("The Ogg file does not have supported Vorbis or Opus headers.");
        return false;
    }
    const QByteArrayView signature = headers.opus ? "OpusTags" : "\x03vorbis";
    if (!headers.comment.startsWith(signature) || headers.comment.size() < signature.size() + 8
        || (!headers.opus && headers.comment.back() != '\x01')) {
        error = TagWriteText::tr("The Ogg comment header is malformed.");
        return false;
    }
    const auto body = QByteArrayView(headers.comment).sliced(signature.size(), headers.comment.size()
        - signature.size() - (headers.opus ? 0 : 1));
    QByteArray updated;
    if (body.isEmpty() || !updateVorbisComments(body, edits, updated, headers.opus)) {
        error = TagWriteText::tr("The Vorbis comment block is malformed or too large.");
        return false;
    }
    if (updated == body)
        return true;
    updated.prepend(signature.data(), signature.size());
    if (!headers.opus)
        updated.append('\x01');
    auto pages = repaginate(headers, updated);
    if (pages.isEmpty()) {
        error = TagWriteText::tr("This edit does not fit in the existing Ogg header pages.");
        return false;
    }
    patches.append({headers.offset, headers.end - headers.offset, std::move(pages)});
    return true;
}

} // namespace somium
