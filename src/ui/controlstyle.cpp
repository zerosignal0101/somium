#include "ui/controlstyle.h"

#include <QApplication>
#include <QPainter>
#include <QStyleFactory>
#include <QStyleOption>

#include <array>

namespace somium {
namespace {

// Sits in a 14x14 indicator: the apex of the tick, its heel, and its foot.
constexpr std::array<QPointF, 3> checkMark{{{3.6, 7.4}, {6.1, 9.9}, {10.6, 4.4}}};
constexpr int indicatorSize = 14;

ControlStyle *installedStyle = nullptr;

} // namespace

ControlStyle::ControlStyle(QStyle *base)
    : QProxyStyle(base)
{
}

void ControlStyle::setTokens(const ThemeTokens &tokens)
{
    tokens_ = tokens;
}

int ControlStyle::pixelMetric(PixelMetric metric, const QStyleOption *option, const QWidget *widget) const
{
    if (metric == PM_IndicatorWidth || metric == PM_IndicatorHeight)
        return indicatorSize;
    return QProxyStyle::pixelMetric(metric, option, widget);
}

void ControlStyle::drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter,
                                 const QWidget *widget) const
{
    if (element != PE_IndicatorCheckBox || !option || !painter || !tokens_.bgCanvas.isValid()) {
        QProxyStyle::drawPrimitive(element, option, painter, widget);
        return;
    }

    // QRect::center() rounds down, so a 14x14 option rect reports (6, 6) and
    // centring by half the indicator put the slot at (-1, -1). The clip around
    // the indicator then cut the leading edges away; alignedRect keeps the slot
    // inside the rect.
    const QRect slot = QStyle::alignedRect(option->direction, Qt::AlignCenter,
                                           QSize(indicatorSize, indicatorSize), option->rect);
    const bool checked = option->state.testFlag(State_On);
    const bool mixed = option->state.testFlag(State_NoChange);
    const bool enabled = option->state.testFlag(State_Enabled);

    QColor outline = enabled ? tokens_.borderControl : tokens_.borderSubtle;
    QColor fill = tokens_.bgCanvas;
    QColor ink = tokens_.textPrimary;
    if (checked || mixed) {
        fill = legibleFill(tokens_.accentPrimary);
        ink = inkOn(fill);
        outline = fill;
        if (!enabled) {
            fill = tokens_.bgElevated;
            ink = tokens_.textDimmed;
            outline = tokens_.borderSubtle;
        }
    } else if (enabled && option->state.testFlag(State_MouseOver)) {
        outline = tokens_.accentPrimary;
    }

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(QPen(outline, 1.0));
    painter->setBrush(fill);
    painter->drawRoundedRect(QRectF(slot).adjusted(0.5, 0.5, -0.5, -0.5), 3.0, 3.0);

    if (checked) {
        painter->translate(slot.topLeft());
        QPen pen(ink, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter->setPen(pen);
        painter->setBrush(Qt::NoBrush);
        painter->drawPolyline(checkMark.data(), int(checkMark.size()));
    } else if (mixed) {
        const qreal middle = slot.center().y() + 0.5;
        painter->setPen(QPen(ink, 2.0, Qt::SolidLine, Qt::FlatCap));
        painter->drawLine(QPointF(slot.left() + 3.5, middle), QPointF(slot.right() - 2.5, middle));
    }
    painter->restore();
}

void installControlStyle()
{
    if (installedStyle)
        return;
    installedStyle = new ControlStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    QApplication::setStyle(installedStyle);
}

void applyControlStyleTokens(const ThemeTokens &tokens)
{
    if (installedStyle)
        installedStyle->setTokens(tokens);
}

} // namespace somium
