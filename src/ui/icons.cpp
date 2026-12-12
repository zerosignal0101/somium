#include "ui/icons.h"

#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPolygonF>
#include <QIconEngine>
#include <QHash>

#include <algorithm>
#include <array>
#include <cmath>

namespace somium {
namespace {

const QColor kBaseBg(0x14, 0x18, 0x1F);
const QColor kBaseStroke(0x26, 0x2E, 0x3B);
const QColor kBarNeutral(0xE6, 0xEA, 0xF0);
const QColor kCursorTeal(0x2C, 0xC9, 0xA8);
const QColor kScanCyan(0x38, 0x98, 0xEC);

QPixmap renderAppLod(int logicalSize, qreal dpr)
{
    const int px = qRound(logicalSize * dpr);
    QPixmap pixmap(px, px);
    pixmap.fill(Qt::transparent);
    pixmap.setDevicePixelRatio(dpr);

    QPainter p(&pixmap);
    if (logicalSize <= 24) {
        // Small LOD (16 / 20 / 24 px): 3 integer-pixel-aligned bars, zero subpixel mud
        p.setRenderHint(QPainter::Antialiasing, false);
        const int pad = logicalSize >= 20 ? 1 : 0;
        const int box = logicalSize - 2 * pad;
        p.fillRect(pad, pad, box, box, kBaseBg);
        p.setPen(QPen(kBaseStroke, 1));
        p.setBrush(Qt::NoBrush);
        p.drawRect(pad, pad, box - 1, box - 1);

        const int barW = logicalSize >= 22 ? 3 : 2;
        const int gap = logicalSize >= 22 ? 3 : 2;
        const int totalW = 3 * barW + 2 * gap;
        const int startX = (logicalSize - totalW) / 2;

        // Left high bar, center full playhead cursor, right low bar
        const int centerTop = pad + 2;
        const int centerH = box - 4;
        const int sideH = qMax(4, box / 2);
        const int leftTop = pad + 3;
        const int rightTop = pad + box - 3 - sideH;

        p.fillRect(startX, leftTop, barW, sideH, kBarNeutral);
        p.fillRect(startX + barW + gap, centerTop, barW, centerH, kCursorTeal);
        p.fillRect(startX + 2 * (barW + gap), rightTop, barW, sideH, kBarNeutral);
    } else if (logicalSize <= 48) {
        // Medium LOD (32 / 48 px): 5 integer-aligned bars without micro top triangle
        p.setRenderHint(QPainter::Antialiasing, true);
        const qreal margin = logicalSize * (80.0 / 1024.0);
        const qreal side = logicalSize - 2 * margin;
        const qreal radius = side * (184.0 / 864.0);
        p.setPen(QPen(kBaseStroke, 1.0));
        p.setBrush(kBaseBg);
        p.drawRoundedRect(QRectF(margin + 0.5, margin + 0.5, side - 1.0, side - 1.0), radius, radius);

        p.setRenderHint(QPainter::Antialiasing, false);
        const int barW = logicalSize >= 48 ? 4 : 2;
        const int gap = logicalSize >= 48 ? 3 : 2;
        const int totalW = 5 * barW + 4 * gap;
        const int x0 = (logicalSize - totalW) / 2;
        const auto yOf = [logicalSize](double norm) { return qRound(norm * logicalSize); };

        const std::array<std::tuple<int, int, QColor>, 5> bars{{
            {yOf(0.375), yOf(0.22), kBarNeutral},
            {yOf(0.265), yOf(0.36), kBarNeutral},
            {yOf(0.220), yOf(0.56), kCursorTeal},
            {yOf(0.375), yOf(0.36), kBarNeutral},
            {yOf(0.405), yOf(0.22), kBarNeutral},
        }};
        for (int i = 0; i < 5; ++i) {
            const auto &[y, h, color] = bars[i];
            p.fillRect(x0 + i * (barW + gap), y, barW, qMax(3, h), color);
        }
    } else {
        // Large LOD (64 / 128 / 256 px): exact 1024x1024 master SVG geometry
        p.setRenderHint(QPainter::Antialiasing, true);
        p.scale(logicalSize / 1024.0, logicalSize / 1024.0);

        p.setPen(QPen(kBaseStroke, 16.0));
        p.setBrush(kBaseBg);
        p.drawRoundedRect(QRectF(80, 80, 864, 864), 184, 184);

        p.setPen(Qt::NoPen);
        p.setBrush(kBarNeutral);
        p.drawRoundedRect(QRectF(262, 384, 68, 224), 10, 10);
        p.drawRoundedRect(QRectF(382, 272, 68, 368), 10, 10);
        p.drawRoundedRect(QRectF(574, 384, 68, 368), 10, 10);
        p.drawRoundedRect(QRectF(694, 416, 68, 224), 10, 10);

        p.setBrush(kCursorTeal);
        QPolygonF marker;
        marker << QPointF(486, 184) << QPointF(538, 184) << QPointF(512, 216);
        p.drawPolygon(marker);
        p.drawRoundedRect(QRectF(478, 236, 68, 552), 10, 10);
    }
    return pixmap;
}

QPixmap renderTrayLod(int logicalSize, qreal dpr, TrayIconState state, bool darkSurface)
{
    const int px = qRound(logicalSize * dpr);
    QPixmap pixmap(px, px);
    pixmap.fill(Qt::transparent);
    pixmap.setDevicePixelRatio(dpr);

    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing, false);

