#include "ui/metadatadock.h"

#include "metadata/writeback.h"
#include "search/query.h"
#include "storage/usertags.h"
#include "ui/textdelegate.h"
#include "ui/typography.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QHeaderView>
#include <QMouseEvent>
#include <QTableWidget>
#include <QtConcurrentRun>

#include <algorithm>

namespace somium {
namespace {

constexpr int searchTermRole = Qt::UserRole + 2;

} // namespace

MetadataDock::MetadataDock(const Typography &typography, QString userTagDatabase, QWidget *parent)
    : QDockWidget(tr("Metadata"), parent),
      typography_(typography),
      userTagDatabase_(std::move(userTagDatabase)),
      table_(new QTableWidget(0, 2, this)),
      edit_(new QAction(tr("Edit Embedded Metadata…"), table_))
{
    setObjectName(QStringLiteral("metadataDock"));
    setMinimumWidth(290);
    setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    table_->setHorizontalHeaderLabels({tr("Field"), tr("Value")});
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table_->setAlternatingRowColors(true);
    table_->verticalHeader()->hide();
    table_->setColumnWidth(0, 112);
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->setItemDelegate(new TextDelegate(typography_, {}, table_));
    table_->viewport()->installEventFilter(this);
    setWidget(table_);

    auto *copy = new QAction(tr("Copy Fields"), table_);
    copy->setShortcut(QKeySequence::Copy);
    copy->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(copy, &QAction::triggered, this, [this] { copyFields(false); });
    table_->addAction(copy);
    auto *copyValues = new QAction(tr("Copy Values"), table_);
    connect(copyValues, &QAction::triggered, this, [this] { copyFields(true); });
    table_->addAction(copyValues);
    auto *search = new QAction(tr("Search for This Value"), table_);
    search->setEnabled(false);
    table_->addAction(search);
    const auto currentFilter = [this] {
        const auto *item = table_->item(table_->currentRow(), 1);
        return item ? item->data(searchTermRole).toString() : QString{};
    };
    connect(table_, &QTableWidget::currentItemChanged, search, [search, currentFilter] {
        search->setEnabled(!currentFilter().isEmpty());
    });
    connect(search, &QAction::triggered, this, [this, currentFilter] {
        const auto filter = currentFilter();
        if (!filter.isEmpty())
            emit searchRequested(filter);
    });
    edit_->setEnabled(false);
    table_->addAction(edit_);
    connect(edit_, &QAction::triggered, this, [this] {
        if (file_)
            emit editRequested(file_->path);
    });
    table_->setContextMenuPolicy(Qt::ActionsContextMenu);
    connect(table_, &QTableWidget::cellDoubleClicked, this, [this](int row, int column) {
        if (column == 1) {
            const auto *item = table_->item(row, column);
            if (item)
                QApplication::clipboard()->setText(item->data(Qt::UserRole).toString());
        }
    });
    connect(&pendingMetadata_, &QFutureWatcher<QList<MetadataField>>::finished, this, &MetadataDock::appendMediaFields);
}

bool MetadataDock::eventFilter(QObject *object, QEvent *event)
{
    if (object == table_->viewport() && (event->type() == QEvent::MouseButtonPress
        || event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::MouseButtonDblClick)) {
        const auto &mouse = *static_cast<QMouseEvent *>(event);
        if (mouse.button() == Qt::LeftButton && mouse.modifiers() == Qt::AltModifier) {
            const auto *item = table_->itemAt(mouse.position().toPoint());
            const auto filter = item ? item->data(searchTermRole).toString() : QString{};
            if (!filter.isEmpty()) {
                if (event->type() == QEvent::MouseButtonRelease)
                    emit searchRequested(filter);
                return true;
            }
        }
    }
    return QDockWidget::eventFilter(object, event);
}

void MetadataDock::applyTypography()
{
    const int height = QFontMetrics(table_->font()).height() + typography_.rowPadding();
    table_->verticalHeader()->setMinimumSectionSize(height);
    table_->verticalHeader()->setDefaultSectionSize(height);
    table_->viewport()->update();
}

void MetadataDock::inspect(const AudioFile *file, TagEncoding encoding, const QString &language, QStringList acousticTags,
                           const QList<MetadataField> &cachedFields)
{
    if (file && file_ && file->path == file_->path && file->size == file_->size
        && file->modifiedMs == file_->modifiedMs && !file->offline && !file_->offline && encoding == encoding_ && language == language_
        && acousticTags_ == acousticTags && cachedFields.isEmpty() && !usingCachedFields_)
        return;
    pendingMetadata_.setFuture({});
    table_->setRowCount(0);
    file_.reset();
    edit_->setEnabled(file && !file->offline && tagWriteFormat(file->path) != TagFormat::Unsupported);
    if (!file)
        return;

    file_ = *file;
    encoding_ = encoding;
    usingCachedFields_ = !cachedFields.isEmpty();
    language_ = language;
    acousticTags_ = std::move(acousticTags);
    for (const auto &field : basicMetadata(*file_))
        addField(field);
    if (file_->offline)
        addField({QStringLiteral("status"), tr("Status"), tr("Offline")});
    for (const auto &field : cachedFields)
        addField(field);
    pendingMetadata_.setFuture(QtConcurrent::run([path = file_->path, encoding, language,
        database = userTagDatabase_, acousticTags = acousticTags_, readMedia = !file_->offline && !usingCachedFields_] {
        QList<MetadataField> fields;
        auto inferred = acousticTags;
        if (readMedia) {
            const auto media = mediaProperties(path, encoding, language);
            fields = streamMetadata(media);
            inferred += inferSearchTags(path, media);
        }
        inferred.removeDuplicates();
        if (!inferred.isEmpty())
            fields.append({QStringLiteral("inferred_keywords"), tr("Inferred Keywords"), inferred.join(QStringLiteral(", "))});
        QString error;
        const auto tags = loadUserTags(database, error, path).value(path);
        if (!tags.isEmpty())
            fields.append({QStringLiteral("user_tags"), tr("User Tags"), tags.join(QStringLiteral(", "))});
        return fields;
    }));
}

QTableWidgetItem *MetadataDock::addField(const MetadataField &field)
{
    const int row = table_->rowCount();
    table_->insertRow(row);
    table_->setItem(row, 0, new QTableWidgetItem(field.label));
    const auto text = metadataText(field, true);
    auto *value = new QTableWidgetItem(field.value.isValid() ? text : tr("Unavailable"));
    value->setData(Qt::UserRole, text);
    value->setData(TextDelegate::numericRole, field.value.canConvert<double>()
        && field.value.metaType().id() != QMetaType::QString && field.value.metaType().id() != QMetaType::Bool);
    auto tooltip = field.replaced ? tr("Some tag bytes could not be decoded.\n%1").arg(text) : text;
    const auto filter = metadataSearchTerm(field);
    if (!filter.isEmpty()) {
        value->setData(searchTermRole, filter);
        tooltip += u'\n' + tr("Alt+click to add this value to the search.");
    }
    value->setToolTip(tooltip);
    table_->setItem(row, 1, value);
    return value;
}

void MetadataDock::appendMediaFields()
{
    const auto future = pendingMetadata_.future();
    if (!file_ || future.resultCount() == 0)
        return;
    const auto metadata = future.result();
    for (const auto &field : metadata)
        addField(field);
}

void MetadataDock::copyFields(bool valuesOnly)
{
    auto rows = table_->selectionModel()->selectedRows();
    std::sort(rows.begin(), rows.end(), [](const QModelIndex &first, const QModelIndex &second) {
        return first.row() < second.row();
    });
    QStringList text;
    for (const auto &index : rows) {
        const auto *item = table_->item(index.row(), 1);
        const auto value = valuesOnly ? item->data(Qt::UserRole).toString() : item->text();
        text.append(valuesOnly ? value : table_->item(index.row(), 0)->text() + QStringLiteral(": ") + value);
    }
    if (!text.isEmpty())
        QApplication::clipboard()->setText(text.join(u'\n'));
}

} // namespace somium
