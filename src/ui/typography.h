#pragma once

#include "storage/preferences.h"

#include <QFont>
#include <QGlyphRun>
#include <QRawFont>

#include <memory>
#include <optional>

class QPainter;
class QTextLayout;
struct hb_font_t;

namespace somium {

class Typography
{
public:
    explicit Typography(QFont systemFont);

    void apply(const TypographyPreferences &preferences);
    const QFont &uiFont() const;
    const QFont &numericFont() const;
    int rowPadding() const;
    int rowHeight(const QFont &font) const;
    int cellPadding() const;
    QString languageTag() const;
    QList<QGlyphRun> glyphRuns(const QTextLayout &layout) const;
    static bool hasLocalizedGlyphs(QStringView text);
    void drawLocalized(QPainter &painter, const QRect &rect, const QString &text,
                       const QFont &font, Qt::Alignment alignment) const;

private:
    struct ShapingFont
    {
        std::shared_ptr<hb_font_t> font;
        QHash<quint64, quint32> localizedGlyphs;
    };

    quint32 localizedGlyph(const QRawFont &font, char32_t scalar, char32_t selector) const;

    QFont systemFont_;
    QFont uiFont_;
    TypographyPreferences preferences_;
    QByteArray language_;
    mutable std::optional<QFont> numericFont_;
    mutable QHash<QRawFont, ShapingFont> shapingFonts_;
};

} // namespace somium
