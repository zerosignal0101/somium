#include "ui/formatmark.h"

#include "ui/theme.h"

#include <QCoreApplication>
#include <QPainter>
#include <QRectF>

namespace somium {
namespace {

enum class MarkPattern
{
    Solid,
    Hollow,
    Slotted,
    Notched,
    Cored,
};

MarkPattern patternFor(FormatCategory category)
{
    switch (category) {
    case FormatCategory::Lossless: return MarkPattern::Solid;
    case FormatCategory::Lossy: return MarkPattern::Hollow;
    case FormatCategory::Midi: return MarkPattern::Slotted;
    case FormatCategory::Video: return MarkPattern::Notched;
    case FormatCategory::Special: return MarkPattern::Cored;
    case FormatCategory::Unknown: break;
    }
    return MarkPattern::Solid;
}

QString translate(const char *text)
{
    return QCoreApplication::translate("FormatMark", text);
}

} // namespace

QColor formatMarkColor(FormatCategory category, const ThemeTokens *theme, const QColor &fallback)
{
    if (!theme)
        return fallback;
    switch (category) {
    case FormatCategory::Lossless: return theme->formatLossless;
    case FormatCategory::Lossy: return theme->formatLossy;
    case FormatCategory::Midi: return theme->formatMidi;
    case FormatCategory::Video: return theme->formatVideo;
    case FormatCategory::Special: return theme->formatSpecial;
    case FormatCategory::Unknown: return {};
    }
    return fallback;
}

void drawFormatMark(QPainter *painter, const QPoint &center, ChannelTopology topology,
                    FormatCategory category, const QColor &color, const QColor &paper)
{
    // Normalised into an 8x8 slot centred on the 16x16 mark slot. The caller
    // may scale the painter, so every part stays in this logical space.
    const QRectF slot(center.x() - 4, center.y() - 4, 8, 8);
    const auto box = [&slot](qreal x, qreal y, qreal width, qreal height) {
        return QRectF(slot.left() + x, slot.top() + y, width, height);
    };

    QList<QRectF> parts;
    switch (topology) {
    case ChannelTopology::Mono: parts.append(box(2, 2, 4, 4)); break;
    case ChannelTopology::Stereo: parts.append(box(0, 0, 8, 8)); break;
    case ChannelTopology::Multichannel:
        parts << box(0, 0, 3, 3) << box(5, 0, 3, 3) << box(0, 5, 3, 3) << box(5, 5, 3, 3);
        break;
    case ChannelTopology::Stems:
        parts << box(0, 0, 8, 1) << box(0, 2, 8, 1) << box(0, 4, 8, 1) << box(0, 6, 8, 1);
        break;
    case ChannelTopology::Unknown: parts.append(box(1, 1, 6, 6)); break;
    }

    const auto pattern = patternFor(category);
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, false);
    for (const auto &part : parts) {
        // A single-pixel band cannot be hollowed out, so it keeps its weight.
        if (pattern == MarkPattern::Hollow && part.width() > 1.0 && part.height() > 1.0) {
            painter->setPen(QPen(color, 1));
            painter->setBrush(Qt::NoBrush);
            painter->drawRect(part.adjusted(0, 0, -1, -1));
        } else {
            painter->setPen(Qt::NoPen);
            painter->setBrush(color);
            painter->fillRect(part, color);
        }
    }

    QRectF bounds = parts.isEmpty() ? slot : parts.first();
    for (const auto &part : std::as_const(parts))
        bounds = bounds.united(part);

    switch (pattern) {
    case MarkPattern::Slotted:
        painter->fillRect(QRectF(bounds.left(), bounds.top() + qRound(bounds.height() / 2.0) - 0.5,
                                 bounds.width(), 1),
                          paper);
        break;
    case MarkPattern::Notched:
        painter->fillRect(QRectF(bounds.right() - 1.5, bounds.top(), 2, 2), paper);
        break;
    case MarkPattern::Cored:
        painter->fillRect(QRectF(bounds.center().x() - 1, bounds.center().y() - 1, 2, 2), color);
        break;
    case MarkPattern::Solid:
    case MarkPattern::Hollow:
        break;
    }
    painter->restore();
}

QString channelTopologyName(ChannelTopology topology)
{
    switch (topology) {
    case ChannelTopology::Mono: return translate("Mono");
    case ChannelTopology::Stereo: return translate("Stereo");
    case ChannelTopology::Multichannel: return translate("Multichannel");
    case ChannelTopology::Stems: return translate("Stems");
    case ChannelTopology::Unknown: return translate("Unknown");
    }
    return {};
}

QString channelTopologySummary(ChannelTopology topology)
{
    switch (topology) {
    case ChannelTopology::Mono:
        return translate("One small square: a single channel.");
    case ChannelTopology::Stereo:
        return translate("One full square: a left and a right channel.");
    case ChannelTopology::Multichannel:
        return translate("Four squares: more than two channels, kept in their source order.");
    case ChannelTopology::Stems:
        return translate("Four bars: a stem bundle, one lane per stem.");
    case ChannelTopology::Unknown:
        return translate("One box without a pattern: the channel count has not been read yet.");
    }
    return {};
}

QString formatCategoryName(FormatCategory category)
{
    switch (category) {
    case FormatCategory::Lossless: return translate("Lossless");
    case FormatCategory::Lossy: return translate("Lossy");
    case FormatCategory::Midi: return translate("MIDI and modules");
    case FormatCategory::Video: return translate("Video audio");
    case FormatCategory::Special: return translate("Special");
    case FormatCategory::Unknown: return translate("Unknown");
    }
    return {};
}

QString formatCategorySummary(FormatCategory category)
{
    switch (category) {
    case FormatCategory::Lossless:
        return translate("Filled mark: WAV, BWF, FLAC, AIFF, ALAC, WavPack, APE and TTA.");
    case FormatCategory::Lossy:
        return translate("Hollow mark: MP3, Ogg, Opus, AAC, M4A and WMA.");
    case FormatCategory::Midi:
        return translate("Slotted mark: MIDI files and tracker modules (MOD, XM, IT, S3M).");
    case FormatCategory::Video:
        return translate("Notched mark: the audio track of an MP4, MKV or WebM file.");
    case FormatCategory::Special:
        return translate("Cored mark: REX loops and DSD files, which follow their own rules.");
    case FormatCategory::Unknown:
        return translate("No mark: the format has not been classified yet.");
    }
    return {};
}

} // namespace somium
