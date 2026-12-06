#include "ui/typography.h"

#include <QFontDatabase>
#include <QFontMetrics>
#include <QLocale>
#include <QPainter>
#include <QTextLayout>

#include <hb.h>
#include <hb-ot.h>

#include <array>
#include <cmath>

namespace somium {
namespace {

QByteArray languageTag(CjkLanguage selected)
{
    const auto system = QLocale::system();
    if (selected == CjkLanguage::System) {
        switch (system.language()) {
        case QLocale::Chinese:
            selected = system.script() == QLocale::TraditionalHanScript
                ? CjkLanguage::TraditionalChinese : CjkLanguage::SimplifiedChinese;
            break;
        case QLocale::Japanese: selected = CjkLanguage::Japanese; break;
        case QLocale::Korean: selected = CjkLanguage::Korean; break;
        default: return system.bcp47Name().toLatin1();
        }
    }

    switch (selected) {
    case CjkLanguage::SimplifiedChinese: return "zh-Hans";
    case CjkLanguage::TraditionalChinese: return "zh-Hant";
    case CjkLanguage::Japanese: return "ja";
    case CjkLanguage::Korean: return "ko";
    case CjkLanguage::System: return system.bcp47Name().toLatin1();
    }
    return {};
}

QStringList regionalFamilies(QByteArrayView language)
{
    if (language == "zh-Hans")
        return {QStringLiteral("Noto Sans CJK SC"), QStringLiteral("Source Han Sans SC"),
                QStringLiteral("Microsoft YaHei"), QStringLiteral("SimHei")};
    if (language == "zh-Hant")
        return {QStringLiteral("Noto Sans CJK TC"), QStringLiteral("Source Han Sans TC"),
                QStringLiteral("Microsoft JhengHei"), QStringLiteral("MingLiU")};
    if (language == "ja")
        return {QStringLiteral("Noto Sans CJK JP"), QStringLiteral("Source Han Sans JP"),
                QStringLiteral("Yu Gothic"), QStringLiteral("Meiryo")};
    if (language == "ko")
        return {QStringLiteral("Noto Sans CJK KR"), QStringLiteral("Source Han Sans KR"),
                QStringLiteral("Malgun Gothic"), QStringLiteral("Gulim")};
    return {};
}

char32_t scalarAt(QStringView text, qsizetype index)
{
    const auto first = text.at(index);
    if (first.isHighSurrogate() && index + 1 < text.size() && text.at(index + 1).isLowSurrogate())
        return QChar::surrogateToUcs4(first, text.at(index + 1));
    return first.unicode();
}

char32_t variationAfter(QStringView text, qsizetype index, char32_t scalar)
{
    const auto following = index + (scalar > 0xFFFF ? 2 : 1);
    if (following >= text.size())
        return 0;
    const auto candidate = scalarAt(text, following);
    return (candidate >= 0xFE00 && candidate <= 0xFE0F)
        || (candidate >= 0xE0100 && candidate <= 0xE01EF) ? candidate : 0;
}

hb_blob_t *fontTable(hb_face_t *, hb_tag_t tag, void *data)
{
    const auto tableTag = QFont::Tag::fromValue(tag);
    if (!tableTag)
        return hb_blob_get_empty();
    const auto table = static_cast<const QRawFont *>(data)->fontTable(*tableTag);
    return hb_blob_create(table.constData(), table.size(), HB_MEMORY_MODE_DUPLICATE, nullptr, nullptr);
}

bool equalDigitAdvances(const QFont &font)
{
    QTextLayout layout(QStringLiteral("0123456789"), font);
    layout.beginLayout();
    const auto line = layout.createLine();
    layout.endLayout();
    if (!line.isValid())
        return false;
    const qreal first = line.cursorToX(1) - line.cursorToX(0);
    for (int digit = 1; digit < 10; ++digit) {
        if (std::abs(line.cursorToX(digit + 1) - line.cursorToX(digit) - first) > 0.02)
            return false;
    }
    return first > 0;
}

void enableTabularFigures(QFont &font)
{
    font.setFeature("tnum", 1);
    font.setFeature("zero", 1);
    font.setFeature("liga", 0);
    font.setKerning(false);
}

QString firstInstalledFamily(std::initializer_list<const char *> candidates)
{
    const auto installed = QFontDatabase::families();
    for (const char *candidate : candidates) {
        const auto name = QString::fromLatin1(candidate);
        if (installed.contains(name, Qt::CaseInsensitive))
            return name;
    }
    return {};
}

} // namespace

Typography::Typography(QFont systemFont)
    : systemFont_(std::move(systemFont))
{
}

void Typography::apply(const TypographyPreferences &preferences)
{
    preferences_ = preferences;
    language_ = somium::languageTag(preferences.cjkLanguage);
    uiFont_ = systemFont_;
    if (!preferences.family.isEmpty()) {
        uiFont_.setFamily(preferences.family);
    } else if (const auto preferred = firstInstalledFamily({"Inter"}); !preferred.isEmpty()) {
        uiFont_.setFamily(preferred);
    }
    if (preferences.pointSize > 0)
        uiFont_.setPointSizeF(preferences.pointSize);
    if (preferences.weight > 0)
        uiFont_.setWeight(static_cast<QFont::Weight>(preferences.weight));
    else
        uiFont_.setWeight(QFont::Normal);

    if (!preferences.fallbackFamilies.isEmpty()) {
        auto families = uiFont_.families();
        families.append(preferences.fallbackFamilies);
        families.removeDuplicates();
        uiFont_.setFamilies(families);
    }
    auto hanFallback = preferences.fallbackFamilies;
    hanFallback.append(regionalFamilies(language_));
    hanFallback.removeDuplicates();
    if (QFontDatabase::applicationFallbackFontFamilies(QChar::Script_Han) != hanFallback)
        QFontDatabase::setApplicationFallbackFontFamilies(QChar::Script_Han, hanFallback);

    numericFont_.reset();
    shapingFonts_.clear();
}

const QFont &Typography::uiFont() const
{
    return uiFont_;
}

const QFont &Typography::numericFont() const
{
    if (!numericFont_) {
        const auto applySizing = [this](QFont &target) {
            if (uiFont_.pointSizeF() > 0)
                target.setPointSizeF(uiFont_.pointSizeF());
            else if (uiFont_.pixelSize() > 0)
                target.setPixelSize(uiFont_.pixelSize());
            target.setWeight(uiFont_.weight());
            enableTabularFigures(target);
        };
        if (!preferences_.numericFamily.isEmpty()) {
            QFont candidate = uiFont_;
            candidate.setFamily(preferences_.numericFamily);
            applySizing(candidate);
            if (equalDigitAdvances(candidate)) {
                numericFont_ = candidate;
                return *numericFont_;
            }
        } else if (const auto preferred = firstInstalledFamily({"JetBrains Mono", "IBM Plex Mono"}); !preferred.isEmpty()) {
            QFont candidate = uiFont_;
            candidate.setFamily(preferred);
            applySizing(candidate);
            if (equalDigitAdvances(candidate)) {
                numericFont_ = candidate;
                return *numericFont_;
            }
        }
        QFont candidate = uiFont_;
        enableTabularFigures(candidate);
        if (equalDigitAdvances(candidate)) {
            numericFont_ = candidate;
        } else {
            QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
            applySizing(mono);
            numericFont_ = mono;
        }
    }
    return *numericFont_;
}

int Typography::rowPadding() const
{
    switch (preferences_.density) {
    case Density::Compact: return 4;
    case Density::Standard: return 8;
    case Density::Comfortable: return 14;
    }
    return 8;
}

int Typography::rowHeight(const QFont &font) const
{
    int minimum = 28;
    switch (preferences_.density) {
    case Density::Compact: minimum = 24; break;
    case Density::Standard: minimum = 28; break;
    case Density::Comfortable: minimum = 34; break;
    }
    return qMax(minimum, QFontMetrics(font).height() + rowPadding());
}

int Typography::cellPadding() const
{
    switch (preferences_.density) {
    case Density::Compact: return 8;
    case Density::Standard: return 10;
    case Density::Comfortable: return 12;
    }
    return 10;
}

QString Typography::languageTag() const
{
    return QString::fromLatin1(language_);
}

quint32 Typography::localizedGlyph(const QRawFont &font, char32_t scalar, char32_t selector) const
{
    if (!font.isValid())
        return 0;
    if (shapingFonts_.size() >= 16 && !shapingFonts_.contains(font))
        shapingFonts_.clear();
    auto &shaper = shapingFonts_[font];
    if (!shaper.font) {
        auto *face = hb_face_create_for_tables(fontTable, new QRawFont(font), [](void *rawFont) {
            delete static_cast<QRawFont *>(rawFont);
        });
        shaper.font = std::shared_ptr<hb_font_t>(hb_font_create(face), hb_font_destroy);
        hb_ot_font_set_funcs(shaper.font.get());
        hb_face_destroy(face);
    }

    const quint64 key = (static_cast<quint64>(scalar) << 32) | selector;
    if (auto found = shaper.localizedGlyphs.constFind(key); found != shaper.localizedGlyphs.cend())
        return *found;

    const std::array<hb_codepoint_t, 2> codepoints{scalar, selector};
    auto *buffer = hb_buffer_create();
    hb_buffer_add_codepoints(buffer, codepoints.data(), selector ? 2 : 1, 0, -1);
    hb_buffer_set_direction(buffer, HB_DIRECTION_LTR);
    hb_buffer_set_script(buffer, HB_SCRIPT_HAN);
    hb_buffer_set_language(buffer, hb_language_from_string(language_.constData(), language_.size()));
    hb_shape(shaper.font.get(), buffer, nullptr, 0);
    unsigned int count = 0;
    const auto *info = hb_buffer_get_glyph_infos(buffer, &count);
    const quint32 glyph = count == 1 ? info[0].codepoint : 0;
    hb_buffer_destroy(buffer);

    if (shaper.localizedGlyphs.size() >= 4096)
        shaper.localizedGlyphs.clear();
    shaper.localizedGlyphs.insert(key, glyph);
    return glyph;
}

QList<QGlyphRun> Typography::glyphRuns(const QTextLayout &layout) const
{
    auto runs = layout.glyphRuns(-1, -1, QTextLayout::DefaultRetrievalFlags | QTextLayout::RetrieveStringIndexes);
    const auto content = layout.text();
    for (auto &run : runs) {
        auto glyphs = run.glyphIndexes();
        const auto indices = run.stringIndexes();
        for (qsizetype index = 0; index < indices.size() && index < glyphs.size(); ++index) {
            const auto cluster = indices.at(index);
            if (cluster < 0 || cluster >= content.size())
                continue;
            if ((index > 0 && indices.at(index - 1) == cluster)
                || (index + 1 < indices.size() && indices.at(index + 1) == cluster))
                continue;
            const char32_t scalar = scalarAt(content, cluster);
            if (QChar::script(scalar) != QChar::Script_Han)
                continue;
            const auto variant = localizedGlyph(run.rawFont(), scalar, variationAfter(content, cluster, scalar));
            if (variant)
                glyphs[index] = variant;
        }
        run.setGlyphIndexes(glyphs);
    }
    return runs;
}

bool Typography::hasLocalizedGlyphs(QStringView text)
{
    for (qsizetype index = 0; index < text.size(); ++index) {
        if (QChar::script(scalarAt(text, index)) == QChar::Script_Han)
            return true;
    }
    return false;
}

void Typography::drawLocalized(QPainter &painter, const QRect &rect, const QString &text,
                               const QFont &font, Qt::Alignment alignment) const
{
    QTextLayout layout(text, font, painter.device());
    QTextOption option;
    option.setWrapMode(QTextOption::NoWrap);
    layout.setTextOption(option);
    layout.beginLayout();
    const auto line = layout.createLine();
    layout.endLayout();
    if (!line.isValid())
        return;
    const QPointF origin(alignment & Qt::AlignRight ? rect.right() + 1 - line.naturalTextWidth() : rect.left(),
                         rect.top() + (rect.height() - line.height()) / 2.0);
    for (const auto &run : glyphRuns(layout))
        painter.drawGlyphRun(origin, run);
}

} // namespace somium
