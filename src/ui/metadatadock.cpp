#include "ui/metadatadock.h"

#include "metadata/writeback.h"
#include "search/query.h"
#include "storage/usertags.h"
#include "ui/icons.h"
#include "ui/textdelegate.h"
#include "ui/typography.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QHeaderView>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <algorithm>

namespace somium {
namespace {

constexpr int searchTermRole = Qt::UserRole + 2;
constexpr int kActionButtonSize = 18;
constexpr int kActionIconSize = 14;
constexpr int kActionGap = 4;

} // namespace

class MetadataRowDelegate final : public QStyledItemDelegate
{
public:
    explicit MetadataRowDelegate(MetadataDock *dock, QObject *parent)
        : QStyledItemDelegate(parent), dock_(dock)
    {
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        QStyleOptionViewItem cell(option);
        initStyleOption(&cell, index);

        const auto &theme = dock_->theme_;
        const bool selected = cell.state.testFlag(QStyle::State_Selected);
        const bool hovered = dock_->hoveredRow_ == index.row();
        const bool focusedCurrent = dock_->table_->hasFocus() && dock_->table_->currentRow() == index.row();
        const bool showActions = index.column() == 1
            && (hovered || focusedCurrent || dock_->copiedRow_ == index.row());

        const QColor bg = [&] {
            if (theme) {
                if (selected)
                    return theme->rowSelected;
                if (hovered)
                    return theme->rowHover;
                return theme->bgSecondary;
            }
            return selected ? cell.palette.color(QPalette::Highlight) : cell.palette.color(QPalette::Window);
        }();
        const QColor borderSubtle = theme ? theme->borderSubtle : cell.palette.color(QPalette::Midlight);

        painter->fillRect(option.rect, bg);
        painter->fillRect(QRect(option.rect.left(), option.rect.bottom(), option.rect.width(), 1), borderSubtle);

        const int pad = dock_->typography_.cellPadding();
        const bool hasSearch = index.column() == 1 && !index.data(searchTermRole).toString().isEmpty();
        int rightReserve = pad;
        if (showActions) {
            const int buttons = hasSearch ? 2 : 1;
            rightReserve += buttons * kActionButtonSize + (buttons - 1) * kActionGap + 6;
        }

        const QRect textRect = option.rect.adjusted(pad, 0, -rightReserve, 0);
        if (textRect.width() > 0) {
            const bool isNumeric = index.data(TextDelegate::numericRole).toBool();
            const QFont drawFont = isNumeric ? dock_->typography_.numericFont() : cell.font;
            const QColor textColor = [&] {
                if (theme) {
                    if (index.column() == 0)
                        return selected ? theme->textSecondary : theme->textMuted;
                    return (selected || hovered) ? theme->textPrimary : theme->textSecondary;
                }
                return cell.palette.color(selected ? QPalette::HighlightedText : QPalette::Text);
            }();
            const QFontMetrics metrics(drawFont);
            const auto elided = metrics.elidedText(cell.text, Qt::ElideRight, textRect.width());

            painter->save();
            painter->setClipRect(textRect, Qt::IntersectClip);
            painter->setPen(textColor);
            if (Typography::hasLocalizedGlyphs(elided)) {
                dock_->typography_.drawLocalized(*painter, textRect, elided, drawFont, Qt::AlignLeft | Qt::AlignVCenter);
            } else {
                painter->setFont(drawFont);
                painter->drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, elided);
            }
            painter->restore();
        }

        if (showActions) {
            const QColor mutedColor = theme ? theme->textMuted : cell.palette.color(QPalette::PlaceholderText);
            const QColor activeColor = theme ? theme->textPrimary : cell.palette.color(QPalette::Text);
            const QColor audioColor = theme ? theme->accentAudio : QColor(0x2C, 0xC9, 0xA8);
            const QColor hoverBg = theme ? theme->bgElevated : cell.palette.color(QPalette::Button);

            const auto paintButton = [&](MetadataDock::RowAction action, UiIcon iconKind, const QColor &iconColor) {
                const QRect rect = dock_->actionRect(option.rect, action, hasSearch);
                if (!rect.isValid())
                    return;
                if (hovered && dock_->hoveredAction_ == action)
                    painter->fillRect(rect, hoverBg);
                const QIcon icon = uiIcon(iconKind, iconColor, kActionIconSize);
                const QRect iconRect(rect.center().x() - kActionIconSize / 2 + 1,
                                     rect.center().y() - kActionIconSize / 2 + 1,
                                     kActionIconSize, kActionIconSize);
                icon.paint(painter, iconRect);
            };

            const bool justCopied = dock_->copiedRow_ == index.row();
            paintButton(MetadataDock::RowAction::Copy,
                        justCopied ? UiIcon::Check : UiIcon::Copy,
                        justCopied ? audioColor
                            : (hovered && dock_->hoveredAction_ == MetadataDock::RowAction::Copy ? activeColor : mutedColor));
            if (hasSearch) {
                paintButton(MetadataDock::RowAction::Search,
                            UiIcon::SearchPlus,
                            hovered && dock_->hoveredAction_ == MetadataDock::RowAction::Search ? activeColor : mutedColor);
            }
        }
    }

private:
    MetadataDock *dock_;
};

