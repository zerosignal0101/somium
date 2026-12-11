#include "ui/waveformview.h"

#include "ui/metrics.h"

#include <QApplication>
#include <QFontMetricsF>
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace somium {
namespace {

QString clockText(double seconds, bool tenths)
{
    const qint64 totalMs = std::llround(seconds * 1000.0);
    const qint64 hours = totalMs / 3600000;
    const qint64 minutes = (totalMs / 60000) % 60;
    const qint64 secs = (totalMs / 1000) % 60;
    QString text = hours > 0
        ? QStringLiteral("%1:%2:%3").arg(hours).arg(minutes, 2, 10, QLatin1Char('0')).arg(secs, 2, 10, QLatin1Char('0'))
        : QStringLiteral("%1:%2").arg(minutes).arg(secs, 2, 10, QLatin1Char('0'));
    if (tenths)
        text += QStringLiteral(".%1").arg((totalMs % 1000) / 100);
    return text;
}

qint64 roundedFrame(double fraction, qint64 frames)
{
    if (fraction <= 0)
        return 0;
    if (fraction >= 1)
        return frames;
    const auto rounded = std::round(fraction * static_cast<long double>(frames));
    return rounded >= frames ? frames : static_cast<qint64>(rounded);
}

FrameRange between(qint64 first, qint64 second)
{
    return {qMin(first, second), qMax(first, second)};
}

} // namespace

WaveformView::WaveformView(QWidget *parent)
    : QWidget(parent)
{
    setMinimumHeight(minimumCanvasHeight());
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAccessibleName(tr("Waveform"));
    // Seeking is a playback action: take keyboard focus away from search,
    // path, and gain fields so transport shortcuts apply afterwards.
    setFocusPolicy(Qt::ClickFocus);
    setMouseTracking(true);
}

void WaveformView::setTheme(const ThemeTokens &tokens)
{
    theme_ = tokens;
    update();
}

void WaveformView::setPeaks(WaveformPeaks peaks)
{
    const int previousLanes = laneCount();
    peaks_ = std::move(peaks);
    // An empty result is a placeholder for the file that is still loading, so
    // it must not shrink the canvas: keep the channel count that was last known
    // and let the next real result correct it.
    if (peaks_.channels > 0)
        channels_ = peaks_.channels;
    if (peaks_.frames.valid())
        setTimeline(peaks_.sampleRate, peaks_.frames.end);
    update();
    if (laneCount() != previousLanes)
        emit preferredHeightChanged();
}

void WaveformView::setDetailPeaks(WaveformPeaks peaks)
{
    if (peaks.bins == 0 || peaks.frames == view_) {
        detail_ = std::move(peaks);
        update();
    }
}

FrameRange WaveformView::detailRange() const
{
    if (view_.valid() && view_.length() <= qint64(sampleRate_) * 8 && view_.length() < frames_ / 2)
        return view_;
    return {};
}

QList<FrameRange> WaveformView::sliceRanges() const
{
    if (slices_.isEmpty())
        return {};
    QList<FrameRange> ranges;
    ranges.reserve(slices_.size() + 1);
    qint64 first = 0;
    for (const auto point : slices_) {
        ranges.append({first, point});
        first = point;
    }
    ranges.append({first, frames_});
    return ranges;
}

void WaveformView::setTimeline(int sampleRate, qint64 frames)
{
    if (sampleRate <= 0 || frames <= 0 || (sampleRate_ == sampleRate && frames_ == frames))
        return;
    const auto previous = frames_;
    frames_ = frames;
    sampleRate_ = sampleRate;
    if (selection_.valid() && selection_.end > frames_) {
        auto corrected = FrameRange{selection_.first, frames_};
        selection_ = corrected.valid() ? corrected : FrameRange{};
        emit selectionChanged(selection_);
    }
    if (slices_.removeIf([this](qint64 slice) { return slice >= frames_; }) > 0)
        emit slicesChanged();
    if (!view_.valid() || view_ == FrameRange{0, previous}) {
        changeView({0, frames_});
    } else {
        const auto length = qMin(view_.length(), frames_);
        const auto first = qMin(view_.first, frames_ - length);
        changeView({first, first + length});
    }
}

void WaveformView::resetTimeline()
{
    ++editRevision_;
    // The lane count deliberately outlives the peaks: while the next file is
    // loading the canvas must keep the height the user's lane preference asks
    // for, not collapse to one lane and snap back when the peaks land.
    peaks_ = {};
    detail_ = {};
    selectionHistory_.clear();
    selection_ = {};
    dragSelection_ = {};
    loopFrames_ = {};
    regionStart_ = regionEnd_ = -1;
    slices_.clear();
    frames_ = 0;
    sampleRate_ = 0;
    verticalZoom_ = 1;
    gesture_ = Gesture::None;
    lastPlayheadColumn_ = -1;
    changeView({});
    emit selectionChanged({});
    emit slicesChanged();
    update();
}

void WaveformView::setPosition(qint64 position, qint64 duration)
{
    if (position == position_ && duration == duration_)
        return;
    position_ = position;
    duration_ = duration;
    if (!isVisible())
        return;
    int column = -1;
    if (view_.valid() && frames_ > 0 && sampleRate_ > 0 && width() > 0) {
        const auto frame = qMin<qint64>(frames_, qint64(std::llround(position * sampleRate_ / 1000.0)));
        // Match the column to the device grid the playhead is painted on: one
        // logical pixel can be two device pixels wide, and quantising to the
        // coarser grid halves the update rate on high-DPI screens.
        const int columns = qMax(1, qRound(width() * devicePixelRatioF()));
        column = int(std::floor((double(frame - view_.first) / view_.length()) * (columns - 1)));
    }
    if (column >= 0 && column == lastPlayheadColumn_ && duration == lastPlayheadDuration_)
        return;
    const int previous = lastPlayheadColumn_;
    lastPlayheadColumn_ = column;
    lastPlayheadDuration_ = duration;
    if (column < 0) {
        update();
        return;
    }
    // The mask fills everything left of the playhead, so when the cursor moves
    // the whole span between the old and new position changes, not just the
    // two lines. Repaint that span (a few pixels while playing, the full jump
    // on a seek) instead of the old full-waveform repaint every tick.
    const qreal scale = devicePixelRatioF();
    const auto toLogical = [scale](int deviceColumn) { return int(std::floor(deviceColumn / scale)); };
    const auto repaintSpan = [this](int first, int last) {
        first = qMax(0, first);
        last = qMin(width() - 1, last);
        if (last >= first)
            update(QRect(first, 0, last - first + 1, height()));
    };
    if (previous >= 0)
        repaintSpan(toLogical(qMin(previous, column)) - 4, toLogical(qMax(previous, column)) + 4);
    else
        repaintSpan(toLogical(column) - 4, toLogical(column) + 4);
}

void WaveformView::setSeparateChannels(bool enabled)
{
    const int previousLanes = laneCount();
    separate_ = enabled;
    update();
    if (laneCount() != previousLanes)
        emit preferredHeightChanged();
}

void WaveformView::setChannelCount(int channels)
{
    const int clamped = qMax(0, channels);
    if (clamped == channels_)
        return;
    const int previousLanes = laneCount();
    channels_ = clamped;
    update();
    if (laneCount() != previousLanes)
        emit preferredHeightChanged();
}

void WaveformView::setLaneHeight(int height)
{
    const int clamped = qBound(minLaneHeight, height, maxLaneHeight);
    if (clamped == laneHeight_)
        return;
    laneHeight_ = clamped;
    emit preferredHeightChanged();
}

int WaveformView::laneCount() const
{
    return separate_ && channels_ > 1 ? channels_ : 1;
}

int WaveformView::rulerHeight() const
{
    // The label row is drawn two points below the widget font. Measure that
    // font instead of keeping the 18 px band the default size happened to fit,
    // so a 64 pt interface still shows whole digits instead of clipping them.
    auto label = font();
    if (label.pointSizeF() > 0)
        label.setPointSizeF(qMax(6.0, label.pointSizeF() - 2.0));
    else if (label.pixelSize() > 0)
        label.setPixelSize(qMax(9, label.pixelSize() - 2));
    return qMax(minRulerHeight, qCeil(QFontMetricsF(label).height()) + 2);
}

int WaveformView::minimumCanvasHeight() const
{
    return qMax(minCanvasHeight, rulerHeight() + minLaneHeight);
}

int WaveformView::preferredHeight() const
{
    return rulerHeight() + laneCount() * laneHeight_;
}

void WaveformView::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange) {
        setMinimumHeight(minimumCanvasHeight());
        updateGeometry();
        emit preferredHeightChanged();
        update();
    }
}

