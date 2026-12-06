#pragma once

#include "ui/theme.h"

#include <QSet>
#include <QStyledItemDelegate>

namespace somium {

class Typography;

class TextDelegate final : public QStyledItemDelegate
{
public:
    static constexpr int numericRole = Qt::UserRole + 1;

    TextDelegate(const Typography &typography, QSet<int> numericColumns, QObject *parent,
                 const ThemeTokens *theme = nullptr);

    void setTheme(const ThemeTokens *theme);
    void setHoveredRow(int row);
    int hoveredRow() const { return hoveredRow_; }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override;

private:
    const Typography &typography_;
    QSet<int> numericColumns_;
    const ThemeTokens *theme_ = nullptr;
    int hoveredRow_ = -1;
};

} // namespace somium
