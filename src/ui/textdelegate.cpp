#include "ui/textdelegate.h"

#include "ui/filefiltermodel.h"
#include "ui/filemodel.h"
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

// The format mark reads on two axes that never depend on each other: the shape
// carries the channel topology, the pattern carries the media category. The hue
// stays the category colour, but a reader who cannot separate those hues still
// gets lossless (solid), lossy (hollow), MIDI (slotted), video (notched) and
// special (cored) apart.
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

void drawTopologySymbol(QPainter *painter, const QPoint &center, ChannelTopology topology,
                        MarkPattern pattern, const QColor &color, const QColor &paper)
{
    // Normalised into an 8x8 slot centred on the 16x16 mark slot.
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
            drawTopologySymbol(painter, center, topology, patternFor(category), symbolColor, bg);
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
