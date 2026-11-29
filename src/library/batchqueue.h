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

void runBatchQueue(QPromise<BatchResult> &promise, const QString &journal, const Preferences &preferences,
                   const QString &language, const QStringList &retryIds, bool processWaiting = true);
bool enqueueBatch(const QString &journal, const BatchTarget &target, const QStringList &paths, QString &error);
bool clearCompletedBatchJobs(const QString &journal, QString &error);

} // namespace somium
