#pragma once

#include "library/directory.h"
#include "platform/libraryvolumes.h"

#include <QPromise>
#include <QSet>

#include <functional>

namespace somium {

struct IndexState
{
    QString error;
    QStringList offlineRoots;
    QStringList watchedPaths;
    QHash<QString, VolumeLocation> volumeLocations;
    LibraryVolumes observedVolumes;
    bool tracksVolumes = false;
    bool volumesChanged = false;
    bool coverageLimited = false;
    qint64 files = 0;
    QSet<QString> forceMetadata;
};

struct IndexResult
{
    QString error;
    QList<AudioFile> files;
    QList<SearchMetadata> metadata;
    bool hasMore = false;
};

void updateLibraryIndex(QPromise<IndexState> &promise, const QString &databasePath, const QStringList &roots,
                        const Preferences &preferences, const QString &language, const QString &userTagDatabase = {},
                        const QSet<QString> &forceMetadata = {},
                        const std::function<LibraryVolumes()> &readVolumes = mountedLibraryVolumes,
                        const ScanThrottle &throttle = {});
void searchLibraryIndex(QPromise<IndexResult> &promise, const QString &databasePath, const Query &query,
                        int limit, int offset, const QString &similarTo = {});

void loadFolderListing(QPromise<DirectoryListing> &promise, const QString &databasePath,
                       const QString &folder, bool recursive, const ScanThrottle &throttle = {});
void cacheFolderMetadata(QPromise<QList<SearchMetadata>> &promise, const QString &databasePath,
                         const QString &folder, bool recursive, const QList<AudioFile> &files,
                         const Preferences &preferences, const QString &language, const QString &userTagDatabase,
                         bool force, const ScanThrottle &throttle = {});

} // namespace somium
