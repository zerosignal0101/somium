#include "metadata/soundminer.h"

#include "audio/decoder.h"
#include "metadata/tagencoding.h"

#include <QCoreApplication>
#include <QFile>
#include <QtEndian>

#include <algorithm>
#include <array>

namespace somium {
namespace {

QList<WaveTag> readSndm(QByteArrayView bytes, TagEncoding encoding, QStringView language)
{
    constexpr std::array fields{
        std::pair{"bex", QT_TRANSLATE_NOOP("WaveMetadata", "Broadcast Description")},
        std::pair{"des", QT_TRANSLATE_NOOP("WaveMetadata", "Description")},
        std::pair{"trt", QT_TRANSLATE_NOOP("WaveMetadata", "Title")},
        std::pair{"gen", QT_TRANSLATE_NOOP("WaveMetadata", "Category")},
        std::pair{"alb", QT_TRANSLATE_NOOP("WaveMetadata", "Library")},
        std::pair{"cdt", QT_TRANSLATE_NOOP("WaveMetadata", "Album")},
        std::pair{"fin", QT_TRANSLATE_NOOP("WaveMetadata", "Featured Instrument")},
        std::pair{"com", QT_TRANSLATE_NOOP("WaveMetadata", "Composer")},
        std::pair{"pub", QT_TRANSLATE_NOOP("WaveMetadata", "Publisher")},
        std::pair{"kwd", QT_TRANSLATE_NOOP("WaveMetadata", "Keywords")},
        std::pair{"BPM", QT_TRANSLATE_NOOP("WaveMetadata", "BPM")},
        std::pair{"LID", QT_TRANSLATE_NOOP("WaveMetadata", "Long ID")}
    };
    constexpr qsizetype headerSize = 12;
    QList<WaveTag> tags;
    while (!bytes.isEmpty()) {
        if (bytes.size() < headerSize)
            return {};
        const auto recordSize = qFromBigEndian<quint32>(bytes.data());
        const auto valueSize = qFromBigEndian<quint16>(bytes.data() + 8);
        if (recordSize != headerSize + valueSize || recordSize > bytes.size())
            return {};
        if (quint8(bytes[4]) == 0xa9 && tags.size() < 32) {
            const auto code = bytes.sliced(5, 3);
            const auto field = std::find_if(fields.cbegin(), fields.cend(), [&](const auto &entry) {
                return code == QByteArrayView(entry.first);
            });
            if (field != fields.cend()) {
                auto text = decodeTag(bytes.sliced(headerSize, valueSize), encoding, language);
                if (!text.text.trimmed().isEmpty())
                    tags.append({field->second, std::move(text.text), text.replaced});
            }
        }
        bytes = bytes.sliced(recordSize);
    }
    return tags;
}

} // namespace

void readSoundminerTags(QList<WaveTag> &tags, QFile &file, QByteArrayView id, qint64 size,
                        TagEncoding encoding, QStringView language)
{
    if (tags.size() >= 32 || size <= 0 || size > (id == "SNDM" ? 128 * 1024 : 16 * 1024 * 1024))
        return;
    auto bytes = file.read(size);
    if (bytes.size() != size)
        return;
    QList<WaveTag> parsed;
    if (id == "SNDM") {
        parsed = readSndm(bytes, encoding, language);
    } else {
        using ReadSmed = void (*)(QByteArray, QList<WaveTag> &);
        static const auto read = reinterpret_cast<ReadSmed>(resolveMediaSymbol("somium_read_smed"));
        if (read)
            read(std::move(bytes), parsed);
    }
    for (auto &tag : parsed) {
        if (tags.size() >= 32)
            break;
        const auto duplicate = std::any_of(tags.cbegin(), tags.cend(), [&tag](const WaveTag &existing) {
            return QByteArrayView(existing.label) == tag.label && existing.text == tag.text;
        });
        if (!duplicate)
            tags.append(std::move(tag));
    }
}

} // namespace somium
