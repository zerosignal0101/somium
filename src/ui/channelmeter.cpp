#include "ui/channelmeter.h"

#include <QMouseEvent>
#include <QPainter>
#include <QTimer>

#include <algorithm>
#include <cmath>

namespace somium {
namespace {

constexpr qreal minimumDb = -60.0;
constexpr qreal maximumDb = 0.0;
constexpr qreal margin = 4.0;
constexpr qreal clipCapHeight = 4.0;
constexpr qreal clipCapGap = 2.0;
constexpr qreal gap = 2.0;
constexpr qreal minimumBarWidth = 6.0;
constexpr float decayStep = 0.014f;

qreal dbFraction(qreal decibels)
{
    return qBound(0.0, (decibels - minimumDb) / (maximumDb - minimumDb), 1.0);
}

qreal levelFraction(float peak)
{
    if (!(peak > 0.0f) || !std::isfinite(peak))
        return 0.0;
    const qreal decibels = 20.0 * std::log10(qMax(peak, 1e-6f));
    return dbFraction(decibels);
}

} // namespace

ChannelMeter::ChannelMeter(QWidget *parent)
    : QWidget(parent)
{
    setAccessibleName(tr("Channel levels"));
    setToolTip(tr("Peak channel meter · Click to reset peak hold and clip indicator"));
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    setMinimumHeight(112);
    decay_ = new QTimer(this);
    decay_->setInterval(40);
    connect(decay_, &QTimer::timeout, this, [this] {
        bool active = false;
        for (qsizetype channel = 0; channel < levels_.size(); ++channel) {
            if (peaks_[channel] > levels_[channel])
                peaks_[channel] = qMax(levels_[channel], peaks_[channel] - decayStep);
            if (levels_[channel] > 0.0f) {
                levels_[channel] = qMax(0.0f, levels_[channel] - decayStep);
                active = true;
            }
            if (peaks_[channel] > 0.0f)
                active = true;
        }
        update();
        if (!active)
            decay_->stop();
    });
}

void ChannelMeter::setTheme(const ThemeTokens &tokens)
{
    theme_ = tokens;
    update();
}

void ChannelMeter::setChannels(int channels)
{
    channels_ = qBound(1, channels, 32);
    levels_ = QList<float>(channels_, 0.0f);
    peaks_ = QList<float>(channels_, 0.0f);
    clipped_ = QList<bool>(channels_, false);
    if (anyClipped_) {
        anyClipped_ = false;
        emit clipStateChanged(false);
    }
    updateGeometry();
    update();
}

void ChannelMeter::setLevels(const QList<float> &levels)
{
    if (levels.size() != channels_)
        setChannels(static_cast<int>(levels.size()));
    bool newlyClipped = anyClipped_;
    for (qsizetype channel = 0; channel < levels_.size() && channel < levels.size(); ++channel) {
        levels_[channel] = qMax(0.0f, levels.at(channel));
        peaks_[channel] = qMax(peaks_[channel], levels_[channel]);
        if (levels_[channel] >= 1.0f) {
            clipped_[channel] = true;
            newlyClipped = true;
        }
    }
    if (newlyClipped != anyClipped_) {
        anyClipped_ = newlyClipped;
        emit clipStateChanged(anyClipped_);
    }
    if (motionReduced_) {
        // The held peak is the current level, so the bar snaps back as soon as
        // the sound falls instead of gliding down over a few hundred frames.
        std::copy(levels_.cbegin(), levels_.cend(), peaks_.begin());
        decay_->stop();
    } else if (!decay_->isActive()) {
        decay_->start();
    }
    update();
}

void ChannelMeter::setMotionReduced(bool reduced)
{
    if (motionReduced_ == reduced)
        return;
    motionReduced_ = reduced;
    if (reduced) {
        std::copy(levels_.cbegin(), levels_.cend(), peaks_.begin());
        decay_->stop();
    }
    update();
}

void ChannelMeter::reset()
{
    std::fill(levels_.begin(), levels_.end(), 0.0f);
    std::fill(peaks_.begin(), peaks_.end(), 0.0f);
    std::fill(clipped_.begin(), clipped_.end(), false);
    decay_->stop();
    if (anyClipped_) {
        anyClipped_ = false;
        emit clipStateChanged(false);
    }
    update();
}

void ChannelMeter::resetClip()
{
    std::fill(peaks_.begin(), peaks_.end(), 0.0f);
    std::fill(clipped_.begin(), clipped_.end(), false);
    if (anyClipped_) {
        anyClipped_ = false;
        emit clipStateChanged(false);
    }
    update();
}

bool ChannelMeter::clipped() const
{
    return anyClipped_;
}

QSize ChannelMeter::sizeHint() const
{
    const qreal bars = channels_ * minimumBarWidth + (channels_ - 1) * gap;
    return {qMax(28, static_cast<int>(std::ceil(bars + 2 * margin + 1))), 112};
}

void ChannelMeter::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        resetClip();
        emit resetRequested();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void ChannelMeter::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    const QColor canvas = theme_ ? theme_->bgCanvas : palette().base().color();
    const QColor border = theme_ ? theme_->borderStrong : palette().mid().color();
    const QColor troughColor = theme_ ? (theme_->dark ? QColor(0x18, 0x1C, 0x24) : QColor(0xDC, 0xE2, 0xEB))
                                      : palette().mid().color();
    const QColor lowColor = theme_ ? theme_->meterLow : QColor(0x2C, 0xC9, 0xA8);
    const QColor midColor = theme_ ? theme_->meterMid : QColor(0x4D, 0xA3, 0xFF);
    const QColor highColor = theme_ ? theme_->meterHigh : QColor(0xE5, 0xA9, 0x3B);
    const QColor clipColor = theme_ ? theme_->meterClip : QColor(0xE5, 0x48, 0x4D);
    const QColor peakColor = theme_ ? theme_->wavePlayhead : palette().text().color();

