#include "ui/filemodel.h"

#include <QDateTime>
#include <QColor>
#include <QFont>
#include <QIcon>
#include <QLocale>

namespace somium {

FileModel::FileModel(QObject *parent)
    : QAbstractTableModel(parent)
{
}

int FileModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(files_.size());
}

int FileModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

Qt::ItemFlags FileModel::flags(const QModelIndex &index) const
{
    const auto base = QAbstractTableModel::flags(index);
    return index.isValid() && index.row() < files_.size() && !files_.at(index.row()).offline
        ? base | Qt::ItemIsDragEnabled : base;
}

QVariant FileModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= files_.size())
        return {};

    const auto &file = files_.at(index.row());
    const auto *metadata = metadata_.size() == files_.size() ? &metadata_.at(index.row()) : nullptr;
    if (role == offlineRole)
        return file.offline;
    if (role == Qt::ToolTipRole && file.offline)
        return tr("Offline\n%1").arg(file.path);
    if (role == Qt::ToolTipRole)
        return index.column() == Description && metadata && !metadata->description.isEmpty()
            ? metadata->description : file.path;
    if (index.column() == Name && (role == categoryRole || role == topologyRole)) {
        if (role == topologyRole)
            return metadata ? metadata->channels : 0;
        if (metadata && metadata->lossless.has_value())
            return *metadata->lossless ? QColor(QStringLiteral("#438cda")) : QColor(QStringLiteral("#d27b24"));
        const auto &search = searchRows_.at(index.row());
        const auto extension = QStringView(search.path).sliced(search.extensionStart);
        if (extension == u"mid" || extension == u"midi" || extension == u"mod" || extension == u"xm"
            || extension == u"it" || extension == u"s3m")
            return QColor(QStringLiteral("#459260"));
        if (extension == u"mp4" || extension == u"mkv" || extension == u"webm")
            return QColor(QStringLiteral("#9b64d0"));
        if (extension == u"rex" || extension == u"rx2" || extension == u"dsf" || extension == u"dff")
            return QColor(QStringLiteral("#6871c1"));
        if (extension == u"mp3" || extension == u"opus" || extension == u"aac" || extension == u"ogg")
            return QColor(QStringLiteral("#d27b24"));
        if (extension == u"wav" || extension == u"wave" || extension == u"bwf" || extension == u"rf64"
            || extension == u"bw64" || extension == u"flac" || extension == u"wv" || extension == u"aiff"
            || extension == u"aif" || extension == u"aifc" || extension == u"ape" || extension == u"tta")
            return QColor(QStringLiteral("#438cda"));
        return {};
    }
    if (role == Qt::DecorationRole && index.column() == Name && file.offline)
        return QIcon::fromTheme(QIcon::ThemeIcon::NetworkOffline);
    if (role == Qt::DecorationRole && index.column() == Name && !playingPath_.isEmpty() && file.path == playingPath_)
        return QIcon::fromTheme(QIcon::ThemeIcon::MediaPlaybackStart);
    if (role == Qt::FontRole && !playingPath_.isEmpty() && file.path == playingPath_) {
        QFont font;
        font.setBold(true);
        return font;
    }
    if (role != Qt::DisplayRole && role != sortRole)
        return {};

    const auto nameOffset = file.path.lastIndexOf(u'/');
    switch (index.column()) {
    case Name:
        return file.path.sliced(nameOffset + 1);
    case Parent:
        return file.path.left(nameOffset).section(u'/', -1);
    case Size:
        if (role == sortRole)
            return file.size;
        return file.size >= 0 ? QLocale().formattedDataSize(file.size) : QString{};
    case Modified:
        if (role == sortRole)
            return file.modifiedMs;
        return file.modifiedMs != 0
            ? QLocale().toString(QDateTime::fromMSecsSinceEpoch(file.modifiedMs), QLocale::ShortFormat)
            : QString{};
    case Extension: {
        const auto dot = file.path.lastIndexOf(u'.');
        return dot > nameOffset + 1 ? file.path.sliced(dot + 1) : QString{};
    }
    case Path:
        return file.path;
    case Duration:
        if (role == sortRole)
            return metadata ? metadata->duration : -1;
        return metadata && metadata->duration >= 0
            ? QLocale().toString(metadata->duration / 1000.0, 'f', 3) : QString{};
    case SampleRate:
        if (role == sortRole)
            return metadata ? metadata->sampleRate : 0;
        return metadata && metadata->sampleRate ? QLocale().toString(metadata->sampleRate) : QString{};
    case Channels:
        if (role == sortRole)
            return metadata ? metadata->channels : 0;
        return metadata && metadata->channels ? QString::number(metadata->channels) : QString{};
    case Description:
        return metadata ? metadata->description : QString{};
    default:
        return {};
    }
}

QVariant FileModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};

    switch (section) {
    case Name:
        return tr("File name");
    case Parent:
        return tr("Parent");
    case Size:
        return tr("Size");
    case Modified:
        return tr("Modified");
    case Extension:
        return tr("Extension");
    case Path:
        return tr("Full Path");
    case Duration:
        return tr("Duration (s)");
    case SampleRate:
        return tr("Sample Rate (Hz)");
    case Channels:
        return tr("Channels");
    case Description:
        return tr("Description");
    default:
        return {};
    }
}

QString FileModel::columnKey(int column)
{
    switch (column) {
    case Name: return QStringLiteral("file_name");
    case Parent: return QStringLiteral("parent");
    case Size: return QStringLiteral("size");
    case Modified: return QStringLiteral("modified");
    case Extension: return QStringLiteral("extension");
    case Path: return QStringLiteral("full_path");
    case Duration: return QStringLiteral("duration");
    case SampleRate: return QStringLiteral("hz");
    case Channels: return QStringLiteral("ch");
    case Description: return QStringLiteral("description");
    default: return {};
    }
}

bool FileModel::isNumericColumn(int column)
{
    return column == Size || column == Modified || column == Duration || column == SampleRate || column == Channels;
}

void FileModel::setFiles(QList<AudioFile> files, QList<SearchFile> searchRows)
{
    if (searchRows.size() != files.size()) {
        searchRows.clear();
        searchRows.reserve(files.size());
        for (const auto &file : std::as_const(files))
            searchRows.append(searchFile(file));
    }
    beginResetModel();
    files_ = std::move(files);
    searchRows_ = std::move(searchRows);
    metadata_.clear();
    endResetModel();
}

void FileModel::setMetadata(QList<SearchMetadata> metadata)
{
    metadata_ = std::move(metadata);
    if (rowCount() > 0)
        emit dataChanged(index(0, 0), index(rowCount() - 1, ColumnCount - 1),
                         {Qt::DisplayRole, sortRole, categoryRole, topologyRole});
}

const QList<AudioFile> &FileModel::files() const
{
    return files_;
}

QModelIndex FileModel::indexForPath(const QString &path) const
{
    if (path.isEmpty())
        return {};

    for (int row = 0; row < files_.size(); ++row) {
        if (files_.at(row).path == path)
            return index(row, 0);
    }
    return {};
}

void FileModel::setPlayingPath(QString path)
{
    if (playingPath_ == path)
        return;
    const auto previous = indexForPath(playingPath_);
    playingPath_ = std::move(path);
    const auto current = indexForPath(playingPath_);
    for (const auto &item : {previous, current}) {
        if (item.isValid())
            emit dataChanged(item, index(item.row(), columnCount() - 1), {Qt::FontRole, Qt::DecorationRole});
    }
}

} // namespace somium
