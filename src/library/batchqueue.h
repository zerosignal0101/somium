#pragma once

#include "storage/preferences.h"

#include <QPromise>

namespace somium {

enum class BatchState { Waiting, Finished, Failed, Paused };

struct BatchJob
{
    QString id;
    QString target;
    BatchState state = BatchState::Waiting;
    int completed = 0;
    int total = 0;
    QString detail;
};

struct BatchResult
{
    QList<BatchJob> jobs;
    QStringList directories;
    QString error;
};

// Queued moves hand their user tags to the new path. `userTagDatabase` is the
// profile's tag database; an empty path skips the hand-over, which is what
// copies and isolated runs do.
void runBatchQueue(QPromise<BatchResult> &promise, const QString &journal, const Preferences &preferences,
                   const QString &language, const QString &userTagDatabase, const QStringList &retryIds,
                   bool processWaiting = true);
bool enqueueBatch(const QString &journal, const BatchTarget &target, const QStringList &paths, QString &error);
// Removing a queued entry discards its checkpoint and any staged output. A
// running worker may still own the entry, so the dock asks it to stop first.
bool removeBatchJob(const QString &journal, const QString &id, QString &error);
// While a worker runs, the marker is its only cooperative signal: it checks
// between files and between jobs, then deletes the entry it was asked to drop.
bool cancelBatchJob(const QString &journal, const QString &id, QString &error);
bool clearCompletedBatchJobs(const QString &journal, QString &error);

} // namespace somium
