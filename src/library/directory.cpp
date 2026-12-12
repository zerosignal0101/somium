#include "library/directory.h"

#include "storage/usertags.h"

#include "metadata/tagencoding.h"

#include <QCollator>
#include <QDateTime>
#include <QDirListing>
#include <QFileInfo>
#include <QSet>

#include <algorithm>

namespace somium {

bool isAudioExtension(const QString &suffix)
{
    static const QSet<QString> extensions = {
        QStringLiteral("wav"), QStringLiteral("wave"), QStringLiteral("bwf"), QStringLiteral("rf64"),
        QStringLiteral("bw64"), QStringLiteral("flac"),
        QStringLiteral("mp3"), QStringLiteral("ogg"), QStringLiteral("opus"), QStringLiteral("aac"),
        QStringLiteral("m4a"), QStringLiteral("aif"), QStringLiteral("aiff"), QStringLiteral("aifc"),
        QStringLiteral("wv"), QStringLiteral("ape"), QStringLiteral("tta"), QStringLiteral("wma"),
        QStringLiteral("mp4"), QStringLiteral("mkv"), QStringLiteral("webm"), QStringLiteral("dsf"),
        QStringLiteral("dff"), QStringLiteral("mid"), QStringLiteral("midi"), QStringLiteral("mod"),
        QStringLiteral("xm"), QStringLiteral("it"), QStringLiteral("s3m"), QStringLiteral("rex"),
        QStringLiteral("rx2"),
    };
    return extensions.contains(suffix.toCaseFolded());
}

DirectoryListing enumerateDirectory(const QString &path, bool recursive, bool collectDirectories,
                                    const std::function<bool()> &canceled)
{
    DirectoryListing listing;
    const QFileInfo directory(path);
    if (!directory.isDir() || !directory.isReadable()) {
        listing.unavailable = true;
        return listing;
    }

    using Flag = QDirListing::IteratorFlag;
    auto flags = collectDirectories ? Flag::ResolveSymlinks : Flag::FilesOnly | Flag::ResolveSymlinks;
    if (recursive)
        flags |= Flag::Recursive;

    for (const auto &entry : QDirListing(path, flags)) {
        if (canceled())
            return {};
        if (collectDirectories && entry.isDir()) {
            if (listing.subdirectories.size() <= 4096)
                listing.subdirectories.append(entry.filePath());
            continue;
        }
        if (isAudioExtension(entry.suffix())) {
            const auto info = entry.fileInfo();
            listing.files.append({entry.filePath(), info.size(), info.lastModified().toMSecsSinceEpoch()});
        }
    }

    QCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    collator.setNumericMode(true);
    std::sort(listing.files.begin(), listing.files.end(), [&collator](const AudioFile &left, const AudioFile &right) {
        const auto leftName = QStringView(left.path).sliced(left.path.lastIndexOf(u'/') + 1);
        const auto rightName = QStringView(right.path).sliced(right.path.lastIndexOf(u'/') + 1);
        const int order = collator.compare(leftName, rightName);
        return order == 0 ? left.path < right.path : order < 0;
    });
    listing.searchRows.reserve(listing.files.size());
    for (const auto &file : std::as_const(listing.files)) {
        if (canceled())
            return {};
        listing.searchRows.append(searchFile(file));
    }
    return listing;
}

void listDirectory(QPromise<DirectoryListing> &promise, const QString &path, bool recursive,
                   const ScanThrottle &throttle)
{
    ScanCheckpoint scan(promise, throttle);
    if (scan.stop())
        return;
    auto listing = enumerateDirectory(path, recursive, recursive, [&scan] { return scan.stop(); });
    if (!scan.stop())
        promise.addResult(std::move(listing));
}

void inspectDirectory(QPromise<QList<SearchMetadata>> &promise, const QList<AudioFile> &files,
                      const Preferences &preferences, const QString &language, const QString &userTagDatabase,
                      const ScanThrottle &throttle)
{
    ScanCheckpoint scan(promise, throttle);
    if (scan.stop())
        return;
    QString error;
    const auto userTags = loadUserTags(userTagDatabase, error);
    if (!error.isEmpty())
        qWarning().noquote() << error;
    QList<SearchMetadata> rows;
    rows.reserve(files.size());
    for (const auto &file : files) {
        if (scan.stop(1))
            return;
        const auto properties = mediaProperties(file.path, tagEncodingForFile(preferences, file.path), language);
        auto row = searchMetadata(properties, file.path, userTags.value(file.path));
        row.cachedFields = streamMetadata(properties);
        rows.append(std::move(row));
    }
    if (!scan.stop())
        promise.addResult(std::move(rows));
}

} // namespace somium