    const QColor mono = darkSurface ? QColor(0xEC, 0xEF, 0xF4) : QColor(0x23, 0x27, 0x2E);
    const QColor centerColor = state == TrayIconState::Playing ? kCursorTeal : mono;

    const int barW = logicalSize >= 22 ? 3 : 2;
    const int gap = logicalSize >= 22 ? 3 : 2;
    const int totalW = 3 * barW + 2 * gap;
    const int startX = (logicalSize - totalW) / 2;

    const int bottomReserve = state == TrayIconState::Scanning ? 4 : 2;
    const int usableH = logicalSize - 2 - bottomReserve;
    const int centerTop = 1;
    const int sideH = qMax(4, (usableH * 2) / 3);
    const int leftTop = 2;
    const int rightTop = centerTop + usableH - sideH;

    p.fillRect(startX, leftTop, barW, sideH, mono);
    p.fillRect(startX + barW + gap, centerTop, barW, usableH, centerColor);
    p.fillRect(startX + 2 * (barW + gap), rightTop, barW, sideH, mono);

    if (state == TrayIconState::Scanning) {
        const int lineW = totalW + 2;
        const int lineX = (logicalSize - lineW) / 2;
        p.fillRect(lineX, logicalSize - 2, lineW, 2, kScanCyan);
    }
    return pixmap;
}

QPixmap renderUiIcon(UiIcon kind, const QColor &color, int size, qreal dpr, bool filled)
{
    const int px = qRound(size * dpr);
    QPixmap pixmap(px, px);
    pixmap.fill(Qt::transparent);
    pixmap.setDevicePixelRatio(dpr);

    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing, true);
    // Normalize drawing into 16x16 coordinate space (safe drawing area 2..14)
    p.scale(size / 16.0, size / 16.0);

    QPen stroke(color, 1.5, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin);
    p.setPen(stroke);
    p.setBrush(Qt::NoBrush);