    painter.fillRect(rect(), canvas);

    const auto toDevice = painter.deviceTransform();
    const auto fromDevice = toDevice.inverted();
    const auto bounds = toDevice.mapRect(QRectF(rect()));
    // Crisp 1 physical-pixel left border separating meter from waveform
    painter.fillRect(fromDevice.mapRect(QRectF(bounds.left(), bounds.top(), 1, bounds.height())), border);

    if (levels_.isEmpty())
        return;

    const qreal leftStart = margin + 1.0;
    const qreal available = width() - leftStart - margin - gap * (channels_ - 1);
    const qreal barWidth = qMax(1.0, available / channels_);
    const qreal clipTop = margin;
    const qreal barTop = clipTop + clipCapHeight + clipCapGap;
    const qreal bottom = height() - margin;
    const qreal fullHeight = bottom - barTop;
    if (fullHeight <= 0)
        return;

    const qreal fLow = dbFraction(-18.0);  // -60 .. -18 dB
    const qreal fMid = dbFraction(-3.0);   // -18 .. -3 dB

    const auto drawBand = [&](qreal x, qreal w, qreal level, qreal bandStart, qreal bandEnd, const QColor &color) {
        if (level <= bandStart)
            return;
        const qreal clampedTop = qMin(level, bandEnd);
        const qreal yBottom = bottom - fullHeight * bandStart;
        const qreal yTop = bottom - fullHeight * clampedTop;
        const qreal h = yBottom - yTop;
        if (h > 0.0)
            painter.fillRect(QRectF(x, yTop, w, h), color);
    };

    for (int channel = 0; channel < channels_; ++channel) {
        const qreal x = leftStart + channel * (barWidth + gap);
        // Clip latch cap at top of each channel
        painter.fillRect(QRectF(x, clipTop, barWidth, clipCapHeight),
                         clipped_.value(channel) ? clipColor : troughColor);
        // Flat trough
        painter.fillRect(QRectF(x, barTop, barWidth, fullHeight), troughColor);

        const qreal level = levelFraction(levels_.value(channel));
        if (level > 0.0) {
            drawBand(x, barWidth, level, 0.0, fLow, lowColor);
            drawBand(x, barWidth, level, fLow, fMid, midColor);
            drawBand(x, barWidth, level, fMid, 1.0, highColor);
        }

        const qreal peak = levelFraction(peaks_.value(channel));
        if (peak > 0.0) {
            const qreal yPeak = qBound(barTop, bottom - fullHeight * peak, bottom - 2.0);
            painter.fillRect(QRectF(x, yPeak, barWidth, 2.0),
                             clipped_.value(channel) ? clipColor : peakColor);
        }
    }
}

} // namespace somium
