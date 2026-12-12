#include "ui/controlstyle.h"

#include <QApplication>
#include <QColor>
#include <QDebug>
#include <QImage>
#include <QPainter>
#include <QPoint>
#include <QStyleFactory>
#include <QStyleOptionButton>

#include <array>
#include <cmath>
#include <cstdlib>

// ControlStyle paints the check box indicator into a slot centred on the
// option rect. QRect::center() rounds down, so deriving that slot from the
// centre moved it a pixel up and left, and the clip around the indicator cut
// the leading edges away: the box lost its left and top outline. The test
// renders the primitive at two device pixel ratios and requires the outline on
// all four sides.

namespace {

constexpr int indicatorSize = 14;
constexpr int tolerance = 6;

bool near(const QColor &first, const QColor &second)
{
    return std::abs(first.red() - second.red()) <= tolerance
        && std::abs(first.green() - second.green()) <= tolerance
        && std::abs(first.blue() - second.blue()) <= tolerance;
}

} // namespace

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);

    somium::ThemeTokens tokens;
    tokens.bgCanvas = QColor(0xfa, 0xfb, 0xfc);
    tokens.borderControl = QColor(0x8a, 0x94, 0xa2);
    tokens.borderSubtle = QColor(0xc8, 0xcf, 0xd8);
    tokens.textPrimary = QColor(0x15, 0x19, 0x20);
    tokens.textDimmed = QColor(0x6a, 0x74, 0x82);
    tokens.accentPrimary = QColor(0x16, 0x68, 0xdc);
    tokens.bgElevated = QColor(0xf2, 0xf5, 0xf8);

    somium::ControlStyle style(QStyleFactory::create(QStringLiteral("Fusion")));
    style.setTokens(tokens);

    for (const double ratio : {1.0, 2.0}) {
        const int size = static_cast<int>(std::lround(indicatorSize * ratio));
        QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
        image.fill(tokens.bgCanvas);
        QPainter painter(&image);
        painter.scale(ratio, ratio);
        QStyleOptionButton option;
        option.rect = QRect(0, 0, indicatorSize, indicatorSize);
        option.state = QStyle::State_Enabled;
        style.drawPrimitive(QStyle::PE_IndicatorCheckBox, &option, &painter, nullptr);
        painter.end();

        const int middle = size / 2;
        const std::array<QPoint, 4> edges{QPoint(0, middle), QPoint(size - 1, middle),
                                          QPoint(middle, 0), QPoint(middle, size - 1)};
        for (const QPoint &edge : edges) {
            if (!near(image.pixelColor(edge), tokens.borderControl)) {
                qCritical("No outline at %d,%d for a %gx indicator: %s", edge.x(), edge.y(), ratio,
                          qPrintable(image.pixelColor(edge).name()));
                return 1;
            }
        }
    }
    return 0;
}
