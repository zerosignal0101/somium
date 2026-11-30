#include "ui/filefiltermodel.h"

#include "ui/filemodel.h"

#include <QItemSelection>

#include <algorithm>

namespace somium {

FileFilterModel::FileFilterModel(FileModel *files, QObject *parent)
    : QSortFilterProxyModel(parent),
      files_(files)
{
    collator_.setCaseSensitivity(Qt::CaseInsensitive);
    collator_.setNumericMode(true);
    setSortRole(FileModel::sortRole);
    connect(files, &QAbstractItemModel::modelReset, this, [this] {
        updateMatches();
    });
    connect(this, &QAbstractItemModel::layoutChanged, this, [this] { sortedRows_.clear(); });
    setSourceModel(files);
}

QVariant FileFilterModel::data(const QModelIndex &index, int role) const
{
    if (role == dimmedRole)
        return dimmed_ && !isMatch(index);
    return QSortFilterProxyModel::data(index, role);
}

void FileFilterModel::setQuery(Query query)
{
    query_ = std::move(query);
    updateMatches();
    updatePresentation();
}

void FileFilterModel::setDimmed(bool dimmed)
{
    if (dimmed_ == dimmed)
        return;
    dimmed_ = dimmed;
    updatePresentation();
}

void FileFilterModel::setSearchMetadata(QList<SearchMetadata> metadata)
{
    files_->setMetadata(std::move(metadata));
    updateMatches();
    if (query_.usesMetadata())
        updatePresentation();
}

bool FileFilterModel::needsMetadata() const
{
    return files_->metadata().isEmpty() && files_->rowCount() > 0 && query_.usesMetadata();
}

bool FileFilterModel::isMatch(const QModelIndex &index) const
{
    if (!index.isValid())
        return false;
    const auto row = mapToSource(index).row();
    return row >= 0 && (query_.isEmpty() || (row < matches_.size() && matches_.testBit(row)));
}

int FileFilterModel::matchCount() const
{
    return query_.isEmpty() ? files_->rowCount() : static_cast<int>(matchingRows_.size());
}

int FileFilterModel::matchOrdinal(const QModelIndex &index) const
{
    if (!isMatch(index))
        return -1;
    const auto row = index.row();
    if (!dimmed_ || query_.isEmpty())
        return row;
    const auto &matches = viewMatches();
    const auto item = std::lower_bound(matches.cbegin(), matches.cend(), row);
    return static_cast<int>(std::distance(matches.cbegin(), item));
}

QModelIndex FileFilterModel::matchIndex(int ordinal) const
{
    if (ordinal < 0 || ordinal >= matchCount())
        return {};
    return index(!dimmed_ || query_.isEmpty() ? ordinal : viewMatches().at(ordinal), 0);
}

QModelIndex FileFilterModel::adjacentMatch(const QModelIndex &current, bool forward) const
{
    if (!current.isValid())
        return matchIndex(forward ? 0 : matchCount() - 1);
    const int row = current.row();
    if (!dimmed_ || query_.isEmpty())
        return matchIndex(row + (forward ? 1 : -1));
    const auto &matches = viewMatches();
    const auto first = matches.cbegin();
    const auto last = matches.cend();
    const auto item = forward ? std::upper_bound(first, last, row) : std::lower_bound(first, last, row);
    return matchIndex(static_cast<int>(std::distance(first, item)) - (forward ? 0 : 1));
}

QItemSelection FileFilterModel::matchingSelection() const
{
    QItemSelection selection;
    if (matchCount() == 0)
        return selection;
    if (!dimmed_ || query_.isEmpty()) {
        selection.select(index(0, 0), index(rowCount() - 1, columnCount() - 1));
        return selection;
    }
    const auto &matches = viewMatches();
    int first = matches.first();
    int last = first;
    for (const int row : matches) {
        if (row > last + 1) {
            selection.select(index(first, 0), index(last, columnCount() - 1));
            first = row;
        }
        last = row;
    }
    selection.select(index(first, 0), index(last, columnCount() - 1));
    return selection;
}

bool FileFilterModel::filterAcceptsRow(int sourceRow, const QModelIndex &) const
{
    return dimmed_ || query_.isEmpty() || (sourceRow < matches_.size() && matches_.testBit(sourceRow));
}

bool FileFilterModel::lessThan(const QModelIndex &left, const QModelIndex &right) const
{
    const auto first = left.data(sortRole());
    const auto second = right.data(sortRole());
    if (FileModel::isNumericColumn(left.column())) {
        if (first.metaType().id() == QMetaType::Double || second.metaType().id() == QMetaType::Double
            || first.metaType().id() == QMetaType::Float || second.metaType().id() == QMetaType::Float)
            return first.toDouble() < second.toDouble();
        return first.toLongLong() < second.toLongLong();
    }
    return collator_.compare(first.toString(), second.toString()) < 0;
}

void FileFilterModel::updateMatches()
{
    sortedRows_.clear();
    matchingRows_.clear();
    if (query_.isEmpty())
        return;
    const auto &rows = files_->searchRows();
    const auto &metadata = files_->metadata();
    matches_.resize(rows.size());
    matchingRows_.reserve(rows.size());
    const bool enriched = metadata.size() == rows.size();
    for (qsizetype row = 0; row < rows.size(); ++row) {
        const bool match = query_.matches(rows.at(row), enriched ? &metadata.at(row) : nullptr);
        matches_.setBit(row, match);
        if (match)
            matchingRows_.append(static_cast<int>(row));
    }
}

const QList<int> &FileFilterModel::viewMatches() const
{
    if (sortColumn() == -1)
        return matchingRows_;
    if (sortedRows_.size() != matchingRows_.size()) {
        sortedRows_.clear();
        sortedRows_.reserve(matchingRows_.size());
        for (const int row : matchingRows_)
            sortedRows_.append(mapFromSource(files_->index(row, 0)).row());
        std::sort(sortedRows_.begin(), sortedRows_.end());
    }
    return sortedRows_;
}

void FileFilterModel::updatePresentation()
{
    invalidate();
    if (rowCount() > 0)
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1), {dimmedRole});
}

} // namespace somium