void WaveformView::setSnap(WaveformSnap mode)
{
    snap_ = mode;
    ++editRevision_;
}

void WaveformView::setLoopRegion(qint64 start, qint64 end)
{
    loopFrames_ = {};
    regionStart_ = start;
    regionEnd_ = start < 0 ? -1 : end;
    update();
}

void WaveformView::setLoopFrames(FrameRange range)
{
    regionStart_ = regionEnd_ = -1;
    loopFrames_ = range;
    update();
}

void WaveformView::setMarkers(QList<AudioMarker> markers)
{
    markers_ = std::move(markers);
    update();
}

void WaveformView::jumpToMarker(bool forward)
{
    if (forward) {
        const auto item = std::upper_bound(markers_.cbegin(), markers_.cend(), position_,
            [](qint64 position, const AudioMarker &marker) { return position < marker.positionMs; });
        if (item != markers_.cend() && item->positionMs <= duration_)
            emit seekRequested(item->positionMs);
    } else {
        const auto item = std::lower_bound(markers_.cbegin(), markers_.cend(), position_,
            [](const AudioMarker &marker, qint64 position) { return marker.positionMs < position; });
        if (item != markers_.cbegin() && std::prev(item)->positionMs <= duration_)
            emit seekRequested(std::prev(item)->positionMs);
    }
}

void WaveformView::changeView(FrameRange range)
{
    if (range == view_)
        return;
    view_ = range;
    detail_ = {};
    lastPlayheadColumn_ = -1;
    update();
    emit viewChanged(view_);
}

void WaveformView::commitSelection(FrameRange range)
{
    ++editRevision_;
    if (range == selection_)
        return;
    constexpr int historyLimit = 32;
    if (selectionHistory_.size() == historyLimit)
        selectionHistory_.removeFirst();
    selectionHistory_.append(selection_);
    selection_ = range;
    emit selectionChanged(selection_);
    update();
}

void WaveformView::clearSelection()
{
    commitSelection({});
}

void WaveformView::restoreSelection()
{
    ++editRevision_;
    if (selectionHistory_.isEmpty())
        return;
    selection_ = selectionHistory_.takeLast();
    selection_.end = qMin(selection_.end, frames_);
    if (!selection_.valid())
        selection_ = {};
    emit selectionChanged(selection_);
    update();
}

