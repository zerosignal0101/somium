#pragma once

#include "search/query.h"

#include <QPromise>
#include <QThread>

#include <atomic>
#include <functional>
#include <memory>

namespace somium {

using ScanThrottle = std::shared_ptr<const std::atomic_bool>;

class ScanCheckpoint
{
public:
    template<typename Result>
    ScanCheckpoint(QPromise<Result> &promise, const ScanThrottle &throttle)
        : canceled_([&promise] {
            promise.suspendIfRequested();
            return promise.isCanceled();
        }), throttle_(throttle)
    {}

    bool stop(unsigned interval = 64)
    {
        if (canceled_())
            return true;
        if (throttle_ && throttle_->load(std::memory_order_relaxed) && ++entries_ % interval == 0)
            QThread::msleep(1);
        return false;
    }

private:
    std::function<bool()> canceled_;
    ScanThrottle throttle_;
    unsigned entries_ = 0;
};

struct DirectoryListing
{
    QList<AudioFile> files;
    QList<SearchFile> searchRows;
    QStringList subdirectories;
    bool unavailable = false;
    QList<SearchMetadata> metadata;
    bool fromCache = false;
    bool cacheHit = false;
};

bool isAudioExtension(const QString &suffix);
void listDirectory(QPromise<DirectoryListing> &promise, const QString &path, bool recursive,
                   const ScanThrottle &throttle = {});
DirectoryListing enumerateDirectory(const QString &path, bool recursive, bool collectDirectories,
                                    const std::function<bool()> &canceled);
void inspectDirectory(QPromise<QList<SearchMetadata>> &promise, const QList<AudioFile> &files,
                      const Preferences &preferences, const QString &language, const QString &userTagDatabase = {},
                      const ScanThrottle &throttle = {});

} // namespace somium
