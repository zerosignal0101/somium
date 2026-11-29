#pragma once

#include "search/query.h"

#include <QAbstractTableModel>

namespace somium {

class FileModel final : public QAbstractTableModel
{
public:
    enum Column { Name, Parent, Size, Modified, Extension, Path, Duration, SampleRate, Channels, Description, ColumnCount };
    enum { sortRole = Qt::UserRole + 3, categoryRole, topologyRole, offlineRole };

    explicit FileModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    static QString columnKey(int column);
    static bool isNumericColumn(int column);

    void setFiles(QList<AudioFile> files, QList<SearchFile> searchRows = {});
    void setMetadata(QList<SearchMetadata> metadata);
    const QList<AudioFile> &files() const;
    const QList<SearchFile> &searchRows() const { return searchRows_; }
    const QList<SearchMetadata> &metadata() const { return metadata_; }
    QModelIndex indexForPath(const QString &path) const;
    void setPlayingPath(QString path);

private:
    QList<AudioFile> files_;
    QList<SearchFile> searchRows_;
    QList<SearchMetadata> metadata_;
    QString playingPath_;
};

} // namespace somium
