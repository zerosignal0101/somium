#pragma once

#include "audio/peaks.h"
#include "metadata/wavemetadata.h"
#include "ui/theme.h"

#include <QWidget>

#include <optional>

namespace somium {

class WaveformView final : public QWidget
{
    Q_OBJECT

public:
    // The ruler band above the lanes and the remembered lane height together
    // define the height the canvas should request. The band grows with the
    // label font (the time row has to stay readable at large interface sizes),
    // so it is an accessor rather than a constant; exposed so the window can
    // resize the canvas without duplicating the layout maths.
    static constexpr int minRulerHeight = 18;
    static constexpr int defaultLaneHeight = 47;
    static constexpr int minLaneHeight = 28;
    static constexpr int maxLaneHeight = 160;
    static constexpr int minCanvasHeight = 112;

    explicit WaveformView(QWidget *parent = nullptr);
    void setTheme(const ThemeTokens &tokens);
    void setPeaks(WaveformPeaks peaks);
    void setDetailPeaks(WaveformPeaks peaks);
    // The canvas is empty until the first peaks arrive; name the wait and,
    // when the extractor can measure it, show how far it has got. Partial
    // results clear the notice on their own because it only paints over an
    // empty lane set.
    void setLoading(const QString &text, int percent = -1);
    void clearLoading();
    void setTimeline(int sampleRate, qint64 frames);
    void resetTimeline();
    void setPosition(qint64 position, qint64 duration);
    void setFollowing(bool following);
    void setSeparateChannels(bool enabled);
    void setChannelCount(int channels);
    void setLaneHeight(int height);
    int laneHeight() const { return laneHeight_; }
    int channelCount() const { return channels_; }
    int laneCount() const;
    int rulerHeight() const;
    // The overview rail is carved out of the lane area only while the view is
    // narrower than the file, so an unzoomed canvas keeps its full height.
    int navigatorHeight() const;
    int minimumCanvasHeight() const;
    int preferredHeight() const;
    void setSnap(WaveformSnap mode);
    // Both points live in source frames. A negative start clears the region;
    // a start without a later end keeps just the A boundary visible, so the
    // first marked point already reads on screen. B does not have to be set
    // after A, and either point can be moved on its own.
    void setLoopPoints(qint64 startFrame, qint64 endFrame);
    void setLoopFrames(FrameRange range);
    qint64 loopStartFrame() const { return loopStartFrame_; }
    qint64 loopEndFrame() const { return loopEndFrame_; }
    qint64 frameAtPosition(qint64 positionMs) const;
    qint64 positionAtFrame(qint64 frame) const;
    void setMarkers(QList<AudioMarker> markers);
    void jumpToMarker(bool forward);
    FrameRange selection() const { return selection_; }
    FrameRange detailRange() const;
    QList<FrameRange> sliceRanges() const;
    // Replaces the set of cut points from the ranges they delimit, so an
    // application-level undo can put back the exact slice layout.
    void setSliceRanges(const QList<FrameRange> &ranges);
    bool canRestoreSelection() const { return !selectionHistory_.isEmpty(); }
    bool takeClipDrag(quint64 request);
    void applySnappedPoints(quint64 revision, const QList<qint64> &original, const QList<qint64> &snapped);
    void restoreSelection();
    void clearSelection();
    void removeSliceNearPlayhead();
    void clearSlices();
    void resetZoom();

signals:
    void seekRequested(qint64 position);
    void viewChanged(FrameRange range);
    void preferredHeightChanged();
    void selectionChanged(FrameRange range);
    void slicesChanged();
    void loopPointsEdited(qint64 startFrame, qint64 endFrame);
    void clipDragRequested(quint64 request, FrameRange range);
    void clipDragCanceled(quint64 request);
    void snapRequested(quint64 revision, const QList<qint64> &points, WaveformSnap mode);

protected:
    void changeEvent(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    enum class Gesture { None, Selection, SelectionEdge, VerticalZoom, ClipDrag, SliceDrag, LoopDrag, Navigator };
    enum class SelectionEdge { Start, End };

    bool zoomed() const;
    int plotBottom() const;
    qreal xForFrame(qint64 frame) const;
    qint64 frameAt(qreal x) const;
    double timeAt(qreal x) const;
    QRectF navigatorPlot() const;
    qint64 frameAtNavigator(qreal x) const;
    QRectF selectionHandle() const;
    QRectF selectionHitRect() const;
    int selectionEdgeAt(const QPointF &position) const;
    std::optional<qint64> sliceAt(qreal x) const;
    int loopChipAt(const QPointF &position) const;
    void changeView(FrameRange range);
    void panView(qint64 frames);
    void followPlayhead(qint64 frame);
    void commitSelection(FrameRange range);
    void navigateTo(qreal x);

    WaveformPeaks peaks_;
    WaveformPeaks detail_;
    QString loadingText_;
    int loadingPercent_ = -1;
    bool loading_ = false;
    std::optional<ThemeTokens> theme_;
    QList<AudioMarker> markers_;
    QList<FrameRange> selectionHistory_;
    QList<qint64> slices_;
    FrameRange view_;
    FrameRange selection_;
    FrameRange dragSelection_;
    qint64 frames_ = 0;
    qint64 anchor_ = 0;
    qint64 position_ = 0;
    qint64 duration_ = 0;
    qint64 lastPlayheadDuration_ = -1;
    int lastPlayheadColumn_ = -1;
    qint64 loopStartFrame_ = -1;
    qint64 loopEndFrame_ = -1;
    QRectF loopChips_[2];
    int sampleRate_ = 0;
    int channels_ = 0;
    int laneHeight_ = defaultLaneHeight;
    qreal verticalZoom_ = 1;
    qreal initialVerticalZoom_ = 1;
    qreal dragY_ = 0;
    qreal hoverX_ = -1;
    QPointF clipDragStart_;
    quint64 clipDragRequest_ = 0;
    quint64 editRevision_ = 0;
    FrameRange edgeOriginal_;
    SelectionEdge edge_ = SelectionEdge::Start;
    qint64 sliceDragValue_ = -1;
    qint64 navigatorGrab_ = 0;
    int loopDragChip_ = 0;
    Gesture gesture_ = Gesture::None;
    WaveformSnap snap_ = WaveformSnap::Off;
    bool clipDragRequested_ = false;
    bool separate_ = true;
    bool following_ = false;
};

} // namespace somium