MetadataDock::MetadataDock(const Typography &typography, QString userTagDatabase, QWidget *parent)
    : QDockWidget(tr("Metadata"), parent),
      typography_(typography),
      userTagDatabase_(std::move(userTagDatabase)),
      table_(new QTableWidget(0, 2, this)),
      pages_(new QStackedWidget(this)),
      edit_(new QAction(tr("Edit Embedded Metadata…"), table_)),
      copiedReset_(new QTimer(this))
{
    setObjectName(QStringLiteral("metadataDock"));
    setMinimumWidth(290);
    setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    table_->setHorizontalHeaderLabels({tr("Field"), tr("Value")});
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table_->setAlternatingRowColors(false);
    table_->setShowGrid(false);
    table_->setMouseTracking(true);
    table_->verticalHeader()->hide();
    table_->setColumnWidth(0, 116);
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->setItemDelegate(new MetadataRowDelegate(this, table_));
    table_->viewport()->setMouseTracking(true);
    table_->viewport()->installEventFilter(this);
    // An inspector opened with F4 before any row is selected used to be a
    // blank grid; the empty page names the selection it is waiting for.
    auto *empty = new QWidget(pages_);
    empty->setProperty("surface", QStringLiteral("secondary"));
    auto *emptyLayout = new QVBoxLayout(empty);
    emptyLayout->setContentsMargins(18, 18, 18, 18);
    emptyLayout->setSpacing(6);
    emptyTitle_ = new QLabel(tr("No file selected"), empty);
    emptyTitle_->setProperty("role", QStringLiteral("emptyTitle"));
    emptyTitle_->setAlignment(Qt::AlignCenter);
    emptyBody_ = new QLabel(tr("Select a row to inspect its stream details, tags and markers."), empty);
    emptyBody_->setProperty("role", QStringLiteral("secondary"));
    emptyBody_->setAlignment(Qt::AlignCenter);
    emptyBody_->setWordWrap(true);
    emptyLayout->addStretch(1);
    emptyLayout->addWidget(emptyTitle_);
    emptyLayout->addWidget(emptyBody_);
    emptyLayout->addStretch(1);
    pages_->addWidget(table_);
    pages_->addWidget(empty);
    setWidget(pages_);

    copiedReset_->setSingleShot(true);
    copiedReset_->setInterval(600);
    connect(copiedReset_, &QTimer::timeout, this, [this] {
        copiedRow_ = -1;
        table_->viewport()->update();
    });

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
    connect(table_, &QTableWidget::currentItemChanged, this, [this, search, currentFilter] {
        search->setEnabled(!currentFilter().isEmpty());
        table_->viewport()->update();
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
        if (column == 1)
            copySingleRow(row);
    });
    connect(&pendingMetadata_, &QFutureWatcher<QList<MetadataField>>::finished, this, &MetadataDock::appendMediaFields);
}

void MetadataDock::setTheme(const ThemeTokens &tokens)
{
    theme_ = tokens;
    table_->viewport()->update();
}

QRect MetadataDock::actionRect(const QRect &cellRect, RowAction action, bool hasSearch) const
{
    if (action == RowAction::None || (action == RowAction::Search && !hasSearch))
        return {};
    const int rightPad = qMax(6, typography_.cellPadding() - 2);
    const int y = cellRect.top() + (cellRect.height() - kActionButtonSize) / 2;
    const int searchX = cellRect.right() - rightPad - kActionButtonSize;
    if (action == RowAction::Search)
        return QRect(searchX, y, kActionButtonSize, kActionButtonSize);
    const int copyX = hasSearch ? (searchX - kActionGap - kActionButtonSize) : searchX;
    return QRect(copyX, y, kActionButtonSize, kActionButtonSize);
}

