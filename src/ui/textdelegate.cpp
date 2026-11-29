#include "ui/textdelegate.h"

#include "ui/filefiltermodel.h"
#include "ui/filemodel.h"
#include "ui/typography.h"

#include <QApplication>
#include <QPainter>
#include <QStyle>

namespace somium {

TextDelegate::TextDelegate(const Typography &typography, QSet<int> numericColumns, QObject *parent)
    : QStyledItemDelegate(parent),
      typography_(typography),
      numericColumns_(std::move(numericColumns))
{
}

void TextDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                         const QModelIndex &index) const
{
    QStyleOptionViewItem cell(option);
    initStyleOption(&cell, index);
    const auto category = index.column() == FileModel::Name ? index.data(FileModel::categoryRole) : QVariant{};
    if (category.isValid() && cell.rect.width() >= 22) {
        const int topology = index.data(FileModel::topologyRole).toInt();
        cell.rect.adjust(16, 0, 0, 0);
        const auto *style = cell.widget ? cell.widget->style() : QApplication::style();
        QStyleOptionViewItem background(option);
        initStyleOption(&background, index);
        background.text.clear();
        background.icon = {};
        style->drawControl(QStyle::CE_ItemViewItem, &background, painter, background.widget);
        const QPoint center(option.rect.left() + 9, option.rect.center().y());
        const auto color = category.value<QColor>();
        painter->save();
        painter->setPen(color);
        painter->setBrush(color);
        if (topology > 2) {
            for (int row = 0; row < 2; ++row)
                for (int column = 0; column < 2; ++column)
                    painter->fillRect(QRect(center.x() - 4 + 5 * column, center.y() - 4 + 5 * row, 4, 4), color);
        } else if (topology > 0) {
            const int radius = topology == 1 ? 2 : 4;
            painter->fillRect(QRect(center.x() - radius, center.y() - radius, 2 * radius, 2 * radius), color);
        } else {
            painter->setBrush(Qt::NoBrush);
            painter->drawRect(QRect(center.x() - 3, center.y() - 3, 6, 6));
        }
        painter->restore();
    }
    if (numericColumns_.contains(index.column()) || index.data(numericRole).toBool()) {
        cell.font = typography_.numericFont();
        cell.fontMetrics = QFontMetrics(cell.font);
    }
    if ((index.data(FileFilterModel::dimmedRole).toBool() || index.data(FileModel::offlineRole).toBool())
        && !(cell.state & QStyle::State_Selected)) {
        for (const auto group : {QPalette::Active, QPalette::Inactive}) {
            const auto foreground = cell.palette.color(group, QPalette::Text);
            const auto background = cell.palette.color(group, QPalette::Base);
            const auto mix = [](int text, int base) { return (78 * text + 22 * base) / 100; };
            cell.palette.setColor(group, QPalette::Text, QColor(mix(foreground.red(), background.red()),
                mix(foreground.green(), background.green()), mix(foreground.blue(), background.blue())));
        }
    }

    const auto *style = cell.widget ? cell.widget->style() : QApplication::style();
    if (!Typography::hasLocalizedGlyphs(cell.text)) {
        style->drawControl(QStyle::CE_ItemViewItem, &cell, painter, cell.widget);
        return;
    }

    const auto bounds = style->subElementRect(QStyle::SE_ItemViewItemText, &cell, cell.widget);
    const int margin = style->pixelMetric(QStyle::PM_FocusFrameHMargin, &cell, cell.widget) + 1;
    const QRect textRect = bounds.adjusted(margin, 0, -margin, 0);
    const auto text = cell.fontMetrics.elidedText(cell.text, cell.textElideMode, textRect.width());

    cell.text.clear();
    style->drawControl(QStyle::CE_ItemViewItem, &cell, painter, cell.widget);
    const auto group = !(cell.state & QStyle::State_Enabled) ? QPalette::Disabled
        : (cell.state & QStyle::State_Active) ? QPalette::Active : QPalette::Inactive;

    painter->save();
    painter->setClipRect(textRect, Qt::IntersectClip);
    painter->setPen(cell.palette.color(group, cell.state & QStyle::State_Selected
        ? QPalette::HighlightedText : QPalette::Text));
    const auto alignment = QStyle::visualAlignment(cell.direction, cell.displayAlignment);
    typography_.drawLocalized(*painter, textRect, text, cell.font, alignment);
    painter->restore();
}

} // namespace somium
