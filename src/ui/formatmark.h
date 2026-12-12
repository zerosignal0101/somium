#pragma once

#include "ui/filemodel.h"

#include <QColor>
#include <QString>

class QPainter;
class QPoint;

namespace somium {

struct ThemeTokens;

// The mark in front of every file name reads on two axes that never depend on
// each other: the silhouette carries the channel topology and the fill pattern
// carries the media family, so a reader who cannot separate the category hues
// still gets lossless, lossy, MIDI, video and special apart. The drawing lives
// here because the table and the reference behind Help → Marks must paint the
// same mark; a legend that drifts from the table is worse than no legend.
QColor formatMarkColor(FormatCategory category, const ThemeTokens *theme, const QColor &fallback);
void drawFormatMark(QPainter *painter, const QPoint &center, ChannelTopology topology,
                    FormatCategory category, const QColor &color, const QColor &paper);
// The names and the one-line explanations the legend prints beside each mark.
QString channelTopologyName(ChannelTopology topology);
QString channelTopologySummary(ChannelTopology topology);
QString formatCategoryName(FormatCategory category);
QString formatCategorySummary(FormatCategory category);

} // namespace somium
