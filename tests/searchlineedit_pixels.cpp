#include "ui/searchlineedit.h"
#include "ui/theme.h"

#include <QApplication>
#include <QDebug>
#include <QImage>
#include <QPalette>

#include <algorithm>
#include <cmath>

// The filter field paints its own text so a field name can carry a colour. The
// origin of that text has to stay put while a query grows: an origin recovered
// from the caret moved by up to a pixel on nearly every keystroke, which read
// as the whole line jittering left and right. The test types a query one
// character at a time and requires the first inked column to keep its place,
// and to do so from every caret position.

namespace {

int firstInkColumn(const QImage &image, double scale)
{
    // Start past the leading search icon, which is part of the field rather
    // than of the query. A pixel counts once it is mostly covered: the syntax
    // colours are dimmer than the plain text, so a lightness threshold tuned
    // for white would find the first glyph a few pixels late.
    const QColor background(0x24, 0x24, 0x24);
    const int from = static_cast<int>(std::floor(32 * scale));
    // The focus ring runs along the top and bottom edges, so the scan keeps to
    // the rows the glyphs occupy.
    const int top = static_cast<int>(std::ceil(4 * scale));
    const int bottom = image.height() - top;
    for (int x = from; x < image.width(); ++x) {
        for (int y = top; y < bottom; ++y) {
            const QColor pixel = image.pixelColor(x, y);
            // A half-covered pixel, not the faintest antialiased edge: the
            // edges of a glyph can survive a one-pixel move while its core
            // does not, and the failure being caught is exactly that move.
            const int spread = std::max({std::abs(pixel.red() - background.red()),
                                         std::abs(pixel.green() - background.green()),
                                         std::abs(pixel.blue() - background.blue())});
            if (spread > 128)
                return x;
        }
    }
    return -1;
}

} // namespace

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    app.setStyleSheet(QStringLiteral(
        "QLineEdit { background-color:#242424; color:#ffffff; border:1px solid #555555;"
        " border-radius:4px; padding:4px 8px; }"
        " QLineEdit:focus { border:1px solid #66aaff; }"
        " QLineEdit QToolButton { background:transparent; border:none; padding:0px;"
        " min-width:0px; min-height:0px; }"));

    somium::ThemeTokens tokens;
    tokens.bgPrimary = QColor(0x24, 0x24, 0x24);
    tokens.textPrimary = QColor(0xff, 0xff, 0xff);
    tokens.textMuted = QColor(0x80, 0x80, 0x80);
    tokens.rowSelected = QColor(0x33, 0x55, 0x77);
    tokens.syntaxPrefix = QColor(0x88, 0xcc, 0xff);
    tokens.syntaxOperator = QColor(0xff, 0xcc, 0x88);

    somium::SearchLineEdit field;
    field.setTheme(tokens);
    field.setClearButtonEnabled(true);
    // No caret in the picture: the blink is a moving mark of its own and the
    // query column is what this test measures.
    field.setFocusPolicy(Qt::NoFocus);
    field.resize(320, 30);
    QPalette palette = field.palette();
    palette.setColor(QPalette::Base, QColor(0x24, 0x24, 0x24));
    palette.setColor(QPalette::Text, QColor(0xff, 0xff, 0xff));
    palette.setColor(QPalette::Window, QColor(0x24, 0x24, 0x24));
    field.setPalette(palette);
    field.show();
    app.processEvents();

    const double scale = field.grab().toImage().devicePixelRatio();
    const QString query = QStringLiteral("desc:\"metal scrape\" hz:>=96000 -snow");
    int column = -1;
    for (int length = 1; length <= query.size(); ++length) {
        field.setText(query.left(length));
        field.setCursorPosition(length);
        app.processEvents();
        const int ink = firstInkColumn(field.grab().toImage(), scale);
        if (ink < 0) {
            qCritical("No text was painted at length %d.", length);
            return 1;
        }
        if (column < 0)
            column = ink;
        else if (ink != column) {
            qCritical("The query moved from column %d to %d at length %d.", column, ink, length);
            return 1;
        }
    }

    field.setText(query);
    for (int position = 0; position <= query.size(); ++position) {
        field.setCursorPosition(position);
        app.processEvents();
        const int ink = firstInkColumn(field.grab().toImage(), scale);
        if (ink != column) {
            qCritical("Caret %d moved the query from column %d to %d.", position, column, ink);
            return 1;
        }
    }
    return 0;
}
