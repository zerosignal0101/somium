#include "ui/channelmeter.h"

#include <QLinearGradient>
#include <QPainter>
#include <QTimer>

#include <algorithm>
#include <cmath>

namespace somium {
namespace {

constexpr qreal minimumDb = -60;
constexpr qreal maximumDb = 0;
constexpr qreal margin = 3;
constexpr qreal gap = 2;
constexpr qreal minimumBarWidth = 5;
constexpr float decayStep = 0.012f;

qreal levelFraction(float peak)
{
    if (!(peak > 0) || !std::isfinite(peak))
        return 0;
    const qreal decibels = 20 * std::log10(qMax(peak, 1e-6f));
    return qBound(0.0, (decibels - minimumDb) / (maximumDb - minimumDb), 1.0);
}

} // namespace

ChannelMeter::ChannelMeter(QWidget *parent)
    : QWidget(parent)
{
    setAccessibleName(tr("Channel levels"));
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    setMinimumHeight(112);
    decay_ = new QTimer(this);
    decay_->setInterval(40);
    connect(decay_, &QTimer::timeout, this, [this] {
        bool active = false;
        for (qsizetype channel = 0; channel < levels_.size(); ++channel) {
            if (peaks_[channel] > levels_[channel])
                peaks_[channel] = qMax(levels_[channel], peaks_[channel] - decayStep);
            if (levels_[channel] > 0) {
                levels_[channel] = qMax(0.0f, levels_[channel] - decayStep);
                active = true;
            }
            if (peaks_[channel] > 0)
                active = true;
        }
        update();
        if (!active)
            decay_->stop();
    });
}

void ChannelMeter::setChannels(int channels)
{
    channels_ = qBound(1, channels, 32);
    levels_ = QList<float>(channels_, 0.0f);
    peaks_ = QList<float>(channels_, 0.0f);
    updateGeometry();
    update();
}

void ChannelMeter::setLevels(const QList<float> &levels)
{
    if (levels.size() != channels_)
        setChannels(static_cast<int>(levels.size()));
    for (qsizetype channel = 0; channel < levels_.size() && channel < levels.size(); ++channel) {
        levels_[channel] = qMax(0.0f, levels.at(channel));
        peaks_[channel] = qMax(peaks_[channel], levels_[channel]);
    }
    if (!decay_->isActive())
        decay_->start();
    update();
}

void ChannelMeter::reset()
{
    std::fill(levels_.begin(), levels_.end(), 0.0f);
    std::fill(peaks_.begin(), peaks_.end(), 0.0f);
    decay_->stop();
    update();
}

QSize ChannelMeter::sizeHint() const
{
    const qreal bars = channels_ * minimumBarWidth + (channels_ - 1) * gap;
    return {static_cast<int>(std::ceil(bars + 2 * margin)), 112};
}

void ChannelMeter::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.fillRect(rect(), palette().base());
    if (levels_.isEmpty())
        return;

    const qreal available = width() - 2 * margin - gap * (channels_ - 1);
    const qreal barWidth = qMax(1.0, available / channels_);
    const qreal bottom = height() - margin;
    const qreal fullHeight = bottom - margin;
    if (fullHeight <= 0)
        return;

    QLinearGradient gradient(0, bottom, 0, margin);
    gradient.setColorAt(0.0, QColor(46, 189, 112));
    gradient.setColorAt(0.72, QColor(232, 196, 45));
    gradient.setColorAt(0.92, QColor(224, 74, 55));
    gradient.setColorAt(1.0, QColor(224, 74, 55));

    for (int channel = 0; channel < channels_; ++channel) {
        const QRectF trough(margin + channel * (barWidth + gap), margin, barWidth, fullHeight);
        painter.fillRect(trough, palette().mid());
        const qreal level = levelFraction(levels_.value(channel));
        if (level > 0)
            painter.fillRect(QRectF(trough.left(), bottom - fullHeight * level, barWidth, fullHeight * level), gradient);
        const qreal peak = levelFraction(peaks_.value(channel));
        if (peak > 0)
            painter.fillRect(QRectF(trough.left(), bottom - fullHeight * peak, barWidth, 2), palette().text());
    }
}

} // namespace somium
