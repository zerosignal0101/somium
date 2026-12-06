#include "ui/spectrumview.h"

#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>

#include <array>
#include <cmath>

namespace somium {
namespace {

constexpr int floorDb = -96;
constexpr int lowNote = 24;
constexpr int highNote = 120;

double toDb(float power)
{
    return power > 0 ? qBound(double(floorDb), 10 * std::log10(double(power)), 0.0) : floorDb;
}

double lowerNoteBoundary(int note)
{
    return noteFrequency(note) * std::exp2(-1.0 / 24);
}

QString noteName(int note)
{
    constexpr std::array names = {"C", "C♯", "D", "D♯", "E", "F", "F♯", "G", "G♯", "A", "A♯", "B"};
    return QString::fromUtf8(names[note % 12]) + QString::number(note / 12 - 1);
}

QString frequencyLabel(double frequency, bool compact)
{
    if (frequency >= 1000)
        return QLocale().toString(frequency / 1000, 'f', compact && frequency == std::floor(frequency / 1000) * 1000 ? 0 : 2)
            + (compact ? QStringLiteral("k") : QStringLiteral(" kHz"));
    return QLocale().toString(frequency, 'f', compact ? 0 : 1) + (compact ? QString{} : QStringLiteral(" Hz"));
}

} // namespace

SpectrumView::SpectrumView(QWidget *parent)
    : QWidget(parent)
{
    setMinimumHeight(112);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMouseTracking(true);
    setAccessibleName(tr("Frequency spectrum"));
}

void SpectrumView::setTheme(const ThemeTokens &tokens)
{
    theme_ = tokens;
    update();
}

void SpectrumView::setSpectrum(SpectrumFrame spectrum)
{
    if (spectrum.power.isEmpty() && spectrum_.power.isEmpty())
        return;
    spectrum_ = std::move(spectrum);
    update();
}

void SpectrumView::setMusical(bool musical)
{
    musical_ = musical;
    setAccessibleName(musical ? tr("Musical spectrum") : tr("Frequency spectrum"));
    update();
}

QRectF SpectrumView::plot() const
{
    return QRectF(rect()).adjusted(fontMetrics().horizontalAdvance(QStringLiteral("−96")) + 9, 8,
                                  -12, -(fontMetrics().height() + 5));
}

double SpectrumView::upperFrequency() const
{
    const auto nyquist = spectrum_.sampleRate > 0 ? spectrum_.sampleRate * 0.5 : 24000.0;
    return qMin(nyquist, musical_ ? lowerNoteBoundary(highNote + 1) : 20000.0);
}

void SpectrumView::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    const QColor canvas = theme_ ? theme_->bgCanvas : palette().base().color();
    const QColor guide = theme_ ? theme_->waveGrid : palette().mid().color();
    const QColor labelColor = theme_ ? theme_->textMuted : palette().text().color();
    const QColor barFill = theme_ ? theme_->wavePeak : palette().color(QPalette::Accent);
    const QColor crestColor = theme_ ? theme_->waveRms : barFill;

    painter.fillRect(rect(), canvas);
    const auto bounds = plot();
    const double lower = musical_ ? lowerNoteBoundary(lowNote) : 20.0;
    const auto upper = upperFrequency();
    if (upper <= lower || bounds.width() <= 0 || bounds.height() <= 0)
        return;

    const auto transform = painter.deviceTransform();
    const auto inverse = transform.inverted();
    const auto device = transform.mapRect(bounds);
    const auto left = std::ceil(device.left());
    const auto right = std::floor(device.right());
    const auto top = std::ceil(device.top());
    const auto bottom = std::floor(device.bottom());
    if (right <= left || bottom <= top)
        return;
    const auto ratio = upper / lower;
    const auto xFor = [&](double frequency) {
        return left + (right - left) * std::log(frequency / lower) / std::log(ratio);
    };
    const auto yFor = [&](double decibels) {
        return top + (bottom - top) * (decibels / floorDb);
    };
    const auto vertical = [&](double x, const QColor &color) {
        painter.fillRect(inverse.mapRect(QRectF(std::floor(x), top, 1, bottom - top)), color);
    };