MetadataDock::RowAction MetadataDock::actionAt(const QPoint &pos, int &row) const
{
    const QModelIndex index = table_->indexAt(pos);
    if (!index.isValid()) {
        row = -1;
        return RowAction::None;
    }
    row = index.row();
    if (index.column() != 1)
        return RowAction::None;
    const QRect cellRect = table_->visualRect(index);
    const auto *item = table_->item(row, 1);
    const bool hasSearch = item && !item->data(searchTermRole).toString().isEmpty();
    if (hasSearch && actionRect(cellRect, RowAction::Search, true).contains(pos))
        return RowAction::Search;
    if (actionRect(cellRect, RowAction::Copy, hasSearch).contains(pos))
        return RowAction::Copy;
    return RowAction::None;
}

void MetadataDock::copySingleRow(int row)
{
    const auto *item = table_->item(row, 1);
    if (!item)
        return;
    const auto raw = item->data(Qt::UserRole).toString();
    QApplication::clipboard()->setText(raw.isEmpty() ? item->text() : raw);
    copiedRow_ = row;
    copiedReset_->start();
    table_->viewport()->update();
    if (const auto *key = table_->item(row, 0))
        emit statusMessage(tr("Copied %1").arg(key->text()));
}

bool MetadataDock::eventFilter(QObject *object, QEvent *event)
{
    if (object == table_->viewport()) {
        if (event->type() == QEvent::MouseMove) {
            const auto &mouse = *static_cast<QMouseEvent *>(event);
            const QPoint pos = mouse.position().toPoint();
            int row = -1;
            const auto action = actionAt(pos, row);
            if (row != hoveredRow_ || action != hoveredAction_) {
                hoveredRow_ = row;
                hoveredAction_ = action;
                table_->viewport()->setCursor(action != RowAction::None ? Qt::PointingHandCursor : Qt::ArrowCursor);
                table_->viewport()->update();
            }
            if (action == RowAction::Copy)
                QToolTip::showText(mouse.globalPosition().toPoint(), tr("Copy value"), table_->viewport());
            else if (action == RowAction::Search)
                QToolTip::showText(mouse.globalPosition().toPoint(), tr("Append filter to search"), table_->viewport());
        } else if (event->type() == QEvent::Leave) {
            if (hoveredRow_ != -1 || hoveredAction_ != RowAction::None) {
                hoveredRow_ = -1;
                hoveredAction_ = RowAction::None;
                table_->viewport()->unsetCursor();
                table_->viewport()->update();
            }
        } else if (event->type() == QEvent::MouseButtonPress
                   || event->type() == QEvent::MouseButtonRelease
                   || event->type() == QEvent::MouseButtonDblClick) {
            const auto &mouse = *static_cast<QMouseEvent *>(event);
            if (mouse.button() == Qt::LeftButton && mouse.modifiers() == Qt::NoModifier) {
                int row = -1;
                const auto action = actionAt(mouse.position().toPoint(), row);
                if (action != RowAction::None && row >= 0) {
                    if (event->type() == QEvent::MouseButtonRelease) {
                        if (action == RowAction::Copy) {
                            copySingleRow(row);
                        } else if (action == RowAction::Search) {
                            if (const auto *item = table_->item(row, 1)) {
                                const auto filter = item->data(searchTermRole).toString();
                                if (!filter.isEmpty())
                                    emit searchRequested(filter);
                            }
                        }
                    }
                    return true;
                }
            }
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
    }
    return QDockWidget::eventFilter(object, event);
}

void MetadataDock::applyTypography()
{
    const int height = typography_.rowHeight(table_->font());
    table_->verticalHeader()->setMinimumSectionSize(height);
    table_->verticalHeader()->setDefaultSectionSize(height);
    table_->viewport()->update();
    if (emptyTitle_) {
        QFont titleFont = typography_.uiFont();
        titleFont.setWeight(QFont::DemiBold);
        emptyTitle_->setFont(titleFont);
        emptyBody_->setFont(typography_.uiFont());
    }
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
    hoveredRow_ = -1;
    hoveredAction_ = RowAction::None;
    copiedRow_ = -1;
    file_.reset();
    edit_->setEnabled(file && !file->offline && tagWriteFormat(file->path) != TagFormat::Unsupported);
    if (!file) {
        // Clearing the selection returns to the notice rather than leaving the
        // last file's rows on screen as if they still belonged to the table.
        pages_->setCurrentIndex(1);
        return;
    }
    pages_->setCurrentWidget(table_);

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
        tooltip += u'\n' + tr("Alt+click or use the row icon to append this filter to the search.");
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
    if (!text.isEmpty()) {
        QApplication::clipboard()->setText(text.join(u'\n'));
        emit statusMessage(tr("Copied %n metadata field(s).", nullptr, text.size()));
    }
}

} // namespace somium