void WaveformView::clearSlices()
{
    ++editRevision_;
    if (slices_.isEmpty())
        return;
    slices_.clear();
    emit slicesChanged();
    update();
}

void WaveformView::applySnappedPoints(quint64 revision, const QList<qint64> &original, const QList<qint64> &snapped)
{
    if (revision != editRevision_ || original == snapped || original.size() != snapped.size())
        return;
    if (snapped.size() == 2) {
        const FrameRange range{snapped.constFirst(), snapped.constLast()};
        if (!range.valid() || range.end > frames_ || selection_ != FrameRange{original.constFirst(), original.constLast()})
            return;
        selection_ = range;
        emit selectionChanged(selection_);
    } else if (snapped.size() == 1) {
        const auto point = snapped.constFirst();
        if (point <= 0 || point >= frames_ || !slices_.removeOne(original.constFirst()))
            return;
        const auto item = std::lower_bound(slices_.cbegin(), slices_.cend(), point);
        if (item == slices_.cend() || *item != point)
            slices_.insert(std::distance(slices_.cbegin(), item), point);
        emit slicesChanged();
    }
    update();
}

void WaveformView::resetZoom()
{
    verticalZoom_ = 1;
    changeView({0, frames_});
    update();
}

qint64 WaveformView::frameAt(qreal x) const
{
    return view_.first + roundedFrame(x / qMax(1, width()), view_.length());
}

double WaveformView::timeAt(qreal x) const
{
    if (sampleRate_ > 0)
        return double(frameAt(x)) / sampleRate_;
    return qBound(0.0, x / qMax(1, width()), 1.0) * (duration_ / 1000.0);
}

QRectF WaveformView::selectionHandle() const
{
    if (!selection_.valid() || !view_.valid() || selection_.end <= view_.first || selection_.end > view_.end)
        return {};
    constexpr qreal size = 14;
    const auto edge = width() * double(selection_.end - view_.first) / view_.length();
    return {qBound(0.0, edge - size, width() - size), height() - size, size, size};
}

QRectF WaveformView::selectionHitRect() const
{
    const auto handle = selectionHandle();
    if (handle.isEmpty())
        return handle;
    // The grip stays a 14 px mark so it does not cover the sound, but the
    // pointer gets a target of at least 28 px (larger with the interface font,
    // capped so it cannot swallow the canvas) reaching up and to the left,
    // where the waveform has room to spare.
    const qreal reach = qMin<qreal>(56.0, metrics::scaled(28, font()));
    return QRectF(handle.left() - (reach - handle.width()), handle.top() - (reach - handle.height()),
                  reach, reach);
}

bool WaveformView::takeClipDrag(quint64 request)
{
    if (gesture_ != Gesture::ClipDrag || !clipDragRequested_ || request != clipDragRequest_)
        return false;
    gesture_ = Gesture::None;
    return true;
}

