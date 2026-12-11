#include "ui/gainbar.h"

#include "ui/metrics.h"

#include <QEvent>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QInputDialog>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <cmath>

namespace somium {
namespace {

constexpr int minimumDb = -60;
constexpr int maximumDb = 12;
constexpr int minimumBarWidth = 160;
constexpr qreal barTop = 2.0;
constexpr qreal barHeight = 11.0;
constexpr qreal barRadius = 2.0;

struct GainStop
{
    int db;
    qreal fraction;
};

// Fader travel is intentionally uneven. −12 dB … 0 dB, where trims usually
// happen, spans nearly half the bar, and each decibel there is several pixels
// wide. The extreme cut below −24 dB is compressed into a short tail.
constexpr std::array gainStops{
    GainStop{minimumDb, 0.00}, GainStop{-40, 0.08}, GainStop{-24, 0.18}, GainStop{-12, 0.30},
    GainStop{-6, 0.50},        GainStop{-3, 0.62},  GainStop{0, 0.74},    GainStop{3, 0.82},
    GainStop{6, 0.90},         GainStop{maximumDb, 1.00},
};

constexpr std::array minorTicks{-40, -24, -20, -10, -3, 3, 6};
constexpr std::array majorTicks{minimumDb, -12, -6, 0, maximumDb};

qreal fractionForDb(int db)
{
    db = std::clamp(db, minimumDb, maximumDb);
    for (qsizetype index = 1; index < qsizetype(gainStops.size()); ++index) {
        const auto &low = gainStops[index - 1];
        const auto &high = gainStops[index];
        if (db <= high.db) {
            const qreal ratio = qreal(db - low.db) / qreal(high.db - low.db);
            return low.fraction + ratio * (high.fraction - low.fraction);
        }
    }
    return 1.0;
}

int dbForFraction(qreal fraction)
{
    fraction = std::clamp(fraction, 0.0, 1.0);
    for (qsizetype index = 1; index < qsizetype(gainStops.size()); ++index) {
        const auto &low = gainStops[index - 1];
        const auto &high = gainStops[index];
        if (fraction <= high.fraction) {
            const qreal ratio = (fraction - low.fraction) / (high.fraction - low.fraction);
            return std::clamp(qRound(low.db + ratio * (high.db - low.db)), minimumDb, maximumDb);
        }
    }
    return maximumDb;
}

QString gainText(int db)
{
    if (db > 0)
        return QStringLiteral("+%1").arg(db);
    if (db < 0)
        return QStringLiteral("\u2212%1").arg(-db);
    return QStringLiteral("0");
}

QFont labelFont(const QFont &base)
{
    QFont font = base;
    if (font.pointSizeF() > 0)
        font.setPointSizeF(qMax(7.5, font.pointSizeF() - 1.0));
    else if (font.pixelSize() > 0)
        font.setPixelSize(qMax(9, font.pixelSize() - 2));
    return font;
}

QColor blend(const QColor &base, const QColor &tint, qreal ratio)
{
    const auto mix = [ratio](int first, int second) {
        return qBound(0, qRound(first * (1.0 - ratio) + second * ratio), 255);
    };
    return QColor(mix(base.red(), tint.red()), mix(base.green(), tint.green()), mix(base.blue(), tint.blue()));
}

QColor withAlpha(QColor color, int alpha)
{
    color.setAlpha(alpha);
    return color;
}

} // namespace

GainBar::GainBar(QWidget *parent)
    : QWidget(parent)
{
    setAccessibleName(tr("Playback gain"));
    setAccessibleDescription(tr("Gain from −60 to +12 dB. 0 dB is unity."));
    setToolTip(tr("Playback gain · Click or drag to set · Middle-click resets to 0 dB · "
                  "Right-click to type a value"));
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    setMinimumWidth(metrics::scaled(minimumBarWidth, font()));
    setMinimumHeight(sizeHint().height());
}

void GainBar::setTheme(const ThemeTokens &tokens)
{
    theme_ = tokens;
    update();
}

int GainBar::value() const
{
    return value_;
}

void GainBar::setValue(int decibels)
{
    decibels = std::clamp(decibels, minimumDb, maximumDb);
    if (decibels == value_)
        return;
    value_ = decibels;
    update();
    emit valueChanged(value_);
}

QSize GainBar::sizeHint() const
{
    const auto label = QFontMetrics(labelFont(font())).height();
    return {metrics::scaled(300, font()), qCeil(barTop + barHeight + 4.0 + label)};
}

qreal GainBar::trackLeft() const
{
    return 0.5;
}

qreal GainBar::trackWidth() const
{
    return qMax(1.0, width() - 1.0);
}

void GainBar::setValueFromPosition(qreal x)
{
    setValue(dbForFraction((x - trackLeft()) / trackWidth()));
}

void GainBar::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange) {
        // The remembered minimum height was measured from the original font;
        // without this the labels row clipped instead of growing with it.
        setMinimumWidth(metrics::scaled(minimumBarWidth, font()));
        setMinimumHeight(sizeHint().height());
        updateGeometry();
    }
}

void GainBar::focusInEvent(QFocusEvent *event)
{
    QWidget::focusInEvent(event);
    update();
}

void GainBar::focusOutEvent(QFocusEvent *event)
{
    QWidget::focusOutEvent(event);
    update();
}

void GainBar::keyPressEvent(QKeyEvent *event)
{
    switch (event->key()) {
    case Qt::Key_Left:
    case Qt::Key_Down: setValue(value_ - 1); break;
    case Qt::Key_Right:
    case Qt::Key_Up: setValue(value_ + 1); break;
    case Qt::Key_PageDown: setValue(value_ - 3); break;
    case Qt::Key_PageUp: setValue(value_ + 3); break;
    case Qt::Key_Home: setValue(minimumDb); break;
    case Qt::Key_End: setValue(maximumDb); break;
    default:
        QWidget::keyPressEvent(event);
        return;
    }
    event->accept();
}

