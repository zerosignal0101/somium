#include "ui/columnmanagerdialog.h"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace somium {

ColumnManagerDialog::ColumnManagerDialog(QList<Column> columns, QWidget *parent)
    : QDialog(parent)
    , columns_(std::move(columns))
{
    setWindowTitle(tr("Columns"));
    resize(560, 600);
    auto *layout = new QVBoxLayout(this);

    search_ = new QLineEdit(this);
    search_->setPlaceholderText(tr("Search columns or groups"));
    search_->setClearButtonEnabled(true);
    search_->setAccessibleName(tr("Search columns"));
    layout->addWidget(search_);

    tree_ = new QTreeWidget(this);
    tree_->setColumnCount(2);
    tree_->setHeaderLabels({tr("Column"), tr("Group")});
    tree_->setRootIsDecorated(false);
    tree_->setUniformRowHeights(true);
    tree_->setAlternatingRowColors(true);
    tree_->setAccessibleName(tr("File table columns"));
    tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    for (int index = 0; index < columns_.size(); ++index) {
        const auto &column = columns_.at(index);
        auto *item = new QTreeWidgetItem(tree_, {column.name, column.group});
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(0, column.visible ? Qt::Checked : Qt::Unchecked);
        item->setData(0, Qt::UserRole, index);
    }
    layout->addWidget(tree_, 1);

    summary_ = new QLabel(this);
    summary_->setProperty("role", QStringLiteral("muted"));
    layout->addWidget(summary_);

    auto *actions = new QHBoxLayout;
    auto *showAll = new QPushButton(tr("Show All"), this);
    auto *hideAll = new QPushButton(tr("Hide All"), this);
    actions->addWidget(showAll);
    actions->addWidget(hideAll);
    actions->addStretch(1);
    layout->addLayout(actions);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Save)->setText(tr("Apply"));
    layout->addWidget(buttons);

    const auto update = [this] { updateSummary(); };
    connect(tree_, &QTreeWidget::itemChanged, this, update);
    connect(showAll, &QPushButton::clicked, this, [this] { setAll(true); });
    connect(hideAll, &QPushButton::clicked, this, [this] { setAll(false); });
    connect(search_, &QLineEdit::textChanged, this, &ColumnManagerDialog::filter);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    updateSummary();
    search_->setFocus();
}

void ColumnManagerDialog::filter(const QString &text)
{
    const auto needle = text.trimmed();
    for (int row = 0; row < tree_->topLevelItemCount(); ++row) {
        auto *item = tree_->topLevelItem(row);
        const bool match = needle.isEmpty()
            || item->text(0).contains(needle, Qt::CaseInsensitive)
            || item->text(1).contains(needle, Qt::CaseInsensitive);
        item->setHidden(!match);
    }
}

void ColumnManagerDialog::updateSummary()
{
    int visible = 0;
    for (int row = 0; row < tree_->topLevelItemCount(); ++row) {
        if (tree_->topLevelItem(row)->checkState(0) == Qt::Checked)
            ++visible;
    }
    summary_->setText(tr("%1 of %2 columns visible").arg(visible).arg(tree_->topLevelItemCount()));
}

void ColumnManagerDialog::setAll(bool visible)
{
    const QSignalBlocker block(tree_);
    for (int row = 0; row < tree_->topLevelItemCount(); ++row) {
        auto *item = tree_->topLevelItem(row);
        // The name column is the row's identity; leaving it on keeps the table
        // readable when every other field is switched off.
        if (visible || item->data(0, Qt::UserRole).toInt() != 0)
            item->setCheckState(0, visible ? Qt::Checked : Qt::Unchecked);
    }
    updateSummary();
}

QList<int> ColumnManagerDialog::visibleColumns() const
{
    QList<int> visible;
    for (int row = 0; row < tree_->topLevelItemCount(); ++row) {
        const auto *item = tree_->topLevelItem(row);
        if (item->checkState(0) == Qt::Checked)
            visible.append(item->data(0, Qt::UserRole).toInt());
    }
    return visible;
}

} // namespace somium
