#include "ui/waveformview.h"

#include <QApplication>
#include <QImage>
#include <QMouseEvent>
#include <QWheelEvent>

#include <cmath>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    bool scaleValid = false;
    const double expectedScale = qEnvironmentVariable("QT_SCALE_FACTOR").toDouble(&scaleValid);
    if (!scaleValid)
        return 1;

    somium::WaveformView waveform;
    auto palette = waveform.palette();
    palette.setColor(QPalette::Base, Qt::white);
    palette.setColor(QPalette::Mid, Qt::black);
    waveform.setPalette(palette);
    waveform.resize(400, 112);
    waveform.show();
    app.processEvents();

    const auto image = waveform.grab().toImage();
    if (!qFuzzyCompare(image.devicePixelRatio(), expectedScale)) {
        qCritical("Effective device-pixel ratio did not match the test scale.");
        return 1;
    }

    const int probeX = static_cast<int>(std::floor(13 * expectedScale));
    const int rulerY = static_cast<int>(std::floor(18 * expectedScale));
    const int centerY = static_cast<int>(std::floor((waveform.height() + 18) / 2.0 * expectedScale));
    for (int position : {rulerY, centerY}) {
        if (image.pixelColor(probeX, position) != Qt::black
            || image.pixelColor(probeX, position - 1) != Qt::white
            || image.pixelColor(probeX, position + 1) != Qt::white) {
            qCritical("Ruler or centerline did not cover exactly one physical pixel at scale %.2f.", expectedScale);
            return 1;
        }
    }
    qint64 requested = -1;
    QObject::connect(&waveform, &somium::WaveformView::seekRequested, &waveform, [&](qint64 position) {
        requested = position;
    });
    waveform.setMarkers({{250, QStringLiteral("Cue A")}, {750, QStringLiteral("Cue B")}});
    waveform.setPosition(310, 1000);
    waveform.jumpToMarker(false);
    if (requested != 250)
        return 1;
    waveform.jumpToMarker(true);
    if (requested != 750)
        return 1;
    const auto marked = waveform.grab().toImage();
    const auto markerX = static_cast<int>(std::floor((marked.width() - 1) / 4.0));
    const auto markerY = static_cast<int>(std::floor(27 * expectedScale));
    if (marked.pixelColor(markerX, markerY) == Qt::white || marked.pixelColor(markerX - 1, markerY) != Qt::white
        || marked.pixelColor(markerX + 1, markerY) != Qt::white) {
        qCritical("Marker guide did not cover one physical pixel at scale %.2f.", expectedScale);
        return 1;
    }
    waveform.setTimeline(48000, 48000);
    const auto mouse = [&](QEvent::Type type, QPoint point, Qt::MouseButton button, Qt::KeyboardModifiers modifiers) {
        QMouseEvent event(type, point, waveform.mapToGlobal(point),
                          type == QEvent::MouseMove ? Qt::NoButton : button,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : button, modifiers);
        QApplication::sendEvent(&waveform, &event);
    };
    mouse(QEvent::MouseButtonPress, {100, 40}, Qt::LeftButton, Qt::ShiftModifier);
    mouse(QEvent::MouseButtonRelease, {200, 40}, Qt::LeftButton, Qt::ShiftModifier);
    if (waveform.selection() != somium::FrameRange{12000, 24000})
        return 1;
    mouse(QEvent::MouseButtonPress, {160, 40}, Qt::RightButton, Qt::ShiftModifier);
    if (waveform.selection().valid())
        return 1;
    waveform.restoreSelection();
    if (waveform.selection() != somium::FrameRange{12000, 24000})
        return 1;
    for (auto position : {300, 100, 300})
        mouse(QEvent::MouseButtonPress, {position, 40}, Qt::LeftButton, Qt::AltModifier);
    if (waveform.sliceRanges() != QList<somium::FrameRange>{{0, 12000}, {12000, 36000}, {36000, 48000}})
        return 1;

    somium::FrameRange view;
    QObject::connect(&waveform, &somium::WaveformView::viewChanged, &waveform, [&](somium::FrameRange range) {
        view = range;
    });
    const QPoint anchor(100, 40);
    QWheelEvent zoom(anchor, waveform.mapToGlobal(anchor), {}, {0, 480}, Qt::NoButton, Qt::NoModifier,
                     Qt::NoScrollPhase, false);
    QApplication::sendEvent(&waveform, &zoom);
    if (view != somium::FrameRange{9000, 21000} || waveform.detailRange() != view)
        return 1;
    waveform.resetZoom();
    if (view != somium::FrameRange{0, 48000})
        return 1;
    quint64 dragRequest = 0;
    quint64 canceledDrag = 0;
    somium::FrameRange dragRange;
    QObject::connect(&waveform, &somium::WaveformView::clipDragRequested, &waveform,
                     [&](quint64 request, somium::FrameRange range) {
        dragRequest = request;
        dragRange = range;
    });
    QObject::connect(&waveform, &somium::WaveformView::clipDragCanceled, &waveform,
                     [&](quint64 request) { canceledDrag = request; });
    mouse(QEvent::MouseButtonPress, {195, 107}, Qt::LeftButton, Qt::NoModifier);
    mouse(QEvent::MouseMove, {220, 92}, Qt::LeftButton, Qt::NoModifier);
    mouse(QEvent::MouseButtonRelease, {220, 92}, Qt::LeftButton, Qt::NoModifier);
    if (!dragRequest || dragRequest != canceledDrag || dragRange != waveform.selection() || waveform.takeClipDrag(dragRequest))
        return 1;
    mouse(QEvent::MouseButtonPress, {195, 107}, Qt::LeftButton, Qt::NoModifier);
    mouse(QEvent::MouseMove, {220, 92}, Qt::LeftButton, Qt::NoModifier);
    if (!waveform.takeClipDrag(dragRequest) || waveform.takeClipDrag(dragRequest))
        return 1;
    quint64 snapRevision = 0;
    QObject::connect(&waveform, &somium::WaveformView::snapRequested, &waveform,
                     [&](quint64 revision, const QList<qint64> &, somium::WaveformSnap) { snapRevision = revision; });
    waveform.setSnap(somium::WaveformSnap::ZeroCrossing);
    mouse(QEvent::MouseButtonPress, {150, 40}, Qt::LeftButton, Qt::ShiftModifier);
    mouse(QEvent::MouseButtonRelease, {250, 40}, Qt::LeftButton, Qt::ShiftModifier);
    if (!snapRevision)
        return 1;
    waveform.applySnappedPoints(snapRevision, {18000, 30000}, {17998, 30003});
    if (waveform.selection() != somium::FrameRange{17998, 30003})
        return 1;
    waveform.restoreSelection();
    waveform.applySnappedPoints(snapRevision, {18000, 30000}, {17995, 30005});
    if (waveform.selection() != somium::FrameRange{12000, 24000})
        return 1;
    waveform.resetTimeline();
    if (view.valid() || waveform.selection().valid() || waveform.canRestoreSelection() || !waveform.sliceRanges().isEmpty())
        return 1;

    // Opening a file must keep the remembered lane height while its peaks are
    // still loading. Clearing the peaks for the incoming file is a placeholder,
    // not a one-lane file, so the canvas may not collapse and snap back.
    waveform.setLaneHeight(80);
    const int stereoHeight = waveform.rulerHeight() + 2 * 80;
    somium::WaveformPeaks stereo;
    stereo.channels = 2;
    stereo.bins = 1;
    stereo.sampleRate = 48000;
    stereo.frames = {0, 48000};
    stereo.framesPerBin = 48000;
    stereo.duration = 1000;
    waveform.setPeaks(stereo);
    if (waveform.laneCount() != 2 || waveform.preferredHeight() != stereoHeight)
        return 1;
    waveform.resetTimeline();
    if (waveform.laneCount() != 2 || waveform.preferredHeight() != stereoHeight)
        return 1;
    waveform.setPeaks({});
    if (waveform.laneCount() != 2 || waveform.preferredHeight() != stereoHeight)
        return 1;
    // The opened stream reports its channel count before the peaks are ready,
    // so a channel change lands with the file open instead of after decoding.
    stereo.channels = 1;
    waveform.setPeaks(stereo);
    if (waveform.laneCount() != 1)
        return 1;
    waveform.resetTimeline();
    waveform.setChannelCount(2);
    if (waveform.laneCount() != 2 || waveform.preferredHeight() != stereoHeight)
        return 1;
    waveform.setChannelCount(2);
    if (waveform.laneCount() != 2)
        return 1;

    // The ruler is a font-derived band now: raising the interface font has to
    // grow it (and the canvas minimum) instead of clipping the time row.
    const int normalRuler = waveform.rulerHeight();
    QFont large = waveform.font();
    large.setPointSize(40);
    waveform.setFont(large);
    if (waveform.rulerHeight() <= normalRuler
        || waveform.preferredHeight() != waveform.rulerHeight() + 2 * 80
        || waveform.minimumCanvasHeight() != qMax(somium::WaveformView::minCanvasHeight,
                                                  waveform.rulerHeight() + somium::WaveformView::minLaneHeight))
        return 1;
    return 0;
}