void WaveformView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::RightButton && event->modifiers() == Qt::ShiftModifier) {
        clearSelection();
        event->accept();
        return;
    }
    if (view_.valid() && event->position().y() >= rulerHeight()) {
        if (event->button() == Qt::LeftButton && event->modifiers() == Qt::ShiftModifier) {
            ++editRevision_;
            anchor_ = frameAt(event->position().x());
            dragSelection_ = {};
            gesture_ = Gesture::Selection;
            event->accept();
            return;
        }
        if (event->button() == Qt::LeftButton && event->modifiers() == Qt::AltModifier) {
            const auto frame = frameAt(event->position().x());
            const auto item = std::lower_bound(slices_.cbegin(), slices_.cend(), frame);
            if (frame > 0 && frame < frames_ && (item == slices_.cend() || *item != frame)) {
                ++editRevision_;
                slices_.insert(std::distance(slices_.cbegin(), item), frame);
                emit slicesChanged();
                if (snap_ != WaveformSnap::Off)
                    emit snapRequested(editRevision_, {frame}, snap_);
                update();
            }
            event->accept();
            return;
        }
        if (event->button() == Qt::MiddleButton && event->modifiers() == Qt::NoModifier) {
            initialVerticalZoom_ = verticalZoom_;
            dragY_ = event->position().y();
            gesture_ = Gesture::VerticalZoom;
            event->accept();
            return;
        }
    }
    if (event->button() == Qt::LeftButton && event->modifiers() == Qt::NoModifier && (duration_ > 0 || view_.valid())) {
        if (selectionHitRect().contains(event->position())) {
            gesture_ = Gesture::ClipDrag;
            clipDragStart_ = event->position();
            clipDragRequested_ = false;
            event->accept();
            return;
        }
        emit seekRequested(qBound<qint64>(0, qRound64(timeAt(event->position().x()) * 1000), duration_));
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void WaveformView::mouseMoveEvent(QMouseEvent *event)
{
    if (event->position().x() != hoverX_) {
        hoverX_ = event->position().x();
        update();
    }
    if (gesture_ == Gesture::ClipDrag) {
        setCursor(Qt::ClosedHandCursor);
        if (!clipDragRequested_ && (event->position() - clipDragStart_).manhattanLength() >= QApplication::startDragDistance()) {
            clipDragRequested_ = true;
            emit clipDragRequested(++clipDragRequest_, selection_);
        }
        event->accept();
        return;
    }
    if (gesture_ == Gesture::Selection) {
        setCursor(Qt::IBeamCursor);
        dragSelection_ = between(anchor_, frameAt(event->position().x()));
        update();
        event->accept();
        return;
    }
    if (gesture_ == Gesture::VerticalZoom) {
        setCursor(Qt::SizeVerCursor);
        verticalZoom_ = qBound(1.0, initialVerticalZoom_ * std::exp2((dragY_ - event->position().y()) / 48), 64.0);
        update();
        event->accept();
        return;
    }
    if (duration_ > 0 || sampleRate_ > 0) {
        if (selectionHitRect().contains(event->position())) {
            setCursor(Qt::OpenHandCursor);
            QToolTip::showText(event->globalPosition().toPoint(), tr("Drag selection as a WAV clip"), this);
            return;
        }
        setCursor(event->position().y() >= rulerHeight() ? Qt::CrossCursor : Qt::ArrowCursor);
        const auto time = timeAt(event->position().x());
        auto text = tr("%1 s").arg(time, 0, 'f', 3);
        if (sampleRate_ > 0 && event->position().y() >= rulerHeight())
            text += u'\n' + tr("Frame %1").arg(frameAt(event->position().x()));
        if (event->position().y() < rulerHeight()) {
            const auto rangeSeconds = timeAt(width()) - timeAt(0);
            for (const auto &marker : std::as_const(markers_)) {
                if (rangeSeconds > 0 && !marker.label.isEmpty()
                    && std::abs((marker.positionMs / 1000.0 - time) * width() / rangeSeconds) <= 5) {
                    text = marker.label + u'\n' + tr("%1 s").arg(marker.positionMs / 1000.0, 0, 'f', 3);
                    break;
                }
            }
        }
        QToolTip::showText(event->globalPosition().toPoint(), text, this);
    }
}

void WaveformView::mouseReleaseEvent(QMouseEvent *event)
{
    if (gesture_ == Gesture::Selection && event->button() == Qt::LeftButton) {
        const auto range = between(anchor_, frameAt(event->position().x()));
        gesture_ = Gesture::None;
        if (range.valid()) {
            commitSelection(range);
            if (snap_ != WaveformSnap::Off)
                emit snapRequested(editRevision_, {range.first, range.end}, snap_);
        }
        update();
        event->accept();
    } else if ((gesture_ == Gesture::VerticalZoom && event->button() == Qt::MiddleButton)
               || (gesture_ == Gesture::ClipDrag && event->button() == Qt::LeftButton)) {
        const bool cancelDrag = gesture_ == Gesture::ClipDrag && clipDragRequested_;
        gesture_ = Gesture::None;
        if (cancelDrag)
            emit clipDragCanceled(clipDragRequest_);
        event->accept();
    } else {
        QWidget::mouseReleaseEvent(event);
    }
}

void WaveformView::wheelEvent(QWheelEvent *event)
{
    const double delta = event->angleDelta().y() ? event->angleDelta().y() : event->pixelDelta().y() * 3.0;
    if (!view_.valid() || delta == 0 || gesture_ != Gesture::None) {
        QWidget::wheelEvent(event);
        return;
    }
    const auto factor = std::exp2(qBound(-12.0, -delta / 240.0, 12.0));
    const auto minimum = qMin<qint64>(frames_, 8);
    const auto ideal = view_.length() * static_cast<long double>(factor);
    const auto length = ideal >= frames_ ? frames_ : qMax(minimum, static_cast<qint64>(std::round(ideal)));
    const auto fraction = qBound(0.0, event->position().x() / qMax(1, width()), 1.0);
    const auto first = qBound<qint64>(0, frameAt(event->position().x()) - roundedFrame(fraction, length), frames_ - length);
    changeView({first, first + length});
    event->accept();
}

void WaveformView::leaveEvent(QEvent *event)
{
    unsetCursor();
    if (hoverX_ >= 0) {
        hoverX_ = -1;
        update();
    }
    QWidget::leaveEvent(event);
}

void WaveformView::paintEvent(QPaintEvent *event)
{
    QPainter painter(this);
    const QColor canvasColor = theme_ ? theme_->bgCanvas : palette().base().color();
    const QColor gridColor = theme_ ? theme_->waveGrid : palette().mid().color();
    const QColor peakColor = theme_ ? theme_->wavePeak : palette().color(QPalette::Accent);
    const QColor rmsColor = theme_ ? theme_->waveRms : peakColor.lighter(120);
    const QColor playheadColor = theme_ ? theme_->wavePlayhead : palette().text().color();
    const QColor markerColor = theme_ ? theme_->waveMarker : [&] {
        auto c = palette().highlight().color();
        c.setAlpha(145);
        return c;
    }();
    const QColor sliceColor = theme_ ? theme_->waveSlice : palette().linkVisited().color();
    const QColor selectionFill = theme_ ? theme_->waveSelectionFill : [&] {
        auto c = palette().highlight().color();
        c.setAlpha(75);
        return c;
    }();
    const QColor selectionEdge = theme_ ? theme_->waveSelectionEdge : palette().highlight().color();
    const QColor handleColor = theme_ ? theme_->waveDragHandle : palette().highlight().color();
    const QColor labelColor = theme_ ? theme_->textMuted : [&] {
        auto c = palette().text().color();
        c.setAlpha(175);
        return c;
    }();

    painter.fillRect(rect(), canvasColor);
    const auto rulerBand = rulerHeight();

    const auto toDevice = painter.deviceTransform();
    const auto fromDevice = toDevice.inverted();
    const auto bounds = toDevice.mapRect(QRectF(rect()));
    const auto horizontal = [&](qreal position, const QBrush &brush) {
        const qreal top = std::floor(toDevice.map(QPointF(0, position)).y());
        painter.fillRect(fromDevice.mapRect(QRectF(bounds.left(), top, bounds.width(), 1)), brush);
    };

    horizontal(rulerBand, gridColor);
    const int lanes = laneCount();
    const auto laneHeight = (height() - rulerBand) / qMax(1, lanes);
    for (int lane = 0; lane < lanes; ++lane)
        horizontal(rulerBand + laneHeight * (lane + 0.5), gridColor);

    const auto plot = toDevice.mapRect(QRectF(0, rulerBand, width(), height() - rulerBand));
    const int columns = qMax(1, qRound(plot.width()));
    const auto renderRange = view_.valid() ? view_ : FrameRange{0, qMax<qint64>(1, duration_)};
    const auto frameFraction = [&](qint64 frame) {
        return double(frame - renderRange.first) / renderRange.length();
    };
    const auto frameAtTime = [&](qint64 milliseconds) {
        if (sampleRate_ <= 0)
            return milliseconds;
        const auto frame = (milliseconds / 1000.0L) * sampleRate_;
        return frame >= frames_ ? frames_ : static_cast<qint64>(std::round(frame));
    };
    const auto frameX = [&](qint64 frame) {
        return std::floor(plot.left() + (columns - 1) * frameFraction(frame));
    };

    // The ruler grid shares the annotation grid, so every label sits on its mark.
    const double visibleSeconds = sampleRate_ > 0
        ? double(renderRange.length()) / sampleRate_
        : double(renderRange.length()) / 1000.0;
    const double startSeconds = sampleRate_ > 0 ? double(renderRange.first) / sampleRate_ : 0;
    double labelStep = 0;
    if ((duration_ > 0 || view_.valid()) && visibleSeconds > 0) {
        static constexpr double steps[] = {0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600,
                                           900, 1800, 3600, 7200, 14400, 43200, 86400};
        const double target = visibleSeconds * 88.0 / qMax(1, width());
        labelStep = steps[sizeof(steps) / sizeof(steps[0]) - 1];
        for (double candidate : steps) {
            if (candidate >= target) {
                labelStep = candidate;
                break;
            }
        }
    }
    if (labelStep > 0) {
        const double minorStep = labelStep / 5;
        const int firstTick = int(std::floor(startSeconds / minorStep));
        const int lastTick = int(std::ceil((startSeconds + visibleSeconds) / minorStep));
        for (int index = firstTick; index <= lastTick; ++index) {
            const double seconds = index * minorStep;
            if (seconds < startSeconds - 1e-9 || seconds > startSeconds + visibleSeconds + 1e-9)
                continue;
            const auto left = frameX(frameAtTime(qint64(std::llround(seconds * 1000.0))));
            const auto top = std::floor(toDevice.map(QPointF(0, index % 5 == 0 ? rulerBand / 3.0 : rulerBand * 2.0 / 3.0)).y());
            const auto bottom = std::floor(toDevice.map(QPointF(0, rulerBand)).y());
            painter.fillRect(fromDevice.mapRect(QRectF(left, top, 1, bottom - top)), gridColor);
        }
    } else {
        for (int tick = 0; tick <= 20; ++tick) {
            const qreal left = std::floor(bounds.left() + (bounds.width() - 1) * tick / 20);
            const qreal top = std::floor(toDevice.map(QPointF(0, tick % 5 == 0 ? rulerBand / 3.0 : rulerBand * 2.0 / 3.0)).y());
            const qreal bottom = std::floor(toDevice.map(QPointF(0, rulerBand)).y());
            painter.fillRect(fromDevice.mapRect(QRectF(left, top, 1, bottom - top)), gridColor);
        }
    }

    // A −6 dBFS guide (half scale) gives the drawn amplitude a reference.
    constexpr double referenceAmplitude = 0.5;
    if (duration_ > 0 || view_.valid()) {
        QPen guidePen(gridColor);
        guidePen.setStyle(Qt::DashLine);
        guidePen.setCosmetic(true);
        painter.setPen(guidePen);
        for (int lane = 0; lane < lanes; ++lane) {
            const auto center = rulerBand + laneHeight * (lane + 0.5);
            for (double polarity : {-1.0, 1.0}) {
                const auto y = center + polarity * referenceAmplitude * laneHeight * 0.48;
                painter.drawLine(QPointF(0, y), QPointF(width(), y));
            }
        }
    }

    const auto shadeRange = [&](FrameRange region, const QColor &shade, const QColor &edge = {}) {
        const auto first = qMax(region.first, renderRange.first);
        const auto end = qMin(region.end, renderRange.end);
        if (end <= first)
            return;
        const auto left = std::floor(plot.left() + plot.width() * frameFraction(first));
        const auto right = qMin(plot.right(), std::ceil(plot.left() + plot.width() * frameFraction(end)));
        painter.fillRect(fromDevice.mapRect(QRectF(left, plot.top(), right - left, plot.height())), shade);
        if (edge.isValid()) {
            if (region.first >= renderRange.first && region.first <= renderRange.end)
                painter.fillRect(fromDevice.mapRect(QRectF(left, plot.top(), 1, plot.height())), edge);
            if (region.end >= renderRange.first && region.end <= renderRange.end)
                painter.fillRect(fromDevice.mapRect(QRectF(qMax(left, right - 1), plot.top(), 1, plot.height())), edge);
        }
    };
    // A defined loop reads as a real region: a denser wash across the span
    // plus full-strength boundary lines, instead of the old hairline edges
    // that vanished against the peaks. A start point on its own already
    // draws its boundary, so setting A is visible before B arrives.
    auto loopEdge = theme_ ? theme_->accentAudio : palette().highlight().color();
    qint64 loopStartFrame = -1;
    qint64 loopEndFrame = -1;
    if (loopFrames_.valid()) {
        loopStartFrame = loopFrames_.first;
        loopEndFrame = loopFrames_.end;
    } else if (regionStart_ >= 0) {
        loopStartFrame = frameAtTime(regionStart_);
        if (regionEnd_ > regionStart_)
            loopEndFrame = frameAtTime(regionEnd_);
    }
    if (loopStartFrame >= 0 && loopEndFrame > loopStartFrame) {
        QColor loopShade = loopEdge;
        loopShade.setAlpha(theme_ && theme_->dark ? 58 : 46);
        shadeRange(FrameRange{loopStartFrame, loopEndFrame}, loopShade);
    }
    const auto &peaks = detail_.bins > 0 ? detail_ : peaks_;
    if (peaks.bins > 0) {
        const auto binsRange = peaks.frames.valid() ? peaks.frames : renderRange;
        const auto binsPerFrame = peaks.framesPerBin > 0 ? 1.0 / peaks.framesPerBin
            : double(peaks.bins) / binsRange.length();
        const auto binAt = [&](int column) {
            return (renderRange.first - binsRange.first + double(column) / columns * renderRange.length()) * binsPerFrame;
        };
        // Partial updates (the playhead strip) only need the columns inside
        // the exposed region; keep the expensive bin sweep out of the rest.
        int firstColumn = 0;
        int lastColumn = columns - 1;
        // QPainter::clipBoundingRect() reports the clip set through QPainter,
        // not the paint region QWidget hands to paintEvent, so it is empty for
        // ordinary updates and used to leave the whole sweep in place.
        const auto deviceRect = toDevice.mapRect(QRectF(event->rect()));
        if (!deviceRect.isEmpty() && deviceRect.width() < bounds.width()) {
            firstColumn = qBound(0, int(std::floor(deviceRect.left() - plot.left())) - 1, columns - 1);
            lastColumn = qBound(firstColumn, int(std::ceil(deviceRect.right() - plot.left())) + 1, columns - 1);
        }
        for (int column = firstColumn; column <= lastColumn; ++column) {
            const auto first = static_cast<int>(qBound(0.0, std::floor(binAt(column)), double(peaks.bins - 1)));
            const auto end = static_cast<int>(qBound(double(first + 1), std::ceil(binAt(column + 1)), double(peaks.bins)));
            for (int lane = 0; lane < lanes; ++lane) {
                Peak result;
                double rmsSumSq = 0.0;
                int rmsCount = 0;
                const int firstChannel = lanes > 1 ? lane : 0;
                const int lastChannel = lanes > 1 ? qMin(lane + 1, peaks.channels) : peaks.channels;
                for (int bin = first; bin < end; ++bin) {
                    for (int channel = firstChannel; channel < lastChannel; ++channel) {
                        const auto &range = peaks.ranges.at(bin * peaks.channels + channel);
                        result.low = qMin(result.low, range.low);
                        result.high = qMax(result.high, range.high);
                        if (range.rms > 0.0f) {
                            rmsSumSq += double(range.rms) * double(range.rms);
                            ++rmsCount;
                        }
                    }
                }
                if (!std::isfinite(result.low))
                    continue;
                const auto center = rulerBand + laneHeight * (lane + 0.5);
                const auto y = [&](float sample) {
                    const auto amplitude = qBound(-1.0, sample * verticalZoom_, 1.0);
                    return std::floor(toDevice.map(QPointF(0, center - amplitude * laneHeight * 0.48)).y());
                };
                const auto colX = std::floor(plot.left()) + column;
                const auto top = y(result.high);
                const auto bottomY = y(result.low);
                painter.fillRect(fromDevice.mapRect(QRectF(colX, top, 1, qMax(1.0, bottomY - top + 1))), peakColor);

                if (rmsCount > 0) {
                    const float rms = static_cast<float>(std::sqrt(rmsSumSq / rmsCount));
                    const float rmsHi = qMin(result.high, rms);
                    const float rmsLo = qMax(result.low, -rms);
                    if (rmsHi >= rmsLo) {
                        const auto rTop = y(rmsHi);
                        const auto rBottom = y(rmsLo);
                        painter.fillRect(fromDevice.mapRect(QRectF(colX, rTop, 1, qMax(1.0, rBottom - rTop + 1))), rmsColor);
                    }
                }
            }
        }
    }
    // The playhead and the mask are computed before the annotations so the
    // played/unplayed boundary stays exact, then drawn on top of them.
    const auto playbackFrame = frameAtTime(position_);
    const qreal playheadX = std::floor(plot.left() + (columns - 1) * frameFraction(playbackFrame));
    // Heard audio fades toward the canvas instead of vanishing: the waveform
    // still reads through, while the eye lands on the boundary.
    const auto playedShade = theme_ ? theme_->wavePlayedFill : [&] {
        auto color = canvasColor;
        color.setAlpha(120);
        return color;
    }();
    const auto playedEdge = qBound(plot.left(), playheadX, plot.right());
    if (playedEdge > plot.left())
        painter.fillRect(fromDevice.mapRect(QRectF(plot.left(), plot.top(), playedEdge - plot.left(), plot.height())),
                         playedShade);
    if (lanes == 1 && (duration_ > 0 || view_.valid())) {
        painter.setPen(labelColor);
        auto tagFont = font();
        tagFont.setPointSizeF(qMax(6.0, tagFont.pointSizeF() - 2.5));
        tagFont.setFeature("tnum", 1);
        painter.setFont(tagFont);
        const auto upper = rulerBand + laneHeight * 0.5 - referenceAmplitude * laneHeight * 0.48;
        const QFontMetricsF tagMetrics(tagFont);
        const auto tag = tr("−6 dB");
        const qreal tagTop = qMax<qreal>(0.0, upper - tagMetrics.height());
        painter.drawText(QRectF(4, tagTop, qCeil(tagMetrics.horizontalAdvance(tag)) + 4, tagMetrics.height()),
                         Qt::AlignLeft | Qt::AlignBottom, tag);
        painter.setFont(font());
    }
    if (duration_ > 0 || view_.valid()) {
        const auto drawMarker = [&](qint64 frame, const QColor &color, bool dashed) {
            if (frame < renderRange.first || frame > renderRange.end)
                return;
            const auto x = std::floor(plot.left() + (columns - 1) * frameFraction(frame));
            if (dashed) {
                QColor spine = color;
                spine.setAlpha(qMax(65, color.alpha() / 3));
                painter.fillRect(fromDevice.mapRect(QRectF(x, plot.top(), 1, plot.height())), spine);
                const qreal dashLen = qMax(2.0, std::round(3.0 * toDevice.m22()));
                const qreal gapLen = qMax(2.0, std::round(2.0 * toDevice.m22()));
                for (qreal yPos = plot.top(); yPos < plot.bottom(); yPos += dashLen + gapLen) {
                    const qreal h = qMin(dashLen, plot.bottom() - yPos);
                    painter.fillRect(fromDevice.mapRect(QRectF(x, yPos, 1, h)), color);
                }
            } else {
                painter.fillRect(fromDevice.mapRect(QRectF(x, plot.top(), 1, plot.height())), color);
            }
            const auto top = std::floor(toDevice.map(QPointF(0, rulerBand * 4.0 / 18.0)).y());
            const auto flagSize = std::floor(toDevice.map(QPointF(0, rulerBand * 10.0 / 18.0)).y()) - top;
            painter.fillRect(fromDevice.mapRect(QRectF(x, top, 1, plot.top() - top)), color);
            painter.fillRect(fromDevice.mapRect(QRectF(x, top, qMax(1.0, qMin(flagSize, plot.right() - x)), flagSize)), color);
        };
        for (const auto &marker : std::as_const(markers_)) {
            if (marker.positionMs <= duration_)
                drawMarker(frameAtTime(marker.positionMs), markerColor, true);
        }
        for (const auto slice : std::as_const(slices_))
            drawMarker(slice, sliceColor, false);
        const auto selection = gesture_ == Gesture::Selection ? dragSelection_ : selection_;
        if (selection.valid())
            shadeRange(selection, selectionFill, selectionEdge);
        if (gesture_ == Gesture::None && hoverX_ >= 0 && hoverX_ <= width()) {
            auto hover = selectionEdge;
            hover.setAlpha(140);
            QPen pen(hover);
            pen.setStyle(Qt::DashLine);
            pen.setCosmetic(true);
            painter.setPen(pen);
            painter.drawLine(QPointF(hoverX_, rulerBand), QPointF(hoverX_, height()));
            painter.fillRect(QRectF(hoverX_ - 3, 0, 7, 3), hover);
        }
        // The loop boundaries read as part of the region: a crisp 2px accent
        // spine and an A/B chip in the lane's top row. They are drawn ahead of
        // the playhead, so the pointer always keeps the top layer and its
        // position never hides behind a boundary.
        const auto drawLoopBoundary = [&](qint64 frame, char letter) {
            if (frame < renderRange.first || frame > renderRange.end)
                return;
            const qreal dpr = toDevice.m11();
            const qreal spineX = std::floor(plot.left() + (columns - 1) * frameFraction(frame));
            const qreal coreW = qMax(2.0, std::round(2.0 * dpr));
            painter.fillRect(fromDevice.mapRect(QRectF(spineX, plot.top(), coreW, plot.height())), loopEdge);

            // The spine is placed on the device grid, so its x has to come
            // back through the transform before the logical chip geometry is
            // laid against it; mixing the two spaces threw the letter clear of
            // its line on scaled screens.
            const qreal x = fromDevice.map(QPointF(spineX, 0)).x();
            auto badgeFont = font();
            badgeFont.setPointSizeF(qMax(6.0, badgeFont.pointSizeF() - 1.5));
            badgeFont.setBold(true);
            const QFontMetricsF metrics(badgeFont);
            const auto glyph = QString(QChar(letter));
            const QRectF ink = metrics.boundingRect(glyph);
            const qreal badgeW = qMax(13.0, ink.width() + 7.0);
            // The chip carries a letter, so it has to clear the letter's own
            // font box instead of a fixed 12 px that clipped at large sizes.
            const qreal badgeH = qMax<qreal>(12.0, qCeil(metrics.height()));
            const qreal spineWidth = coreW / dpr;
            // A sits left of its spine and B right of its, so a pair reads as
            // brackets around the region. Both keep the same shoulder from the
            // spine, with B leaning one pixel further out to balance the
            // letter's open right side.
            const qreal shoulder = 2.0;
            qreal left = letter == 'A' ? x - shoulder - badgeW : x + spineWidth + shoulder + 1.0;
            left = qBound(0.0, left, width() - badgeW);
            // The chip sits just under the ruler so it never covers the tick
            // labels, but still rides the top of the lane where the eye lands.
            const QRectF badge(left, rulerBand + 3, badgeW, badgeH);
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setPen(Qt::NoPen);
            painter.setBrush(loopEdge);
            painter.drawRoundedRect(badge, 2.5, 2.5);
            painter.restore();

            // Hinted text metrics round the origin to whole pixels, so centring
            // a single glyph on its font box still left it riding a pixel off
            // centre, and a different side for each letter. Rasterise the
            // letter once at device resolution, measure the ink it actually
            // covered, and blit that ink on the chip's centre instead.
            QImage glyphImage(qCeil(badgeW * dpr) + 8, qCeil(badgeH * dpr) + 8, QImage::Format_ARGB32_Premultiplied);
            glyphImage.fill(Qt::transparent);
            {
                QPainter glyphPainter(&glyphImage);
                glyphPainter.setRenderHint(QPainter::TextAntialiasing, true);
                glyphPainter.scale(dpr, dpr);
                glyphPainter.setFont(badgeFont);
                glyphPainter.setPen(theme_ ? theme_->bgCanvas : palette().base().color());
                glyphPainter.drawText(QRectF(0, 0, glyphImage.width() / dpr, glyphImage.height() / dpr),
                                      Qt::AlignCenter, glyph);
            }
            int minX = glyphImage.width();
            int minY = glyphImage.height();
            int maxX = -1;
            int maxY = -1;
            for (int row = 0; row < glyphImage.height(); ++row) {
                const auto *line = reinterpret_cast<const QRgb *>(glyphImage.constScanLine(row));
                for (int column = 0; column < glyphImage.width(); ++column) {
                    if (qAlpha(line[column]) <= 32)
                        continue;
                    minX = qMin(minX, column);
                    maxX = qMax(maxX, column);
                    minY = qMin(minY, row);
                    maxY = qMax(maxY, row);
                }
            }
            if (maxX >= minX && maxY >= minY) {
                const QPointF centre = toDevice.map(badge.center());
                const QPointF corner(std::round(centre.x() - (minX + maxX + 1) / 2.0),
                                     std::round(centre.y() - (minY + maxY + 1) / 2.0));
                painter.drawImage(fromDevice.mapRect(QRectF(corner, QSizeF(glyphImage.width(), glyphImage.height()))),
                                  glyphImage);
            }
        };
        if (loopStartFrame >= 0)
            drawLoopBoundary(loopStartFrame, 'A');
        if (loopEndFrame > loopStartFrame)
            drawLoopBoundary(loopEndFrame, 'B');
        if (playbackFrame >= renderRange.first && playbackFrame <= renderRange.end) {
            // A soft halo keeps the core readable over dense peaks; the core
            // itself stays crisp on the device grid.
            const qreal dpr = toDevice.m11();
            const qreal coreW = qMax(2.0, std::round(2.0 * dpr));
            const qreal haloW = qMax(coreW + 2.0, std::round(5.0 * dpr));
            QColor halo = playheadColor;
            halo.setAlpha(70);
            painter.fillRect(fromDevice.mapRect(QRectF(playheadX - (haloW - coreW) / 2.0, plot.top(), haloW,
                                                       plot.height())), halo);
            painter.fillRect(fromDevice.mapRect(QRectF(playheadX, plot.top(), coreW, plot.height())), playheadColor);
        }
        const auto handle = gesture_ == Gesture::Selection ? QRectF{} : selectionHandle();
        if (!handle.isEmpty()) {
            painter.fillRect(handle, handleColor);
            const QColor glyphColor = QColor(0xFF, 0xFF, 0xFF);
            // 3x2 six-dot grip matrix on bottom-left + outward drag arrow on top-right
            for (int col = 0; col < 3; ++col) {
                for (int row = 0; row < 2; ++row) {
                    painter.fillRect(QRectF(handle.left() + 2.0 + col * 3.0, handle.bottom() - 6.0 + row * 3.0, 1.5, 1.5),
                                     glyphColor);
                }
            }
            QPen arrowPen(glyphColor, 1.25, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin);
            painter.setPen(arrowPen);
            const QPointF tip(handle.right() - 2.5, handle.top() + 2.5);
            painter.drawLine(QPointF(handle.right() - 6.5, handle.top() + 6.5), tip);
            painter.drawLine(QPointF(tip.x() - 3.0, tip.y()), tip);
            painter.drawLine(QPointF(tip.x(), tip.y() + 3.0), tip);
        }

        // Sparse time labels: enough to read the span, never one per tick.
        if (labelStep > 0) {
            const bool tenths = labelStep < 1;
            auto labelFont = font();
            labelFont.setPointSizeF(qMax(6.0, labelFont.pointSizeF() - 2.0));
            labelFont.setFeature("tnum", 1);
            labelFont.setFeature("zero", 1);
            painter.setFont(labelFont);
            painter.setPen(labelColor);
            const QFontMetricsF metrics(labelFont);
            const int firstIndex = int(std::ceil(startSeconds / labelStep));
            const int lastIndex = int(std::floor((startSeconds + visibleSeconds) / labelStep));
            for (int index = firstIndex; index <= lastIndex; ++index) {
                const double seconds = index * labelStep;
                const auto deviceX = frameX(frameAtTime(qint64(std::llround(seconds * 1000.0))));
                const auto x = fromDevice.map(QPointF(deviceX, 0)).x();
                const auto text = clockText(seconds, tenths);
                const auto textWidth = metrics.horizontalAdvance(text);
                const bool onLeft = x + 4 + textWidth > width();
                const QRectF box(onLeft ? x - 4 - textWidth : x + 4, 0, textWidth, rulerBand);
                painter.drawText(box, Qt::AlignLeft | Qt::AlignVCenter, text);
            }
            painter.setFont(font());
        }

    }
}

} // namespace somium
