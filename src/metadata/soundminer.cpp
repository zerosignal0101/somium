#include "metadata/soundminer.h"

#include "audio/decoder.h"
#include "metadata/tagencoding.h"

#include <QFile>
#include <QtEndian>

#include <algorithm>
#include <array>

namespace somium {
namespace {

QList<WaveTag> readSndm(QByteArrayView bytes, TagEncoding encoding, QStringView language)
{
    constexpr std::array fields{
        std::pair{"bex", "Broadcast Description"}, std::pair{"des", "Description"}, std::pair{"trt", "Title"},
        std::pair{"gen", "Category"}, std::pair{"alb", "Library"}, std::pair{"cdt", "Album"},
        std::pair{"fin", "Featured Instrument"}, std::pair{"com", "Composer"}, std::pair{"pub", "Publisher"},
        std::pair{"kwd", "Keywords"}, std::pair{"BPM", "BPM"}, std::pair{"LID", "Long ID"}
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