void GainBar::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::RightButton) {
        bool accepted = false;
        const int gain = QInputDialog::getInt(this, tr("Playback Gain"), tr("Gain (dB):"), value_,
                                              minimumDb, maximumDb, 1, &accepted);
        if (accepted)
            setValue(gain);
        event->accept();
        return;
    }
    if (event->button() == Qt::MiddleButton) {
        setValue(0);
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        setFocus(Qt::MouseFocusReason);
        dragging_ = true;
        setValueFromPosition(event->position().x());
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void GainBar::mouseMoveEvent(QMouseEvent *event)
{
    if (!dragging_) {
        QWidget::mouseMoveEvent(event);
        return;
    }
    setValueFromPosition(event->position().x());
    event->accept();
}

void GainBar::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !dragging_) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    dragging_ = false;
    event->accept();
}

void GainBar::wheelEvent(QWheelEvent *event)
{
    const int steps = event->angleDelta().y() / 120;
    if (steps == 0) {
        event->ignore();
        return;
    }
    setValue(value_ + steps);
    event->accept();
}

void GainBar::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QColor trough = theme_ ? (theme_->dark ? QColor(0x18, 0x1C, 0x24) : QColor(0xDC, 0xE2, 0xEB))
                                 : palette().base().color();
    const QColor border = hasFocus() && theme_ ? theme_->accentPrimary
                                               : (theme_ ? theme_->borderSubtle : palette().mid().color());
    const QColor fill = theme_ ? blend(theme_->bgCanvas, theme_->textMuted, theme_->dark ? 0.70 : 0.62)
                               : palette().mid().color();
    const QColor handle = theme_ ? theme_->textSecondary : palette().text().color();
    const QColor tick = theme_ ? theme_->textPrimary : palette().text().color();
    const QColor label = theme_ ? theme_->textMuted : palette().windowText().color();
    const QColor zeroLabel = theme_ ? theme_->textSecondary : palette().windowText().color();

    const QRectF track(trackLeft(), barTop + 0.5, trackWidth(), barHeight);
    QPainterPath trackPath;
    trackPath.addRoundedRect(track, barRadius, barRadius);
    painter.fillPath(trackPath, trough);

    const qreal handleX = track.left() + fractionForDb(value_) * track.width();
    painter.save();
    painter.setClipPath(trackPath);
    painter.fillRect(QRectF(track.left(), track.top(), handleX - track.left(), track.height()), fill);
    painter.restore();

    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(border, 1.0));
    painter.drawRoundedRect(track, barRadius, barRadius);

    const qreal dpr = devicePixelRatioF();
    const auto snap = [dpr](qreal x) { return std::round(x * dpr) / dpr; };
    const qreal hairline = 1.0 / dpr;
    const qreal trackBottom = track.bottom() - 1.0;

    painter.setRenderHint(QPainter::Antialiasing, false);
    for (const int db : minorTicks) {
        const qreal x = snap(track.left() + fractionForDb(db) * track.width());
        painter.fillRect(QRectF(x, trackBottom - 3.0, hairline, 3.0), withAlpha(tick, 40));
    }
    for (const int db : majorTicks) {
        const qreal x = snap(track.left() + fractionForDb(db) * track.width());
        const bool unity = db == 0;
        painter.fillRect(QRectF(x, track.top() + 1.0, hairline, track.height() - 1.0),
                         withAlpha(tick, unity ? 190 : 80));
    }
    painter.fillRect(QRectF(qBound(0.0, snap(handleX) - 1.0, width() - 2.0), barTop - 1.0, 2.0, barHeight + 2.0),
                     handle);

    const QFont font = labelFont(this->font());
    const QFontMetrics metrics(font);
    const int labelHeight = metrics.height();
    const int labelTop = qMax(int(barTop + barHeight) + 2, height() - labelHeight - 1);
    // The end labels used a fixed 44 px box, which clipped the widest reading
    // once the numeric font grew. Measure the widest label instead.
    const int labelWidth = metrics.horizontalAdvance(gainText(minimumDb)) + 8;
    const QFont unityFont = [&font] {
        QFont bold = font;
        bold.setWeight(QFont::DemiBold);
        return bold;
    }();
    for (const int db : {minimumDb, maximumDb}) {
        const bool minimum = db == minimumDb;
        const QRect rect = minimum ? QRect(0, labelTop, labelWidth, labelHeight)
                                   : QRect(width() - labelWidth, labelTop, labelWidth, labelHeight);
        painter.setFont(font);
        painter.setPen(label);
        painter.drawText(rect, (minimum ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter, gainText(db));
    }
    // The inner labels are dropped as soon as they would collide with a
    // neighbour, so a narrow strip or a large numeric font never stacks two
    // readings on top of each other.
    int lastRight = labelWidth;
    for (const int db : {-12, -6, 0}) {
        const qreal x = track.left() + fractionForDb(db) * track.width();
        const int left = qRound(x) - labelWidth / 2;
        if (left < lastRight + 4 || left + labelWidth > width() - labelWidth - 4)
            continue;
        painter.setFont(db == 0 ? unityFont : font);
        painter.setPen(db == 0 ? zeroLabel : label);
        painter.drawText(QRect(left, labelTop, labelWidth, labelHeight),
                         Qt::AlignHCenter | Qt::AlignVCenter, gainText(db));
        lastRight = left + labelWidth;
    }
}

} // namespace somium
