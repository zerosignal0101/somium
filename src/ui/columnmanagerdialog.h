#pragma once

#include <QDialog>
#include <QList>
#include <QString>

class QLabel;
class QLineEdit;
class QTreeWidget;

namespace somium {

// Every column the file table can show, with the group it belongs to. The
// header menu only has room for names inside its submenus and no way to search
// across them, so this dialog indexes the whole set: filter by column or group,
// then tick the ones that should stay visible.
class ColumnManagerDialog final : public QDialog
{
    Q_OBJECT

public:
    struct Column
    {
        QString name;
        QString group;
        bool visible = false;
    };

    explicit ColumnManagerDialog(QList<Column> columns, QWidget *parent = nullptr);

    // Indices into the constructor's list, in display order, that ended up
    // visible. Only valid after the dialog is accepted.
    QList<int> visibleColumns() const;

private:
    void filter(const QString &text);
    void updateSummary();
    void setAll(bool visible);

    QList<Column> columns_;
    QTreeWidget *tree_ = nullptr;
    QLineEdit *search_ = nullptr;
    QLabel *summary_ = nullptr;
};

} // namespace somium
