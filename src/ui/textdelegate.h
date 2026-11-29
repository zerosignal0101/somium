#pragma once

#include <QSet>
#include <QStyledItemDelegate>

namespace somium {

class Typography;

class TextDelegate final : public QStyledItemDelegate
{
public:
    static constexpr int numericRole = Qt::UserRole + 1;

    TextDelegate(const Typography &typography, QSet<int> numericColumns, QObject *parent);

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override;

private:
    const Typography &typography_;
    QSet<int> numericColumns_;
};

} // namespace somium