    painter.setPen(labelColor);
    for (int db = 0; db >= floorDb; db -= 24) {
        const auto y = std::floor(yFor(db));
        painter.fillRect(inverse.mapRect(QRectF(left, y, right - left, 1)), guide);
        const auto label = db == 0 ? QStringLiteral("0") : QStringLiteral("−%1").arg(-db);
        const auto textY = inverse.map(QPointF(0, y)).y();
        const auto labelHeight = painter.fontMetrics().height();
        const auto labelTop = qMax(0.0, textY - labelHeight * 0.5);
        painter.drawText(QRectF(0, labelTop, bounds.left() - 4, labelHeight), Qt::AlignRight | Qt::AlignVCenter, label);
    }
    double labelEnd = bounds.left() - 8;
    const auto tick = [&](double frequency, const QString &label) {
        if (frequency > upper || frequency < lower)
            return;
        const auto x = xFor(frequency);
        vertical(x, guide);
        const auto textWidth = painter.fontMetrics().horizontalAdvance(label);
        const auto textX = qBound(0.0, inverse.map(QPointF(x, 0)).x() - textWidth * 0.5, width() - double(textWidth));
        if (textX < labelEnd + 4)
            return;
        painter.drawText(QPointF(textX, bounds.bottom() + painter.fontMetrics().ascent() + 3), label);
        labelEnd = textX + textWidth;
    };

    if (musical_) {
        for (int note = lowNote; note <= highNote; ++note) {
            const auto startHz = lowerNoteBoundary(note);
            if (startHz >= upper)
                break;
            if (note % 12 == 0)
                tick(startHz, noteName(note));
            const auto first = std::floor(xFor(startHz));
            const auto last = std::floor(xFor(qMin(upper, lowerNoteBoundary(note + 1))));
            const auto power = spectrum_.peakPower(startHz, lowerNoteBoundary(note + 1));
            const auto startY = std::floor(yFor(toDb(power)));
            const auto gap = last - first > 2 ? 1 : 0;
            if (startY < bottom && last > first) {
                const qreal barW = last - first - gap;
                painter.fillRect(inverse.mapRect(QRectF(first, startY, barW, bottom - startY)), barFill);
                painter.fillRect(inverse.mapRect(QRectF(first, startY, barW, qMin<qreal>(2.0, bottom - startY))), crestColor);
            }
        }
    } else {
        constexpr std::array frequencies = {20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000};
        for (const auto frequency : frequencies)
            tick(frequency, frequencyLabel(frequency, true));
        const auto columns = int(right - left);
        for (int column = 0; column < columns && !spectrum_.power.isEmpty(); ++column) {
            const auto lowHz = lower * std::pow(ratio, double(column) / columns);
            const auto highHz = lower * std::pow(ratio, double(column + 1) / columns);
            const auto power = spectrum_.peakPower(lowHz, highHz);
            const auto startY = std::floor(yFor(toDb(power)));
            if (startY < bottom) {
                painter.fillRect(inverse.mapRect(QRectF(left + column, startY, 1, bottom - startY)), barFill);
                painter.fillRect(inverse.mapRect(QRectF(left + column, startY, 1, qMin<qreal>(2.0, bottom - startY))), crestColor);
            }
        }
    }
}

void SpectrumView::mouseMoveEvent(QMouseEvent *event)
{
    const auto bounds = plot();
    if (!bounds.contains(event->position()) || spectrum_.power.isEmpty()) {
        QToolTip::hideText();
        return;
    }
    const auto lower = musical_ ? lowerNoteBoundary(lowNote) : 20.0;
    const auto fraction = (event->position().x() - bounds.left()) / bounds.width();
    const auto hz = lower * std::pow(upperFrequency() / lower, fraction);
    auto label = frequencyLabel(hz, false);
    if (musical_) {
        const auto note = qBound(lowNote, qRound(69 + 12 * std::log2(hz / 440)), highNote);
        label = noteName(note) + QStringLiteral(" · ") + frequencyLabel(noteFrequency(note), false);
    }
    QToolTip::showText(event->globalPosition().toPoint(), label, this);
}

} // namespace somium
