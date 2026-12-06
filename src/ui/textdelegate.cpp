#include "ui/textdelegate.h"

#include "ui/filefiltermodel.h"
#include "ui/filemodel.h"
#include "ui/typography.h"

#include <QApplication>
#include <QHeaderView>
#include <QPainter>
#include <QPolygonF>
#include <QStyle>
#include <QTableView>

namespace somium {
namespace {

QColor categoryColor(FormatCategory category, const ThemeTokens *theme, const QColor &fallback)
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

void drawTopologySymbol(QPainter *painter, const QPoint &center, ChannelTopology topology, const QColor &color)
{
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, false);
    switch (topology) {
    case ChannelTopology::Mono:
        // Centered 4x4 px solid square
        painter->fillRect(QRect(center.x() - 2, center.y() - 2, 4, 4), color);
        break;
    case ChannelTopology::Stereo:
        // Centered 8x8 px solid square
        painter->fillRect(QRect(center.x() - 4, center.y() - 4, 8, 8), color);
        break;
    case ChannelTopology::Multichannel:
        // 2x2 matrix of 3x3 px squares with 2px cross gap (8x8 total)
        for (int row = 0; row < 2; ++row) {
            for (int col = 0; col < 2; ++col) {
                painter->fillRect(QRect(center.x() - 4 + col * 5, center.y() - 4 + row * 5, 3, 3), color);
            }
        }
        break;
    case ChannelTopology::Stems:
        // 4 horizontal 8x1 px bars with 1px vertical gap (8x7 total)
        for (int bar = 0; bar < 4; ++bar)
            painter->fillRect(QRect(center.x() - 4, center.y() - 4 + bar * 2, 8, 1), color);
        break;
    case ChannelTopology::Unknown:
        painter->setPen(QPen(color, 1));
        painter->setBrush(Qt::NoBrush);
        painter->drawRect(QRect(center.x() - 3, center.y() - 3, 6, 6));
        break;
    }
    painter->restore();
}

void drawPlayingArrow(QPainter *painter, const QRect &slot, const QColor &color)
{
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(Qt::NoPen);
    painter->setBrush(color);
    const qreal cx = slot.center().x();
    const qreal cy = slot.center().y() + 0.5;
    QPolygonF arrow;
    arrow << QPointF(cx - 3.0, cy - 4.0) << QPointF(cx + 4.0, cy) << QPointF(cx - 3.0, cy + 4.0);
    painter->drawPolygon(arrow);
    painter->restore();
}

} // namespace

TextDelegate::TextDelegate(const Typography &typography, QSet<int> numericColumns, QObject *parent,
                           const ThemeTokens *theme)
    : QStyledItemDelegate(parent),
      typography_(typography),
      numericColumns_(std::move(numericColumns)),
      theme_(theme)
{
}

void TextDelegate::setTheme(const ThemeTokens *theme)
{
    theme_ = theme;
}

void TextDelegate::setHoveredRow(int row)
{
    hoveredRow_ = row;
}

void TextDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                         const QModelIndex &index) const
{
    QStyleOptionViewItem cell(option);
    initStyleOption(&cell, index);

    const bool selected = cell.state.testFlag(QStyle::State_Selected);
    const bool playing = index.data(FileModel::playingRole).toBool();
    const bool hovered = hoveredRow_ >= 0 && index.row() == hoveredRow_;
    const bool dimmed = index.data(FileFilterModel::dimmedRole).toBool()
        || index.data(FileModel::offlineRole).toBool();
    const bool isNameCol = index.column() == FileModel::Name;
    const bool isNumeric = FileModel::isNumericColumn(index.column())
        || numericColumns_.contains(index.column()) || index.data(numericRole).toBool();

    const QColor bg = [&] {
        if (theme_) {
            if (selected)
                return theme_->rowSelected;
            if (playing)
                return theme_->rowPlaying;
            if (hovered)
                return theme_->rowHover;
            return theme_->bgPrimary;
        }
        return selected ? cell.palette.color(QPalette::Highlight) : cell.palette.color(QPalette::Base);
    }();
    const QColor borderSubtle = theme_ ? theme_->borderSubtle : cell.palette.color(QPalette::Midlight);
    const QColor accentAudio = theme_ ? theme_->accentAudio : QColor(0x2C, 0xC9, 0xA8);

    // 1. Flat row background + crisp 1px bottom subtle hairline
    painter->fillRect(option.rect, bg);
    painter->fillRect(QRect(option.rect.left(), option.rect.bottom(), option.rect.width(), 1), borderSubtle);

    // 2. Orthogonal 2px left accent bar on the leftmost visual column of the playing row
    if (playing) {
        bool leftmost = index.column() == 0;
        if (const auto *table = qobject_cast<const QTableView *>(option.widget)) {
            if (table->horizontalHeader())
                leftmost = table->horizontalHeader()->visualIndex(index.column()) == 0;
        }
        if (leftmost)
            painter->fillRect(QRect(option.rect.left(), option.rect.top(), 2, option.rect.height()), accentAudio);
    }

    const int pad = typography_.cellPadding();
    int leftOffset = pad;

    // 3. Name column: 16x16 dual semantic encoding slot (+ crisp playing indicator when active)
    if (isNameCol && option.rect.width() >= pad + 20) {
        const auto formatVar = index.data(FileModel::formatCategoryRole);
        const auto category = formatVar.isValid()
            ? static_cast<FormatCategory>(formatVar.toInt()) : FormatCategory::Unknown;
        QColor symbolColor = categoryColor(category, theme_, index.data(FileModel::categoryRole).value<QColor>());
        if (symbolColor.isValid()) {
            if (dimmed && !selected && theme_)
                symbolColor = theme_->textDimmed;
            const auto topoVar = index.data(FileModel::channelTopologyRole);
            const auto topology = topoVar.isValid()
                ? static_cast<ChannelTopology>(topoVar.toInt()) : ChannelTopology::Unknown;
            const QPoint center(option.rect.left() + leftOffset + 8, option.rect.center().y() + 1);
            drawTopologySymbol(painter, center, topology, symbolColor);
            leftOffset += 20;
        }
        if (playing) {
            const QRect playSlot(option.rect.left() + leftOffset, option.rect.top(), 12, option.rect.height());
            drawPlayingArrow(painter, playSlot, accentAudio);
            leftOffset += 15;
        }
    }

    // 4. Font & text color hierarchy (no Bold 700 anywhere; only Regular 400 / Medium 500)
    QFont drawFont = isNumeric ? typography_.numericFont() : cell.font;
    if (playing && isNameCol && drawFont.weight() < QFont::Medium)
        drawFont.setWeight(QFont::Medium);

    QColor textColor;
    if (theme_) {
        if (dimmed && !selected)
            textColor = theme_->textDimmed;
        else if (selected || isNameCol)
            textColor = theme_->textPrimary;
        else
            textColor = theme_->textSecondary;
    } else {
        const auto group = !(cell.state & QStyle::State_Enabled) ? QPalette::Disabled
            : (cell.state & QStyle::State_Active) ? QPalette::Active : QPalette::Inactive;
        textColor = cell.palette.color(group, selected ? QPalette::HighlightedText : QPalette::Text);
    }

    const QRect textRect = option.rect.adjusted(leftOffset, 0, -pad, 0);
    if (textRect.width() <= 0)
        return;

    const QFontMetrics metrics(drawFont);
    const auto elided = metrics.elidedText(cell.text, Qt::ElideRight, textRect.width());
    const Qt::Alignment alignment = (isNumeric ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter;

    painter->save();
    painter->setClipRect(textRect, Qt::IntersectClip);
    painter->setPen(textColor);
    if (Typography::hasLocalizedGlyphs(elided)) {
        typography_.drawLocalized(*painter, textRect, elided, drawFont, alignment);
    } else {
        painter->setFont(drawFont);
        painter->drawText(textRect, alignment, elided);
    }
    painter->restore();
}

} // namespace somium
