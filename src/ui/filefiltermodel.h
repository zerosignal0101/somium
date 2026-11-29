#pragma once

#include "search/query.h"

#include <QBitArray>
#include <QCollator>
#include <QSortFilterProxyModel>

namespace somium {

class FileModel;

class FileFilterModel final : public QSortFilterProxyModel
{
public:
    enum { dimmedRole = Qt::UserRole + 2 };

    explicit FileFilterModel(FileModel *files, QObject *parent);

    QVariant data(const QModelIndex &index, int role) const override;
    void setQuery(Query query);
    void setDimmed(bool dimmed);
    void setSearchMetadata(QList<SearchMetadata> metadata);
    bool needsMetadata() const;
    bool isMatch(const QModelIndex &index) const;
    int matchCount() const;
    int matchOrdinal(const QModelIndex &index) const;
    QModelIndex matchIndex(int ordinal) const;
    QModelIndex adjacentMatch(const QModelIndex &current, bool forward) const;
    QItemSelection matchingSelection() const;

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;
    bool lessThan(const QModelIndex &left, const QModelIndex &right) const override;

private:
    void updateMatches();
    void updatePresentation();
    const QList<int> &viewMatches() const;

    FileModel *files_;
    Query query_;
    QBitArray matches_;
    QList<int> matchingRows_;
    mutable QList<int> sortedRows_;
    QCollator collator_;
    bool dimmed_ = false;
};

} // namespace somium
