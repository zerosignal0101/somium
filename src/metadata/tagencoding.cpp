#include "metadata/tagencoding.h"

#include <QFileInfo>
#include <QStringConverter>

#include <limits>
#include <optional>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <string>
#else
#include <iconv.h>
#endif

namespace somium {
namespace {

std::optional<QString> decodeLegacy(QByteArrayView data, TagEncoding encoding)
{
    if (encoding == TagEncoding::Latin1)
        return QString::fromLatin1(data);
    if (data.empty())
        return QString{};
    if (data.size() > std::numeric_limits<int>::max() / 4)
        return {};

#ifdef Q_OS_WIN
    const unsigned int codePage = encoding == TagEncoding::Gbk ? 936 : 932;
    const int byteCount = static_cast<int>(data.size());
    const int length = MultiByteToWideChar(codePage, MB_ERR_INVALID_CHARS, data.data(), byteCount, nullptr, 0);
    if (length <= 0)
        return {};
    std::wstring text(length, L'\0');
    if (MultiByteToWideChar(codePage, MB_ERR_INVALID_CHARS, data.data(), byteCount, text.data(), length) != length)
        return {};
    return QString::fromWCharArray(text.data(), length);
#else
    const char *name = encoding == TagEncoding::Gbk ? "GBK" : "SHIFT_JIS";
    const auto converter = iconv_open("UTF-8", name);
    if (converter == reinterpret_cast<iconv_t>(-1))
        return {};

    QByteArray output(data.size() * 4, Qt::Uninitialized);
    char *source = const_cast<char *>(data.data());
    char *target = output.data();
    std::size_t remaining = data.size();
    std::size_t available = output.size();
    const auto converted = iconv(converter, &source, &remaining, &target, &available);
    iconv_close(converter);
    if (converted == static_cast<std::size_t>(-1) || remaining != 0)
        return {};
    return QString::fromUtf8(QByteArrayView(output.data(), target - output.data()));
#endif
}

DecodedTag clean(QString text, bool replaced = false)
{
    while (text.endsWith(QChar::Null))
        text.chop(1);
    for (auto &character : text) {
        const auto value = character.unicode();
        if ((value < 32 && value != '\t' && value != '\r' && value != '\n')
            || (value >= 127 && value <= 159)) {
            character = QChar::ReplacementCharacter;
            replaced = true;
        }
    }
    return {std::move(text), replaced};
}

int score(QStringView text, bool japanese, QStringView language)
{
    int points = 0;
    for (const auto character : text) {
        switch (character.script()) {
        case QChar::Script_Han:
            points += 2;
            break;
        case QChar::Script_Hiragana:
        case QChar::Script_Katakana:
            points += japanese && character.unicode() < 0xFF00 ? 5 : 1;
            break;
        default:
            break;
        }
    }
    if (points && ((japanese && language == u"ja") || (!japanese && language.startsWith(u"zh"))))
        points += 1;
    return points;
}

} // namespace

TagEncoding tagEncodingForFile(const Preferences &preferences, const QString &filePath)
{
    if (preferences.folderEncodings.isEmpty())
        return preferences.tagEncoding;
    auto directory = QFileInfo(filePath).absolutePath();
    for (;;) {
        const auto local = preferences.folderEncodings.constFind(directory);
        if (local != preferences.folderEncodings.cend())
            return *local;
        const auto parent = QFileInfo(directory).absolutePath();
        if (parent == directory)
            return preferences.tagEncoding;
        directory = parent;
    }
}

DecodedTag decodeTag(QByteArrayView data, TagEncoding fallback, QStringView cjkLanguage)
{
    const auto unicode = QStringConverter::encodingForData(data);
    QStringDecoder decoder(unicode.value_or(QStringConverter::Utf8), QStringConverter::Flag::Stateless);
    const QString utf8 = decoder(data);
    if (unicode || !decoder.hasError())
        return clean(utf8, decoder.hasError());

    if (fallback != TagEncoding::Automatic) {
        const auto legacy = decodeLegacy(data, fallback);
        return legacy ? clean(*legacy) : clean(utf8, true);
    }

    const auto chinese = decodeLegacy(data, TagEncoding::Gbk);
    const auto japanese = decodeLegacy(data, TagEncoding::ShiftJis);
    const auto chineseScore = chinese ? score(*chinese, false, cjkLanguage) : 0;
    const auto japaneseScore = japanese ? score(*japanese, true, cjkLanguage) : 0;
    if (japaneseScore > chineseScore)
        return clean(*japanese);
    if (chineseScore > 0)
        return clean(*chinese);
    return clean(QString::fromLatin1(data));
}

} // namespace somium
