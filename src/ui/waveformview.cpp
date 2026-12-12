#include "ui/waveformview.h"

#include "ui/metrics.h"
#include "ui/timeformat.h"

#include <QApplication>
#include <QFontMetricsF>
#include <QImage>
#include <QKeyEvent>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace somium {
namespace {

// One ladder for both the tick grid and the labels, from single samples up to
// a day: a zoomed-in view has to keep a readable scale at transient and
// zero-crossing level instead of running out of steps below a tenth of a
// second.
constexpr double rulerSteps[] = {1e-6, 2e-6, 5e-6, 1e-5, 2e-5, 5e-5, 1e-4, 2e-4, 5e-4,
                                 1e-3, 2e-3, 5e-3, 1e-2, 2e-2, 5e-2, 0.1, 0.2, 0.5,
                                 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800,
                                 3600, 7200, 14400, 43200, 86400};

int rulerDecimals(double step)
{
    int digits = 0;
    while (digits < 6 && step * std::pow(10.0, digits) < 1.0)
        ++digits;
    return digits;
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

void WaveformView::setLoading(const QString &text, int percent)
{
    const auto progress = percent < 0 ? -1 : qBound(0, percent, 100);
    if (loading_ && loadingText_ == text && loadingPercent_ == progress)
        return;
    loading_ = true;
    loadingText_ = text;
    loadingPercent_ = progress;
    update();
}

void WaveformView::clearLoading()
{
    if (!loading_)
        return;
    loading_ = false;
    loadingText_.clear();
    loadingPercent_ = -1;
    update();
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
    if (loopStartFrame_ >= frames_ || (loopEndFrame_ >= 0 && loopEndFrame_ > frames_))
        setLoopPoints(-1, -1);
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
    loopStartFrame_ = loopEndFrame_ = -1;
    loopChips_[0] = loopChips_[1] = {};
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

void WaveformView::setFollowing(bool following)
{
    following_ = following;
}

void WaveformView::setPosition(qint64 position, qint64 duration)
{
    if (position == position_ && duration == duration_)
        return;
    position_ = position;
    duration_ = duration;
    if (!isVisible())
        return;
    qint64 frame = -1;
    if (view_.valid() && frames_ > 0 && sampleRate_ > 0)
        frame = qMin<qint64>(frames_, qint64(std::llround(position * sampleRate_ / 1000.0)));
    // A zoomed-in view lets the playhead run off the right edge; while the
    // transport is running, page the view forward instead of leaving the
    // pointer behind. A user gesture in progress keeps the view put.
    if (frame >= 0 && following_ && gesture_ == Gesture::None)
        followPlayhead(frame);
    int column = -1;
    if (frame >= 0 && view_.valid() && width() > 0) {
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

bool WaveformView::zoomed() const
{
    return view_.valid() && frames_ > 0 && view_.length() < frames_;
}

int WaveformView::navigatorHeight() const
{
    // The overview only earns its pixels while the view is a window onto a
    // longer file. It rides the bottom of the canvas, so the lanes above it
    // keep their full height until the user actually zooms in.
    if (!zoomed())
        return 0;
    return qBound(12, metrics::scaled(16, font()), 32);
}

int WaveformView::plotBottom() const
{
    return qMax(rulerHeight(), height() - navigatorHeight());
}

qreal WaveformView::xForFrame(qint64 frame) const
{
    if (!view_.valid())
        return 0;
    return width() * double(frame - view_.first) / double(view_.length());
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

void WaveformView::setLoopPoints(qint64 startFrame, qint64 endFrame)
{
    const auto start = (startFrame >= 0 && frames_ > 0) ? qMin(startFrame, frames_) : -1;
    const auto end = (start >= 0 && endFrame > start) ? qMin(endFrame, frames_) : -1;
    if (start == loopStartFrame_ && end == loopEndFrame_)
        return;
    loopStartFrame_ = start;
    loopEndFrame_ = end;
    update();
}

void WaveformView::setLoopFrames(FrameRange range)
{
    setLoopPoints(range.valid() ? range.first : -1, range.valid() ? range.end : -1);
}

qint64 WaveformView::frameAtPosition(qint64 positionMs) const
{
    if (sampleRate_ <= 0)
        return -1;
    const auto frame = std::llround(qMax<qint64>(0, positionMs) * (sampleRate_ / 1000.0));
    return qBound<qint64>(0, frame, frames_);
}

qint64 WaveformView::positionAtFrame(qint64 frame) const
{
    if (sampleRate_ <= 0)
        return 0;
    return std::llround(double(frame) * 1000.0 / sampleRate_);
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

void WaveformView::panView(qint64 frames)
{
    if (!view_.valid())
        return;
    const auto length = view_.length();
    const auto first = qBound<qint64>(0, view_.first + frames, frames_ - length);
    changeView({first, first + length});
}

void WaveformView::followPlayhead(qint64 frame)
{
    if (!view_.valid() || view_.length() >= frames_)
        return;
    if (frame >= view_.first && frame < view_.end)
        return;
    // Land the pointer a fifth of the way in: far enough from the edge that a
    // page lasts, close enough that most of the view still lies ahead.
    const auto length = view_.length();
    const auto first = qBound<qint64>(0, frame - length / 5, frames_ - length);
    changeView({first, first + length});
}

QRectF WaveformView::navigatorPlot() const
{
    const auto band = navigatorHeight();
    if (band <= 0)
        return {};
    // Explicit constructor call: MSVC rejects the braced form here because the
    // int arithmetic below would narrow to qreal.
    return QRectF(6, height() - band + 3, qMax(1, width() - 12), qMax(1, band - 6));
}

// A rail pixel stands for a position in the file, not in the window. Mapping
// through frameAt() would fold the window's own movement back into the next
// pointer position and make the box outrun the pointer.
qint64 WaveformView::frameAtNavigator(qreal x) const
{
    const auto plot = navigatorPlot();
    if (frames_ <= 0 || plot.width() <= 0)
        return 0;
    const auto fraction = qBound(0.0, (x - plot.left()) / plot.width(), 1.0);
    return roundedFrame(fraction, frames_);
}

void WaveformView::navigateTo(qreal x)
{
    if (!view_.valid() || frames_ <= 0 || view_.length() >= frames_)
        return;
    const auto length = view_.length();
    const auto first = qBound<qint64>(0, frameAtNavigator(x) - navigatorGrab_, frames_ - length);
    changeView({first, first + length});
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

void WaveformView::setSliceRanges(const QList<FrameRange> &ranges)
{
    QList<qint64> points;
    for (qsizetype index = 0; index + 1 < ranges.size(); ++index) {
        const auto point = ranges.at(index).end;
        if (point <= 0 || (frames_ > 0 && point >= frames_))
            continue;
        if (!points.isEmpty() && point <= points.constLast())
            continue;
        points.append(point);
    }
    if (points == slices_)
        return;
    ++editRevision_;
    slices_ = std::move(points);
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
    return {qBound(0.0, edge - size, width() - size), plotBottom() - size, size, size};
}

// Which edge of the selection the pointer is on, if any. The grip is narrow
// horizontally (a few pixels, scaled with the interface font) but spans the
// lane vertically, so either bound can be nudged without hunting for a corner.
int WaveformView::selectionEdgeAt(const QPointF &position) const
{
    if (!selection_.valid() || !view_.valid())
        return 0;
    if (position.y() < rulerHeight() || position.y() >= plotBottom())
        return 0;
    const qreal reach = qMin<qreal>(8.0, metrics::scaled(4, font()));
    if (selection_.first >= view_.first && selection_.first <= view_.end
        && std::abs(position.x() - xForFrame(selection_.first)) <= reach)
        return 1;
    if (selection_.end >= view_.first && selection_.end <= view_.end
        && std::abs(position.x() - xForFrame(selection_.end)) <= reach)
        return 2;
    return 0;
}

// The slice under the pointer, so one marker can be moved or removed on its
// own instead of clearing the whole set.
std::optional<qint64> WaveformView::sliceAt(qreal x) const
{
    if (!view_.valid() || slices_.isEmpty())
        return std::nullopt;
    const qreal reach = qMin<qreal>(8.0, metrics::scaled(4, font()));
    std::optional<qint64> best;
    qreal distance = reach;
    for (const auto slice : slices_) {
        const auto offset = std::abs(x - xForFrame(slice));
        if (offset <= distance) {
            distance = offset;
            best = slice;
        }
    }
    return best;
}

// 0 for neither chip, 1 for A and 2 for B, from the rectangles the last paint
// laid down. The chips are the labels under the ruler, so grabbing them feels
// like grabbing the boundary they name.
int WaveformView::loopChipAt(const QPointF &position) const
{
    for (int index = 0; index < 2; ++index) {
        if (loopChips_[index].isEmpty())
            continue;
        const qreal reach = qMin<qreal>(6.0, metrics::scaled(3, font()));
        if (loopChips_[index].adjusted(-reach, -reach, reach, reach).contains(position))
            return index + 1;
    }
    return 0;
}

void WaveformView::removeSliceNearPlayhead()
{
    if (!view_.valid() || slices_.isEmpty())
        return;
    const auto reference = hoverX_ >= 0 ? frameAt(hoverX_) : frameAtPosition(position_);
    if (reference < 0)
        return;
    const auto reach = qMax<qint64>(1, qint64(std::llround(view_.length() * 8.0 / qMax(1, width()))));
    qint64 best = -1;
    qint64 distance = reach;
    for (const auto slice : slices_) {
        const auto offset = std::abs(slice - reference);
        if (offset <= distance) {
            distance = offset;
            best = slice;
        }
    }
    if (best < 0)
        return;
    ++editRevision_;
    slices_.removeOne(best);
    emit slicesChanged();
    update();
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
    const auto position = event->position();
    // The overview rail lives at the very bottom: a press there scrolls the
    // view to that point instead of seeking the transport.
    if (navigatorHeight() > 0 && position.y() >= height() - navigatorHeight()) {
        if (event->button() == Qt::LeftButton && event->modifiers() == Qt::NoModifier) {
            // Dragging the window box moves it by exactly the distance the
            // pointer travels: keep the frame the press landed on under the
            // pointer instead of snapping the centre to it, which made a wide
            // window jump by half its width the moment it was grabbed.
            const auto frame = frameAtNavigator(position.x());
            if (frame >= view_.first && frame <= view_.end) {
                navigatorGrab_ = frame - view_.first;
            } else {
                navigatorGrab_ = view_.length() / 2;
                navigateTo(position.x());
            }
            gesture_ = Gesture::Navigator;
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
        return;
    }
    if (view_.valid() && position.y() >= rulerHeight()) {
        if (event->button() == Qt::LeftButton && event->modifiers() == Qt::ShiftModifier) {
            ++editRevision_;
            anchor_ = frameAt(position.x());
            dragSelection_ = {};
            gesture_ = Gesture::Selection;
            event->accept();
            return;
        }
        if (event->button() == Qt::LeftButton && event->modifiers() == Qt::AltModifier) {
            const auto frame = frameAt(position.x());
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
        // A right press on a cut point removes just that slice, so a set of
        // temporary slices can be pruned without losing the rest.
        if (event->button() == Qt::RightButton && event->modifiers() == Qt::NoModifier) {
            if (const auto slice = sliceAt(position.x())) {
                ++editRevision_;
                slices_.removeOne(*slice);
                emit slicesChanged();
                update();
                event->accept();
                return;
            }
        }
        if (event->button() == Qt::MiddleButton && event->modifiers() == Qt::NoModifier) {
            initialVerticalZoom_ = verticalZoom_;
            dragY_ = position.y();
            gesture_ = Gesture::VerticalZoom;
            event->accept();
            return;
        }
        // The A and B chips are live handles: grabbing one moves that boundary
        // alone, leaving the other point where the user put it.
        if (event->button() == Qt::LeftButton && event->modifiers() == Qt::NoModifier) {
            const int chip = loopChipAt(position);
            if (chip > 0) {
                loopDragChip_ = chip;
                gesture_ = Gesture::LoopDrag;
                event->accept();
                return;
            }
        }
    }
    if (event->button() == Qt::LeftButton && event->modifiers() == Qt::NoModifier && (duration_ > 0 || view_.valid())) {
        if (selectionHitRect().contains(position)) {
            gesture_ = Gesture::ClipDrag;
            clipDragStart_ = position;
            clipDragRequested_ = false;
            event->accept();
            return;
        }
        // A cut point is the finer target: it wins over a selection edge that
        // happens to share its column, since the edge can be taken anywhere
        // else along its length.
        if (view_.valid() && position.y() < plotBottom()) {
            if (const auto slice = sliceAt(position.x())) {
                ++editRevision_;
                sliceDragValue_ = *slice;
                slices_.removeOne(*slice);
                gesture_ = Gesture::SliceDrag;
                update();
                event->accept();
                return;
            }
        }
        const auto edge = selectionEdgeAt(position);
        if (edge > 0) {
            edge_ = edge == 1 ? SelectionEdge::Start : SelectionEdge::End;
            edgeOriginal_ = selection_;
            ++editRevision_;
            gesture_ = Gesture::SelectionEdge;
            event->accept();
            return;
        }
        emit seekRequested(qBound<qint64>(0, qRound64(timeAt(position.x()) * 1000), duration_));
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void WaveformView::mouseMoveEvent(QMouseEvent *event)
{
    const auto position = event->position();
    if (position.x() != hoverX_) {
        hoverX_ = position.x();
        update();
    }
    if (gesture_ == Gesture::ClipDrag) {
        setCursor(Qt::ClosedHandCursor);
        if (!clipDragRequested_ && (position - clipDragStart_).manhattanLength() >= QApplication::startDragDistance()) {
            clipDragRequested_ = true;
            emit clipDragRequested(++clipDragRequest_, selection_);
        }
        event->accept();
        return;
    }
    if (gesture_ == Gesture::Selection) {
        setCursor(Qt::IBeamCursor);
        dragSelection_ = between(anchor_, frameAt(position.x()));
        update();
        event->accept();
        return;
    }
    if (gesture_ == Gesture::SelectionEdge) {
        setCursor(Qt::SizeHorCursor);
        const auto frame = frameAt(position.x());
        if (edge_ == SelectionEdge::Start)
            selection_ = between(qMin(frame, selection_.end - 1), selection_.end);
        else
            selection_ = between(selection_.first, qMax(frame, selection_.first + 1));
        update();
        event->accept();
        return;
    }
    if (gesture_ == Gesture::SliceDrag) {
        setCursor(Qt::SizeHorCursor);
        sliceDragValue_ = qBound<qint64>(1, frameAt(position.x()), qMax<qint64>(1, frames_ - 1));
        update();
        event->accept();
        return;
    }
    if (gesture_ == Gesture::LoopDrag) {
        setCursor(Qt::SizeHorCursor);
        const auto frame = qBound<qint64>(0, frameAt(position.x()), frames_);
        if (loopDragChip_ == 1) {
            const auto limit = loopEndFrame_ > 0 ? loopEndFrame_ - 1 : frames_;
            loopStartFrame_ = qBound<qint64>(0, frame, qMax<qint64>(0, limit));
        } else {
            const auto floor = qMin<qint64>(frames_, qMax<qint64>(0, loopStartFrame_) + 1);
            loopEndFrame_ = qBound<qint64>(floor, frame, frames_);
        }
        update();
        emit loopPointsEdited(loopStartFrame_, loopEndFrame_);
        event->accept();
        return;
    }
    if (gesture_ == Gesture::Navigator) {
        setCursor(Qt::SizeHorCursor);
        navigateTo(position.x());
        event->accept();
        return;
    }
    if (gesture_ == Gesture::VerticalZoom) {
        setCursor(Qt::SizeVerCursor);
        verticalZoom_ = qBound(1.0, initialVerticalZoom_ * std::exp2((dragY_ - position.y()) / 48), 64.0);
        update();
        event->accept();
        return;
    }
    if (duration_ > 0 || sampleRate_ > 0) {
        if (navigatorHeight() > 0 && position.y() >= height() - navigatorHeight()) {
            setCursor(Qt::PointingHandCursor);
            QToolTip::showText(event->globalPosition().toPoint(), tr("Drag to scroll the view"), this);
            return;
        }
        if (selectionHitRect().contains(position)) {
            setCursor(Qt::OpenHandCursor);
            QToolTip::showText(event->globalPosition().toPoint(), tr("Drag selection as a WAV clip"), this);
            return;
        }
        if (selectionEdgeAt(position) > 0) {
            setCursor(Qt::SizeHorCursor);
            QToolTip::showText(event->globalPosition().toPoint(), tr("Drag to adjust this selection edge"), this);
            return;
        }
        if (loopChipAt(position) > 0) {
            setCursor(Qt::SizeHorCursor);
            QToolTip::showText(event->globalPosition().toPoint(), tr("Drag to move this loop point"), this);
            return;
        }
        if (view_.valid() && position.y() < plotBottom() && sliceAt(position.x())) {
            setCursor(Qt::SizeHorCursor);
            QToolTip::showText(event->globalPosition().toPoint(),
                               tr("Drag to move · Right-click to remove this slice"), this);
            return;
        }
        setCursor(position.y() >= rulerHeight() && position.y() < plotBottom() ? Qt::CrossCursor : Qt::ArrowCursor);
        const auto time = timeAt(position.x());
        auto text = clockText(time);
        if (sampleRate_ > 0 && position.y() >= rulerHeight() && position.y() < plotBottom())
            text += u'\n' + tr("Frame %1").arg(frameAt(position.x()));
        if (position.y() < rulerHeight()) {
            const auto rangeSeconds = timeAt(width()) - timeAt(0);
            for (const auto &marker : std::as_const(markers_)) {
                if (rangeSeconds > 0 && !marker.label.isEmpty()
                    && std::abs((marker.positionMs / 1000.0 - time) * width() / rangeSeconds) <= 5) {
                    text = marker.label + u'\n' + clockText(marker.positionMs * 0.001);
                    break;
                }
            }
        }
        // The two gestures without a handle of their own announce themselves
        // while their modifier is held, which is the moment a reader is about
        // to try one.
        if (position.y() >= rulerHeight() && position.y() < plotBottom()) {
            if (event->modifiers().testFlag(Qt::ShiftModifier))
                text = tr("Shift+drag selects · Shift+scroll pans") + u'\n' + text;
            else if (event->modifiers().testFlag(Qt::AltModifier))
                text = tr("Alt+click adds a cut point") + u'\n' + text;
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
    } else if (gesture_ == Gesture::SelectionEdge && event->button() == Qt::LeftButton) {
        gesture_ = Gesture::None;
        const auto range = selection_;
        // Restore the pre-drag bounds first so the history keeps the range the
        // user started from and one step of undo puts it back.
        selection_ = edgeOriginal_;
        commitSelection(range);
        if (snap_ != WaveformSnap::Off && range.valid())
            emit snapRequested(editRevision_, {range.first, range.end}, snap_);
        update();
        event->accept();
    } else if (gesture_ == Gesture::SliceDrag && event->button() == Qt::LeftButton) {
        gesture_ = Gesture::None;
        const auto value = qBound<qint64>(1, sliceDragValue_, qMax<qint64>(1, frames_ - 1));
        sliceDragValue_ = -1;
        const auto item = std::lower_bound(slices_.cbegin(), slices_.cend(), value);
        if (item == slices_.cend() || *item != value)
            slices_.insert(std::distance(slices_.cbegin(), item), value);
        emit slicesChanged();
        if (snap_ != WaveformSnap::Off)
            emit snapRequested(editRevision_, {value}, snap_);
        update();
        event->accept();
    } else if (gesture_ == Gesture::LoopDrag && event->button() == Qt::LeftButton) {
        gesture_ = Gesture::None;
        emit loopPointsEdited(loopStartFrame_, loopEndFrame_);
        event->accept();
    } else if (gesture_ == Gesture::Navigator && event->button() == Qt::LeftButton) {
        gesture_ = Gesture::None;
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

void WaveformView::keyPressEvent(QKeyEvent *event)
{
    // Delete removes the cut point under the pointer, or the nearest one to
    // the playhead when the pointer is elsewhere, so a single slice can be
    // dropped without clearing the set.
    if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
        if (!slices_.isEmpty()) {
            removeSliceNearPlayhead();
            event->accept();
            return;
        }
    }
    QWidget::keyPressEvent(event);
}

void WaveformView::wheelEvent(QWheelEvent *event)
{
    const auto vertical = event->angleDelta().y() ? event->angleDelta().y() : event->pixelDelta().y() * 3.0;
    const auto horizontal = event->angleDelta().x() ? event->angleDelta().x() : event->pixelDelta().x() * 3.0;
    const auto delta = vertical != 0 ? vertical : horizontal;
    if (!view_.valid() || delta == 0 || gesture_ != Gesture::None) {
        QWidget::wheelEvent(event);
        return;
    }
    // Shift turns the wheel into a horizontal scrub, and a trackpad's
    // horizontal axis does the same on its own. It also works while fully
    // zoomed out, where it simply cannot move any further.
    if ((event->modifiers() & Qt::ShiftModifier) || (vertical == 0 && horizontal != 0)) {
        const auto step = qint64(std::llround(view_.length() * 0.12 * (delta / 120.0)));
        panView(-step);
        event->accept();
        return;
    }
    const auto factor = std::exp2(qBound(-12.0, -vertical / 240.0, 12.0));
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

    // The overview rail is carved from the lane area only while the view is
    // narrower than the file, so an unzoomed canvas keeps its full height.
    const int navigatorBand = navigatorHeight();
    const int plotHeight = qMax(1, height() - rulerBand - navigatorBand);

    horizontal(rulerBand, gridColor);
    const int lanes = laneCount();
    const auto laneHeight = plotHeight / qMax(1, lanes);
    for (int lane = 0; lane < lanes; ++lane)
        horizontal(rulerBand + laneHeight * (lane + 0.5), gridColor);

    const auto plot = toDevice.mapRect(QRectF(0, rulerBand, width(), plotHeight));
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
    // Sub-millisecond ticks cannot ride the millisecond lambda above without
    // rounding into a stack of identical columns, so the ruler places marks
    // straight from seconds.
    const auto frameForSeconds = [&](double seconds) {
        if (sampleRate_ > 0)
            return qBound<qint64>(0, qint64(std::llround(seconds * sampleRate_)), frames_);
        return qint64(std::llround(seconds * 1000.0));
    };
    const auto frameX = [&](qint64 frame) {
        return std::floor(plot.left() + (columns - 1) * frameFraction(frame));
    };

    // The ruler grid shares the annotation grid, so every label sits on its mark.
    const double visibleSeconds = sampleRate_ > 0
        ? double(renderRange.length()) / sampleRate_
        : double(renderRange.length()) / 1000.0;
    const double startSeconds = sampleRate_ > 0 ? double(renderRange.first) / sampleRate_ : 0;
    auto labelFont = font();
    labelFont.setPointSizeF(qMax(6.0, labelFont.pointSizeF() - 2.0));
    labelFont.setFeature("tnum", 1);
    labelFont.setFeature("zero", 1);
    const QFontMetricsF rulerMetrics(labelFont);
    double tickStep = 0;
    double labelStep = 0;
    int labelDecimals = 0;
    const int plotColumns = qMax(1, width());
    if ((duration_ > 0 || view_.valid()) && visibleSeconds > 0) {
        // Ticks first: a readable 14 px grid that keeps a scale at every zoom,
        // down to the microsecond steps a transient view needs.
        const double tickTarget = visibleSeconds * 14.0 / plotColumns;
        tickStep = rulerSteps[sizeof(rulerSteps) / sizeof(rulerSteps[0]) - 1];
        for (double candidate : rulerSteps) {
            if (candidate >= tickTarget) {
                tickStep = candidate;
                break;
            }
        }
        // Labels climb multiples of that ladder until the widest one reads
        // without touching its neighbour: deep zooms need more fractional
        // digits, and longer labels have to be spaced further apart.
        int multiple = 1;
        for (; multiple <= 20; ++multiple) {
            const auto candidate = tickStep * multiple;
            const auto digits = rulerDecimals(candidate);
            const auto text = clockText(std::ceil(startSeconds / candidate) * candidate, digits);
            const auto spacing = candidate / visibleSeconds * plotColumns;
            if (spacing >= rulerMetrics.horizontalAdvance(text) + 16) {
                labelStep = candidate;
                labelDecimals = digits;
                break;
            }
        }
        if (labelStep == 0) {
            labelStep = tickStep * multiple;
            labelDecimals = rulerDecimals(labelStep);
        }
    }
    if (tickStep > 0) {
        const auto firstTick = qint64(std::floor(startSeconds / tickStep));
        const auto lastTick = qint64(std::ceil((startSeconds + visibleSeconds) / tickStep));
        for (auto index = firstTick; index <= lastTick; ++index) {
            const double seconds = double(index) * tickStep;
            if (seconds < startSeconds - tickStep * 1e-6 || seconds > startSeconds + visibleSeconds + tickStep * 1e-6)
                continue;
            const bool major = labelStep > 0 && std::abs(std::remainder(seconds, labelStep)) <= tickStep / 2;
            const auto left = frameX(frameForSeconds(seconds));
            const auto top = std::floor(toDevice.map(QPointF(0, major ? rulerBand / 3.0 : rulerBand * 2.0 / 3.0)).y());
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
    const auto loopStartFrame = loopStartFrame_;
    const auto loopEndFrame = loopEndFrame_;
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
        // The cut point being dragged follows the pointer live; its old line is
        // already out of the list, so only the new position is drawn.
        if (gesture_ == Gesture::SliceDrag && sliceDragValue_ >= 0)
            drawMarker(sliceDragValue_, handleColor, false);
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
            painter.drawLine(QPointF(hoverX_, rulerBand), QPointF(hoverX_, plotBottom()));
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
            // Remember where the chip landed so the next press can grab it and
            // drag this boundary on its own.
            loopChips_[letter == 'A' ? 0 : 1] = badge;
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
        loopChips_[0] = loopChips_[1] = {};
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
        // Each bound carries a slim grip so either edge can be nudged on its
        // own; the corner handle still starts a clip drag from the end.
        if (selection.valid() && gesture_ != Gesture::Selection) {
            const qreal middle = rulerBand + plotHeight * 0.5;
            for (const auto frame : {selection.first, selection.end}) {
                if (frame < renderRange.first || frame > renderRange.end)
                    continue;
                const auto x = xForFrame(frame);
                painter.fillRect(QRectF(x - 1.5, middle - 7, 3, 14), handleColor);
                painter.fillRect(QRectF(x - 0.5, middle - 4, 1, 8), QColor(0xFF, 0xFF, 0xFF));
            }
        }
        // The selection reads out its own bounds, length and frame count, so a
        // trimmed edit can be checked without leaving the canvas.
        if (selection.valid() && sampleRate_ > 0 && plotHeight > 34) {
            auto readoutFont = font();
            readoutFont.setPointSizeF(qMax(6.0, readoutFont.pointSizeF() - 2.0));
            readoutFont.setFeature("tnum", 1);
            const QFontMetricsF readoutMetrics(readoutFont);
            const auto text = QStringLiteral("%1 – %2  ·  %3 s  ·  %4")
                .arg(clockText(double(selection.first) / sampleRate_),
                     clockText(double(selection.end) / sampleRate_),
                     QString::number(double(selection.length()) / sampleRate_, 'f', 3),
                     tr("%1 smp").arg(QLocale().toString(selection.length())));
            constexpr qreal pad = 5;
            const qreal boxW = readoutMetrics.horizontalAdvance(text) + pad * 2;
            const qreal boxH = readoutMetrics.height() + 4;
            const QRectF box(6, plotBottom() - boxH - 5, boxW, boxH);
            QColor chip = canvasColor;
            chip.setAlpha(theme_ && theme_->dark ? 210 : 225);
            painter.fillRect(box, chip);
            painter.fillRect(QRectF(box.left(), box.top(), 2, box.height()), selectionEdge);
            painter.setFont(readoutFont);
            painter.setPen(labelColor);
            painter.drawText(box.adjusted(pad + 2, 0, -pad, 0), Qt::AlignLeft | Qt::AlignVCenter, text);
            painter.setFont(font());
        }

        // Sparse time labels: enough to read the span, never one per tick. The
        // decimal count follows the step, so a microsecond grid prints the
        // digits it needs instead of collapsing every label onto the same text.
        if (labelStep > 0) {
            painter.setFont(labelFont);
            painter.setPen(labelColor);
            const auto firstIndex = qint64(std::ceil(startSeconds / labelStep));
            const auto lastIndex = qint64(std::floor((startSeconds + visibleSeconds) / labelStep));
            for (auto index = firstIndex; index <= lastIndex; ++index) {
                const double seconds = double(index) * labelStep;
                const auto deviceX = frameX(frameForSeconds(seconds));
                const auto x = fromDevice.map(QPointF(deviceX, 0)).x();
                const auto text = clockText(seconds, labelDecimals);
                const auto textWidth = rulerMetrics.horizontalAdvance(text);
                // A label that would run past the right edge is dropped rather
                // than flipped inward, where it would collide with the label
                // before it on a dense grid.
                if (x + 4 + textWidth > width())
                    continue;
                const QRectF box(x + 4, 0, textWidth, rulerBand);
                painter.drawText(box, Qt::AlignLeft | Qt::AlignVCenter, text);
            }
            painter.setFont(font());
        }

    }

    // Overview rail: the whole file at a glance with the current window on it.
    // Pressing or dragging inside it scrolls the lanes above, which is the one
    // gesture the wheel alone cannot offer once the view is a narrow slice.
    if (navigatorBand > 0 && frames_ > 0) {
        const qreal railTop = height() - navigatorBand;
        const QColor rail = theme_ ? theme_->bgPrimary : canvasColor.darker(108);
        const QColor railLine = theme_ ? theme_->borderSubtle : gridColor;
        painter.fillRect(QRectF(0, railTop, width(), navigatorBand), rail);
        painter.fillRect(QRectF(0, railTop, width(), 1), railLine);

        const auto railPlot = navigatorPlot();
        const auto centre = railPlot.center().y();
        const auto amplitude = railPlot.height() * 0.45;
        if (peaks_.bins > 0) {
            QColor envelope = peakColor;
            envelope.setAlpha(theme_ && theme_->dark ? 165 : 130);
            const int steps = qMax(1, int(railPlot.width()));
            const auto binsPerColumn = double(peaks_.bins) / steps;
            for (int column = 0; column < steps; ++column) {
                const int firstBin = qBound(0, int(column * binsPerColumn), peaks_.bins - 1);
                const int endBin = qBound(firstBin + 1, int((column + 1) * binsPerColumn) + 1, peaks_.bins);
                float low = 0;
                float high = 0;
                for (int bin = firstBin; bin < endBin; ++bin) {
                    for (int channel = 0; channel < peaks_.channels; ++channel) {
                        const auto &range = peaks_.ranges.at(bin * peaks_.channels + channel);
                        low = qMin(low, range.low);
                        high = qMax(high, range.high);
                    }
                }
                if (high <= low)
                    continue;
                const auto x = railPlot.left() + column;
                const auto top = centre - qMin(1.0f, high) * amplitude;
                const auto bottom = centre - qMax(-1.0f, low) * amplitude;
                painter.fillRect(QRectF(x, top, 1, qMax(1.0, bottom - top)), envelope);
            }
        }

        const auto windowLeft = railPlot.left() + railPlot.width() * (double(view_.first) / frames_);
        const auto windowRight = railPlot.left() + railPlot.width() * (double(view_.end) / frames_);
        QColor windowFill = loopEdge;
        windowFill.setAlpha(theme_ && theme_->dark ? 52 : 40);
        painter.fillRect(QRectF(windowLeft, railTop + 1, qMax<qreal>(1.0, windowRight - windowLeft),
                                navigatorBand - 2), windowFill);
        QPen windowPen(loopEdge);
        windowPen.setWidth(1);
        painter.setPen(windowPen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(QRectF(windowLeft + 0.5, railTop + 1.5, qMax<qreal>(1.0, windowRight - windowLeft - 1),
                                navigatorBand - 3));
        painter.setPen(Qt::NoPen);
        const auto railPosition = sampleRate_ > 0 ? frameAtTime(position_) : 0;
        if (railPosition >= 0 && railPosition <= frames_) {
            const auto x = std::floor(railPlot.left() + railPlot.width() * (double(railPosition) / frames_));
            painter.fillRect(QRectF(x, railTop + 1, 1, navigatorBand - 1), playheadColor);
        }
    }

    // Until the first peaks land the lanes are empty. A centred notice names
    // what the worker is doing and carries its percentage when one is known,
    // so a long file no longer looks like a silent, broken canvas.
    if (loading_ && peaks_.bins == 0) {
        const auto text = loadingPercent_ >= 0
            ? QStringLiteral("%1  %2%").arg(loadingText_).arg(loadingPercent_) : loadingText_;
        auto noticeFont = font();
        noticeFont.setPointSizeF(qMax(7.0, noticeFont.pointSizeF() + 0.5));
        const QFontMetricsF noticeMetrics(noticeFont);
        const qreal padX = 14;
        const qreal padY = 7;
        const qreal boxWidth = qMin<qreal>(width() - 16,
            noticeMetrics.horizontalAdvance(text) + padX * 2);
        const qreal boxHeight = noticeMetrics.height() + padY * 2;
        const QRectF box((width() - boxWidth) / 2.0,
                         rulerBand + (plotHeight - boxHeight) / 2.0, boxWidth, boxHeight);
        QColor noticeFill = theme_ ? theme_->bgElevated : palette().alternateBase().color();
        noticeFill.setAlpha(theme_ && theme_->dark ? 220 : 235);
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(theme_ ? theme_->borderControl : palette().mid().color());
        painter.setBrush(noticeFill);
        painter.drawRoundedRect(box.adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
        painter.setFont(noticeFont);
        painter.setPen(theme_ ? theme_->textSecondary : palette().text().color());
        painter.drawText(box.adjusted(padX, 0, -padX, 0), Qt::AlignCenter,
                         noticeMetrics.elidedText(text, Qt::ElideRight, boxWidth - padX * 2));
        painter.restore();
    }
}

} // namespace somium