    switch (kind) {
    case UiIcon::Play: {
        QPolygonF tri;
        tri << QPointF(4.2, 3.0) << QPointF(13.0, 8.0) << QPointF(4.2, 13.0);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawPolygon(tri);
        break;
    }
    case UiIcon::Pause: {
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawRect(QRectF(4.0, 3.2, 2.8, 9.6));
        p.drawRect(QRectF(9.2, 3.2, 2.8, 9.6));
        break;
    }
    case UiIcon::Stop: {
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawRect(QRectF(4.0, 4.0, 8.0, 8.0));
        break;
    }
    case UiIcon::SkipPrevious: {
        // Filled pointing triangle against a bar, like the play glyph.
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        QPolygonF tri;
        tri << QPointF(12.6, 2.8) << QPointF(5.2, 8.0) << QPointF(12.6, 13.2);
        p.drawPolygon(tri);
        p.drawRect(QRectF(3.0, 2.8, 1.6, 10.4));
        break;
    }
    case UiIcon::SkipNext: {
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        QPolygonF tri;
        tri << QPointF(3.4, 2.8) << QPointF(10.8, 8.0) << QPointF(3.4, 13.2);
        p.drawPolygon(tri);
        p.drawRect(QRectF(11.4, 2.8, 1.6, 10.4));
        break;
    }
    case UiIcon::Speaker: {
        QPainterPath cone;
        cone.moveTo(2.4, 6.0);
        cone.lineTo(5.0, 6.0);
        cone.lineTo(8.2, 3.2);
        cone.lineTo(8.2, 12.8);
        cone.lineTo(5.0, 10.0);
        cone.lineTo(2.4, 10.0);
        cone.closeSubpath();
        if (filled) {
            p.setPen(Qt::NoPen);
            p.setBrush(color);
            p.drawPath(cone);
            p.setPen(stroke);
            p.setBrush(Qt::NoBrush);
        } else {
            p.drawPath(cone);
        }
        p.drawLine(QPointF(10.4, 6.2), QPointF(10.4, 9.8));
        p.drawLine(QPointF(12.8, 4.6), QPointF(12.8, 11.4));
        break;
    }
    case UiIcon::SpeakerMuted: {
        QPainterPath cone;
        cone.moveTo(2.4, 6.0);
        cone.lineTo(5.0, 6.0);
        cone.lineTo(8.2, 3.2);
        cone.lineTo(8.2, 12.8);
        cone.lineTo(5.0, 10.0);
        cone.lineTo(2.4, 10.0);
        cone.closeSubpath();
        p.drawPath(cone);
        p.drawLine(QPointF(10.6, 6.0), QPointF(13.8, 10.0));
        p.drawLine(QPointF(13.8, 6.0), QPointF(10.6, 10.0));
        break;
    }
    case UiIcon::Loop: {
        // The checked state thickens the marks; the hue change alone would hide
        // the state from a reader who cannot separate the two fills.
        if (filled)
            p.setPen(QPen(color, 2.4, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
        p.drawLine(QPointF(3.0, 5.2), QPointF(11.6, 5.2));
        p.drawLine(QPointF(11.6, 5.2), QPointF(11.6, 7.6));
        p.drawLine(QPointF(9.6, 3.2), QPointF(11.8, 5.2));
        p.drawLine(QPointF(9.6, 7.2), QPointF(11.8, 5.2));

        p.drawLine(QPointF(13.0, 10.8), QPointF(4.4, 10.8));
        p.drawLine(QPointF(4.4, 10.8), QPointF(4.4, 8.4));
        p.drawLine(QPointF(6.4, 8.8), QPointF(4.2, 10.8));
        p.drawLine(QPointF(6.4, 12.8), QPointF(4.2, 10.8));
        break;
    }
    case UiIcon::Record: {
        if (filled) {
            p.setPen(Qt::NoPen);
            p.setBrush(color);
            p.drawEllipse(QPointF(8.0, 8.0), 4.4, 4.4);
        } else {
            p.drawEllipse(QPointF(8.0, 8.0), 4.6, 4.6);
            p.setPen(Qt::NoPen);
            p.setBrush(color);
            p.drawEllipse(QPointF(8.0, 8.0), 2.1, 2.1);
        }
        break;
    }
    case UiIcon::Monitor: {
        // Speaker cone + acoustic arcs (crisp rectilinear)
        QPainterPath cone;
        cone.moveTo(2.5, 6.2);
        cone.lineTo(5.2, 6.2);
        cone.lineTo(8.5, 3.5);
        cone.lineTo(8.5, 12.5);
        cone.lineTo(5.2, 9.8);
        cone.lineTo(2.5, 9.8);
        cone.closeSubpath();
        if (filled) {
            p.setBrush(color);
            p.setPen(Qt::NoPen);
            p.drawPath(cone);
            p.setPen(stroke);
            p.setBrush(Qt::NoBrush);
        } else {
            p.drawPath(cone);
        }
        p.drawLine(QPointF(10.8, 5.6), QPointF(10.8, 10.4));
        p.drawLine(QPointF(13.2, 4.0), QPointF(13.2, 12.0));
        break;
    }
    case UiIcon::PitchSpeed: {
        // Two precision sliders
        if (filled)
            p.setPen(QPen(color, 2.2, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
        p.drawLine(QPointF(2.5, 5.2), QPointF(13.5, 5.2));
        p.drawLine(QPointF(2.5, 10.8), QPointF(13.5, 10.8));
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawRect(QRectF(5.0, 3.2, 2.6, 4.0));
        p.drawRect(QRectF(9.2, 8.8, 2.6, 4.0));
        break;
    }
    case UiIcon::Waveform: {
        p.drawLine(QPointF(2.5, 8.0), QPointF(13.5, 8.0));
        p.drawLine(QPointF(4.0, 5.5), QPointF(4.0, 10.5));
        p.drawLine(QPointF(6.5, 3.0), QPointF(6.5, 13.0));
        p.drawLine(QPointF(9.5, 4.2), QPointF(9.5, 11.8));
        p.drawLine(QPointF(12.0, 6.0), QPointF(12.0, 10.0));
        break;
    }
    case UiIcon::Spectrum: {
        p.drawLine(QPointF(2.5, 13.0), QPointF(13.5, 13.0));
        p.drawLine(QPointF(4.0, 13.0), QPointF(4.0, 7.5));
        p.drawLine(QPointF(6.6, 13.0), QPointF(6.6, 4.0));
        p.drawLine(QPointF(9.4, 13.0), QPointF(9.4, 6.2));
        p.drawLine(QPointF(12.0, 13.0), QPointF(12.0, 9.2));
        break;
    }
    case UiIcon::MusicalSpectrum: {
        // Stepped bar / piano-scale histogram
        p.drawRect(QRectF(2.5, 3.0, 11.0, 10.0));
        p.drawLine(QPointF(6.2, 3.0), QPointF(6.2, 13.0));
        p.drawLine(QPointF(9.8, 3.0), QPointF(9.8, 13.0));
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawRect(QRectF(5.0, 3.0, 2.4, 5.6));
        p.drawRect(QRectF(8.6, 3.0, 2.4, 5.6));
        break;
    }
    case UiIcon::Folder: {
        QPainterPath path;
        path.moveTo(2.2, 4.0);
        path.lineTo(6.4, 4.0);
        path.lineTo(7.8, 5.5);
        path.lineTo(13.8, 5.5);
        path.lineTo(13.8, 12.4);
        path.lineTo(2.2, 12.4);
        path.closeSubpath();
        p.drawPath(path);
        break;
    }
    case UiIcon::Sidebar: {
        // Panel glyph: the frame reads as the window, the rail as the sidebar.
        // The rail fills while the sidebar is on, so the state survives without
        // a colour change or a lit background.
        p.drawRect(QRectF(2.5, 3.5, 11.0, 9.0));
        if (filled) {
            p.setPen(Qt::NoPen);
            p.setBrush(color);
            p.drawRect(QRectF(3.3, 4.3, 3.0, 7.4));
            p.setPen(stroke);
            p.setBrush(Qt::NoBrush);
        }
        p.drawLine(QPointF(7.6, 3.5), QPointF(7.6, 12.5));
        break;
    }
    case UiIcon::Search: {
        p.drawEllipse(QPointF(6.8, 6.8), 4.0, 4.0);
        p.drawLine(QPointF(9.8, 9.8), QPointF(13.5, 13.5));
        break;
    }
    case UiIcon::Global: {
        // Precision database / library index stack. Checked fills the stack.
        if (filled) {
            p.setPen(Qt::NoPen);
            p.setBrush(color);
        }
        p.drawRect(QRectF(3.0, 3.0, 10.0, 3.0));
        p.drawRect(QRectF(3.0, 6.8, 10.0, 3.0));
        p.drawRect(QRectF(3.0, 10.6, 10.0, 2.6));
        break;
    }
    case UiIcon::Dim: {
        // Contrast split box (matched bright vs dimmed); checked goes solid.
        if (filled) {
            p.setPen(Qt::NoPen);
            p.setBrush(color);
            p.drawRect(QRectF(2.8, 3.2, 10.4, 9.6));
            break;
        }
        p.drawRect(QRectF(2.8, 3.2, 10.4, 9.6));
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawRect(QRectF(2.8, 3.2, 5.2, 9.6));
        break;
    }
    case UiIcon::Facets: {
        QPainterPath funnel;
        funnel.moveTo(2.5, 3.2);
        funnel.lineTo(13.5, 3.2);
        funnel.lineTo(9.4, 8.2);
        funnel.lineTo(9.4, 12.8);
        funnel.lineTo(6.6, 11.4);
        funnel.lineTo(6.6, 8.2);
        funnel.closeSubpath();
        if (filled) {
            p.setPen(Qt::NoPen);
            p.setBrush(color);
        }
        p.drawPath(funnel);
        break;
    }
    case UiIcon::Favorites: {
        QPolygonF star;
        constexpr double pi = 3.14159265358979323846;
        for (int i = 0; i < 10; ++i) {
            const double r = (i % 2 == 0) ? 5.6 : 2.5;
            const double angle = -pi / 2.0 + i * pi / 5.0;
            star << QPointF(8.0 + r * std::cos(angle), 8.2 + r * std::sin(angle));
        }
        if (filled) {
            p.setPen(Qt::NoPen);
            p.setBrush(color);
        }
        p.drawPolygon(star);
        break;
    }
    case UiIcon::SavedSearch: {
        QPainterPath mark;
        mark.moveTo(4.0, 2.8);
        mark.lineTo(12.0, 2.8);
        mark.lineTo(12.0, 13.2);
        mark.lineTo(8.0, 10.2);
        mark.lineTo(4.0, 13.2);
        mark.closeSubpath();
        if (filled) {
            p.setPen(Qt::NoPen);
            p.setBrush(color);
        }
        p.drawPath(mark);
        break;
    }
    case UiIcon::Copy: {
        p.drawRect(QRectF(5.5, 5.5, 7.5, 7.5));
        p.drawLine(QPointF(3.0, 10.5), QPointF(3.0, 3.0));
        p.drawLine(QPointF(3.0, 3.0), QPointF(10.5, 3.0));
        break;
    }
    case UiIcon::SearchPlus: {
        p.drawEllipse(QPointF(6.5, 6.5), 3.7, 3.7);
        p.drawLine(QPointF(9.3, 9.3), QPointF(13.2, 13.2));
        p.drawLine(QPointF(4.8, 6.5), QPointF(8.2, 6.5));
        p.drawLine(QPointF(6.5, 4.8), QPointF(6.5, 8.2));
        break;
    }
    case UiIcon::Check: {
        p.drawLine(QPointF(3.0, 8.2), QPointF(6.4, 11.6));
        p.drawLine(QPointF(6.4, 11.6), QPointF(13.2, 4.4));
        break;
    }
    case UiIcon::Alert: {
        // Solid triangle with the stem and dot cut out of the fill, so the mark
        // still reads on a badge that is already red.
        QPolygonF triangle;
        triangle << QPointF(8.0, 2.4) << QPointF(14.4, 13.6) << QPointF(1.6, 13.6);
        p.setPen(filled ? Qt::NoPen : stroke);
        p.setBrush(filled ? QBrush(color) : QBrush(Qt::NoBrush));
        p.drawPolygon(triangle);
        if (filled) {
            p.setCompositionMode(QPainter::CompositionMode_Clear);
            p.fillRect(QRectF(7.2, 6.0, 1.6, 4.2), Qt::black);
            p.fillRect(QRectF(7.2, 11.2, 1.6, 1.6), Qt::black);
            p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        } else {
            p.drawLine(QPointF(8.0, 6.4), QPointF(8.0, 10.0));
            p.setPen(Qt::NoPen);
            p.setBrush(color);
            p.drawRect(QRectF(7.4, 11.2, 1.2, 1.2));
        }
        break;
    }
    case UiIcon::Close: {
        p.drawLine(QPointF(4.2, 4.2), QPointF(11.8, 11.8));
        p.drawLine(QPointF(11.8, 4.2), QPointF(4.2, 11.8));
        break;
    }
    case UiIcon::ScanDetail: {
        // Three horizontal lines with tick dots
        p.drawLine(QPointF(5.4, 4.2), QPointF(13.5, 4.2));
        p.drawLine(QPointF(5.4, 8.0), QPointF(13.5, 8.0));
        p.drawLine(QPointF(5.4, 11.8), QPointF(13.5, 11.8));
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawRect(QRectF(2.4, 3.4, 1.8, 1.8));
        p.drawRect(QRectF(2.4, 7.1, 1.8, 1.8));
        p.drawRect(QRectF(2.4, 10.9, 1.8, 1.8));
        break;
    }
    case UiIcon::ScanCache: {
        // Database cylinder with embedded lightning bolt
        p.drawEllipse(QRectF(2.5, 2.5, 8.0, 2.8));
        p.drawLine(QPointF(2.5, 3.9), QPointF(2.5, 11.8));
        p.drawLine(QPointF(10.5, 3.9), QPointF(10.5, 7.2));
        p.drawArc(QRectF(2.5, 10.4, 8.0, 2.8), 180 * 16, 180 * 16);
        // Lightning bolt
        QPainterPath bolt;
        bolt.moveTo(12.2, 6.2);
        bolt.lineTo(9.2, 10.0);
        bolt.lineTo(11.4, 10.0);
        bolt.lineTo(10.0, 14.0);
        bolt.lineTo(13.8, 9.2);
        bolt.lineTo(11.5, 9.2);
        bolt.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawPath(bolt);
        break;
    }
    case UiIcon::ScanBullet: {
        // High-speed single arrow piercing horizontal line
        p.drawLine(QPointF(2.2, 8.0), QPointF(13.0, 8.0));
        p.drawLine(QPointF(9.4, 4.4), QPointF(13.2, 8.0));
        p.drawLine(QPointF(9.4, 11.6), QPointF(13.2, 8.0));
        p.drawLine(QPointF(2.2, 5.0), QPointF(5.2, 5.0));
        p.drawLine(QPointF(2.2, 11.0), QPointF(5.2, 11.0));
        break;
    }
    case UiIcon::NavigateBack: {
        p.drawLine(QPointF(3.2, 8.0), QPointF(13.2, 8.0));
        p.drawLine(QPointF(7.4, 4.2), QPointF(3.2, 8.0));
        p.drawLine(QPointF(7.4, 11.8), QPointF(3.2, 8.0));
        break;
    }
    case UiIcon::NavigateForward: {
        p.drawLine(QPointF(2.8, 8.0), QPointF(12.8, 8.0));
        p.drawLine(QPointF(8.6, 4.2), QPointF(12.8, 8.0));
        p.drawLine(QPointF(8.6, 11.8), QPointF(12.8, 8.0));
        break;
    }
    case UiIcon::NavigateUp: {
        p.drawLine(QPointF(8.0, 13.2), QPointF(8.0, 3.2));
        p.drawLine(QPointF(4.2, 7.0), QPointF(8.0, 3.2));
        p.drawLine(QPointF(11.8, 7.0), QPointF(8.0, 3.2));
        break;
    }
    case UiIcon::Clock: {
        p.drawEllipse(QPointF(8.0, 8.0), 5.4, 5.4);
        p.drawLine(QPointF(8.0, 4.8), QPointF(8.0, 8.2));
        p.drawLine(QPointF(8.0, 8.2), QPointF(10.6, 9.8));
        break;
    }
    case UiIcon::WindowMove: {
        p.drawLine(QPointF(8.0, 2.5), QPointF(8.0, 13.5));
        p.drawLine(QPointF(2.5, 8.0), QPointF(13.5, 8.0));
        p.drawLine(QPointF(6.2, 4.3), QPointF(8.0, 2.5));
        p.drawLine(QPointF(9.8, 4.3), QPointF(8.0, 2.5));
        p.drawLine(QPointF(6.2, 11.7), QPointF(8.0, 13.5));
        p.drawLine(QPointF(9.8, 11.7), QPointF(8.0, 13.5));
        p.drawLine(QPointF(4.3, 6.2), QPointF(2.5, 8.0));
        p.drawLine(QPointF(4.3, 9.8), QPointF(2.5, 8.0));
        p.drawLine(QPointF(11.7, 6.2), QPointF(13.5, 8.0));
        p.drawLine(QPointF(11.7, 9.8), QPointF(13.5, 8.0));
        break;
    }
    case UiIcon::WindowMin: {
        p.drawLine(QPointF(3.5, 11.5), QPointF(12.5, 11.5));
        break;
    }
    case UiIcon::WindowMax: {
        p.drawRect(QRectF(3.5, 3.5, 9.0, 9.0));
        break;
    }
    case UiIcon::WindowRestore: {
        p.drawRect(QRectF(3.5, 5.5, 7.0, 7.0));
        p.drawLine(QPointF(5.5, 5.5), QPointF(5.5, 3.5));
        p.drawLine(QPointF(5.5, 3.5), QPointF(12.5, 3.5));
        p.drawLine(QPointF(12.5, 3.5), QPointF(12.5, 10.5));
        p.drawLine(QPointF(12.5, 10.5), QPointF(10.5, 10.5));
        break;
    }
    case UiIcon::WindowClose: {
        p.drawLine(QPointF(3.8, 3.8), QPointF(12.2, 12.2));
        p.drawLine(QPointF(12.2, 3.8), QPointF(3.8, 12.2));
        break;
    }
    case UiIcon::Float: {
        // Panel with an arrow leaving its corner: undock into its own window.
        p.drawRect(QRectF(2.6, 6.4, 7.0, 7.0));
        p.drawLine(QPointF(8.4, 8.2), QPointF(13.4, 3.2));
        p.drawLine(QPointF(9.4, 3.2), QPointF(13.4, 3.2));
        p.drawLine(QPointF(13.4, 3.2), QPointF(13.4, 7.2));
        break;
    }
    case UiIcon::Dock: {
        // Panel with an arrow returning into it: dock back to the main window.
        p.drawRect(QRectF(2.6, 2.6, 10.8, 10.8));
        p.drawLine(QPointF(12.4, 3.6), QPointF(7.6, 8.4));
        p.drawLine(QPointF(9.8, 8.4), QPointF(7.6, 8.4));
        p.drawLine(QPointF(7.6, 6.2), QPointF(7.6, 8.4));
        break;
    }
    }
    return pixmap;
}

// QIcon normally stores a fixed set of raster sizes and smooth-scales when the
// widget asks for something else, which turns a 14 px glyph into a soft 16 px
// one on high-DPI screens. UI glyphs are vector drawings, so render them at the
// exact pixel size Qt requests instead.
class UiIconEngine final : public QIconEngine
{
public:
    UiIconEngine(UiIcon kind, QColor color, bool filled)
        : kind_(kind), color_(color), filled_(filled)
    {
    }

    QIconEngine *clone() const override { return new UiIconEngine(*this); }

    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state, qreal scale) override
    {
        Q_UNUSED(mode)
        Q_UNUSED(state)
        const int logical = qMax(1, size.width());
        const int px = qMax(1, qRound(logical * scale));
        auto it = cache_.constFind(px);
        if (it == cache_.constEnd())
            it = cache_.insert(px, renderUiIcon(kind_, color_, px, 1.0, filled_));
        QPixmap pixmap = it.value();
        pixmap.setDevicePixelRatio(qreal(px) / logical);
        return pixmap;
    }

    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }

    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State state) override
    {
        if (rect.isEmpty())
            return;
        const qreal dpr = painter->device() ? painter->device()->devicePixelRatio() : 1.0;
        painter->drawPixmap(rect, scaledPixmap(rect.size(), mode, state, dpr));
    }

    QSize actualSize(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        Q_UNUSED(mode)
        Q_UNUSED(state)
        return size;
    }

private:
    UiIcon kind_;
    QColor color_;
    bool filled_;
    mutable QHash<int, QPixmap> cache_;
};

} // namespace

QIcon appIcon()
{
    QIcon icon;
    for (int size : {16, 20, 24, 32, 48, 64, 128, 256}) {
        icon.addPixmap(renderAppLod(size, 1.0));
        if (size <= 64)
            icon.addPixmap(renderAppLod(size, 2.0));
    }
    return icon;
}

QIcon trayIcon(TrayIconState state, bool darkSurface)
{
    QIcon icon;
    for (int size : {16, 22}) {
        icon.addPixmap(renderTrayLod(size, 1.0, state, darkSurface));
        icon.addPixmap(renderTrayLod(size, 2.0, state, darkSurface));
    }
    return icon;
}

QIcon uiIcon(UiIcon kind, const QColor &color, int size, bool filled)
{
    Q_UNUSED(size)
    return QIcon(new UiIconEngine(kind, color, filled));
}

} // namespace somium
