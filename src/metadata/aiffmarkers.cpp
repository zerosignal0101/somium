#include "metadata/aiffmarkers.h"

#include "metadata/tagencoding.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QtEndian>

#include <algorithm>
#include <cmath>

namespace somium {
namespace {

constexpr qsizetype maxMarkers = 4096;

LoopMetadata readBasicLoop(QFile &file)
{
    const auto head = file.read(18);
    if (head.size() != 18)
        return {};
    const auto *data = head.constData();
    LoopMetadata loop;
    loop.available = true;
    loop.beats = qFromBigEndian<quint32>(data + 4);
    const auto root = qFromBigEndian<quint16>(data + 8);
    if (root > 0 && root <= 127)
        loop.rootNote = root;
    switch (qFromBigEndian<quint16>(data + 10)) {
    case 1: loop.scale = LoopScale::Minor; break;
    case 2: loop.scale = LoopScale::Major; break;
    case 4: loop.scale = LoopScale::Both; break;
    default: break;
    }
    loop.numerator = qFromBigEndian<quint16>(data + 12);
    loop.denominator = qFromBigEndian<quint16>(data + 14);
    loop.oneShot = qFromBigEndian<quint16>(data + 16) == 2;
    return loop;
}

QList<quint32> readTransients(QFile &file, qint64 size)
{
    constexpr qint64 headerSize = 76;
    constexpr qint64 entrySize = 24;
    if (size < headerSize)
        return {};
    const auto header = file.read(headerSize);
    if (header.size() != headerSize)
        return {};
    const auto count = qFromBigEndian<quint32>(header.constData() + headerSize - 4);
    if (size != headerSize + entrySize * count)
        return {};
    const auto records = file.read(entrySize * qMin<qint64>(count, maxMarkers));
    QList<quint32> frames;
    for (qsizetype offset = 0; offset + entrySize <= records.size(); offset += entrySize)
        frames.append(qFromBigEndian<quint32>(records.constData() + offset + 4));
    return frames;
}

} // namespace

bool isAiffPath(const QString &path)
{
    const auto suffix = QFileInfo(path).suffix().toCaseFolded();
    return suffix == u"aif" || suffix == u"aiff" || suffix == u"aifc";
}

AiffMetadata readAiffMetadata(const QString &path, TagEncoding encoding, QStringView language)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const auto header = file.read(12);
    if (header.size() != 12 || !header.startsWith("FORM")
        || (QByteArrayView(header).last(4) != "AIFF" && QByteArrayView(header).last(4) != "AIFC"))
        return {};
    const auto limit = qMin(file.size(), qint64(qFromBigEndian<quint32>(header.constData() + 4)) + 8);
    double rate = 0;
    quint32 totalFrames = 0;
    AiffMetadata result;
    QList<std::pair<quint32, QString>> entries;
    QList<quint32> transients;
    for (int chunkIndex = 0; limit - file.pos() >= 8 && chunkIndex < 10000; ++chunkIndex) {
        const auto chunk = file.read(8);
        if (chunk.size() != 8)
            break;
        const auto size = qint64(qFromBigEndian<quint32>(chunk.constData() + 4));
        const auto offset = file.pos();
        if (size > limit - offset)
            break;
        if (chunk.startsWith("COMM") && size >= 18) {
            const auto common = file.read(18);
            if (common.size() != 18)
                break;
            totalFrames = qFromBigEndian<quint32>(common.constData() + 2);
            const int exponent = qFromBigEndian<quint16>(common.constData() + 8);
            if (exponent > 0 && exponent < 0x7fff) {
                const auto significand = qFromBigEndian<quint64>(common.constData() + 10);
                rate = std::ldexp(static_cast<double>(significand), exponent - 16383 - 63);
            }
        } else if (chunk.startsWith("basc") && size >= 18 && !result.loop.available) {
            result.loop = readBasicLoop(file);
        } else if (chunk.startsWith("trns") && transients.isEmpty()) {
            transients = readTransients(file, size);
        } else if (chunk.startsWith("MARK") && size >= 2 && size <= 1024 * 1024) {
            const auto markers = file.read(size);
            if (markers.size() != size)
                break;
            const auto count = qFromBigEndian<quint16>(markers.constData());
            for (int index = 0, position = 2; index < count && markers.size() - position >= 8
                && entries.size() < maxMarkers; ++index) {
                const auto length = static_cast<unsigned char>(markers.at(position + 6));
                const auto entrySize = 7 + length + ((1 + length) & 1);
                if (entrySize > markers.size() - position)
                    break;
                const auto sample = qFromBigEndian<quint32>(markers.constData() + position + 2);
                const auto label = decodeTag(QByteArrayView(markers).sliced(position + 7, length), encoding, language);
                entries.append({sample, label.text});
                position += entrySize;
            }
        }
        const auto next = offset + size;
        if (!file.seek(next + ((next < limit) && (size & 1))))
            break;
    }
    if (rate >= 1000 && rate <= 768000) {
        if (result.loop.available && !result.loop.oneShot && totalFrames > 0)
            result.loop.bpm = result.loop.beats * 60.0 * rate / totalFrames;
        QSet<quint32> marked;
        for (auto &[sample, label] : entries) {
            result.markers.append({static_cast<qint64>(sample * 1000.0 / rate), std::move(label), sample});
            if (!transients.isEmpty())
                marked.insert(sample);
        }
        const auto transientLabel = QCoreApplication::translate("FileMetadata", "Transient");
        for (const auto sample : transients) {
            if (result.markers.size() >= maxMarkers)
                break;
            if (sample >= totalFrames || marked.contains(sample))
                continue;
            result.markers.append({static_cast<qint64>(sample * 1000.0 / rate), transientLabel, sample});
            marked.insert(sample);
        }
    }
    std::stable_sort(result.markers.begin(), result.markers.end(),
        [](const AudioMarker &first, const AudioMarker &second) { return first.positionMs < second.positionMs; });
    return result;
}

} // namespace somium
