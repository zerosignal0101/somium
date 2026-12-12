#include "metadata/wavemetadata.h"

#include <QCoreApplication>
#include <QXmlStreamReader>
#include <QtEndian>

extern "C" {
#include <libavutil/blowfish.h>
}

#include <algorithm>
#include <array>

namespace somium {
namespace {

const char *smedLabel(QStringView name)
{
    constexpr std::array fields{
        std::pair{u"Description", QT_TRANSLATE_NOOP("WaveMetadata", "Description")},
        std::pair{u"BWDescription", QT_TRANSLATE_NOOP("WaveMetadata", "Broadcast Description")},
        std::pair{u"TrackTitle", QT_TRANSLATE_NOOP("WaveMetadata", "Title")},
        std::pair{u"FXName", QT_TRANSLATE_NOOP("WaveMetadata", "Effect Name")},
        std::pair{u"Category", QT_TRANSLATE_NOOP("WaveMetadata", "Category")},
        std::pair{u"SubCategory", QT_TRANSLATE_NOOP("WaveMetadata", "Subcategory")},
        std::pair{u"CatID", QT_TRANSLATE_NOOP("WaveMetadata", "Category ID")},
        std::pair{u"Library", QT_TRANSLATE_NOOP("WaveMetadata", "Library")},
        std::pair{u"Manufacturer", QT_TRANSLATE_NOOP("WaveMetadata", "Manufacturer")},
        std::pair{u"Microphone", QT_TRANSLATE_NOOP("WaveMetadata", "Microphone")},
        std::pair{u"Designer", QT_TRANSLATE_NOOP("WaveMetadata", "Designer")},
        std::pair{u"Keywords", QT_TRANSLATE_NOOP("WaveMetadata", "Keywords")},
        std::pair{u"Composer", QT_TRANSLATE_NOOP("WaveMetadata", "Composer")},
        std::pair{u"Publisher", QT_TRANSLATE_NOOP("WaveMetadata", "Publisher")},
        std::pair{u"Artist", QT_TRANSLATE_NOOP("WaveMetadata", "Artist")},
        std::pair{u"CDTitle", QT_TRANSLATE_NOOP("WaveMetadata", "Album")},
        std::pair{u"Source", QT_TRANSLATE_NOOP("WaveMetadata", "Source")},
        std::pair{u"Key", QT_TRANSLATE_NOOP("WaveMetadata", "Key")},
        std::pair{u"BPM", QT_TRANSLATE_NOOP("WaveMetadata", "BPM")}
    };
    const auto field = std::find_if(fields.cbegin(), fields.cend(), [&](const auto &entry) {
        return name.compare(QStringView(entry.first), Qt::CaseInsensitive) == 0;
    });
    return field == fields.cend() ? nullptr : field->second;
}

QList<WaveTag> parseSmed(QByteArray bytes)
{
    constexpr int lengthSize = 4;
    constexpr int blockSize = 8;
    if (bytes.size() < lengthSize + blockSize || (bytes.size() - lengthSize) % blockSize)
        return {};
    const auto size = qFromBigEndian<quint32>(bytes.constData());
    const auto ciphertextSize = bytes.size() - lengthSize;
    if (size < 2 || (size & 1) || size > ciphertextSize || ciphertextSize - size >= blockSize)
        return {};

    constexpr unsigned char compatibilityKey[] = {'u', '7', 'w', '5', '8', 'h', 'e', '4', '7', '4', '6'};
    AVBlowfish cipher;
    av_blowfish_init(&cipher, compatibilityKey, sizeof(compatibilityKey));
    auto *payload = reinterpret_cast<uint8_t *>(bytes.data() + lengthSize);
    av_blowfish_crypt(&cipher, payload, payload, int(ciphertextSize / blockSize), nullptr, 1);
    auto xmlData = QByteArrayView(bytes).sliced(lengthSize, size);
    if (!xmlData.startsWith("\xff\xfe") && !xmlData.startsWith("\xfe\xff"))
        return {};
    while (xmlData.size() > 2 && xmlData.last(2) == QByteArrayView("\0\0", 2))
        xmlData = xmlData.first(xmlData.size() - 2);

    QXmlStreamReader xml(xmlData);
    xml.setEntityExpansionLimit(256);
    QList<WaveTag> tags;
    int depth = 0;
    const char *label = nullptr;
    QString value;
    while (!xml.atEnd()) {
        switch (xml.readNext()) {
        case QXmlStreamReader::DTD:
            return {};
        case QXmlStreamReader::StartElement:
            ++depth;
            if (depth > 24 || (depth == 1 && xml.name() != u"MAGIC"))
                return {};
            if (depth == 2 && tags.size() < 32 && xml.attributes().value(u"type") != u"NSData") {
                label = smedLabel(xml.name());
                value.clear();
            } else if (depth > 2) {
                label = nullptr;
            }
            break;
        case QXmlStreamReader::Characters:
            if (label) {
                const auto text = xml.text();
                if (value.size() + text.size() <= 4096)
                    value += text;
                else
                    label = nullptr;
            }
            break;
        case QXmlStreamReader::EndElement:
            if (depth == 2 && label) {
                auto text = value.trimmed();
                if (!text.isEmpty())
                    tags.append({label, std::move(text), false});
                label = nullptr;
            }
            --depth;
            break;
        default:
            break;
        }
    }
    return xml.hasError() ? QList<WaveTag>{} : tags;
}

} // namespace

extern "C" Q_DECL_EXPORT void somium_read_smed(QByteArray bytes, QList<WaveTag> &tags)
{
    tags = parseSmed(std::move(bytes));
}

} // namespace somium
