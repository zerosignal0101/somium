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
    void setTimeline(int sampleRate, qint64 frames);
    void resetTimeline();
    void setPosition(qint64 position, qint64 duration);
    void setSeparateChannels(bool enabled);
    void setChannelCount(int channels);
    void setLaneHeight(int height);
    int laneHeight() const { return laneHeight_; }
    int channelCount() const { return channels_; }
    int laneCount() const;
    int rulerHeight() const;
    int minimumCanvasHeight() const;
    int preferredHeight() const;
    void setSnap(WaveformSnap mode);
    // A negative start clears the region. A start without a later end keeps
    // just the A boundary visible, so the first point already reads on screen.
    void setLoopRegion(qint64 start, qint64 end);
    void setLoopFrames(FrameRange range);
    void setMarkers(QList<AudioMarker> markers);
    void jumpToMarker(bool forward);
    FrameRange selection() const { return selection_; }
    FrameRange detailRange() const;
    QList<FrameRange> sliceRanges() const;
    bool canRestoreSelection() const { return !selectionHistory_.isEmpty(); }
    bool takeClipDrag(quint64 request);
    void applySnappedPoints(quint64 revision, const QList<qint64> &original, const QList<qint64> &snapped);
    void restoreSelection();
    void clearSelection();
    void clearSlices();
    void resetZoom();

signals:
    void seekRequested(qint64 position);
    void viewChanged(FrameRange range);
    void preferredHeightChanged();
    void selectionChanged(FrameRange range);
    void slicesChanged();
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
    void leaveEvent(QEvent *event) override;

private:
    enum class Gesture { None, Selection, VerticalZoom, ClipDrag };

    qint64 frameAt(qreal x) const;
    double timeAt(qreal x) const;
    QRectF selectionHandle() const;
    QRectF selectionHitRect() const;
    void changeView(FrameRange range);
    void commitSelection(FrameRange range);

    WaveformPeaks peaks_;
    WaveformPeaks detail_;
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
    qint64 regionStart_ = -1;
    qint64 regionEnd_ = -1;
    FrameRange loopFrames_;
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
    Gesture gesture_ = Gesture::None;
    WaveformSnap snap_ = WaveformSnap::Off;
    bool clipDragRequested_ = false;
    bool separate_ = true;
};

} // namespace somium
