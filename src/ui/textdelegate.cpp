#include "ui/textdelegate.h"

#include "ui/filefiltermodel.h"
#include "ui/filemodel.h"
#include "ui/formatmark.h"
#include "ui/typography.h"

#include <QApplication>
#include <QHeaderView>
#include <QList>
#include <QPainter>
#include <QPolygonF>
#include <QRectF>
#include <QStyle>
#include <QTableView>

namespace somium {
namespace {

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
        QColor symbolColor = formatMarkColor(category, theme_, index.data(FileModel::categoryRole).value<QColor>());
        if (symbolColor.isValid()) {
            if (dimmed && !selected && theme_)
                symbolColor = theme_->textDimmed;
            const auto topoVar = index.data(FileModel::channelTopologyRole);
            const auto topology = topoVar.isValid()
                ? static_cast<ChannelTopology>(topoVar.toInt()) : ChannelTopology::Unknown;
            const QPoint center(option.rect.left() + leftOffset + 8, option.rect.center().y() + 1);
            drawFormatMark(painter, center, topology, category, symbolColor, bg);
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
