#pragma once

#include "library/batchqueue.h"
#include "storage/profile.h"

#include <QDockWidget>
#include <QFutureWatcher>
#include <QThreadPool>

class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QUndoStack;

namespace somium {

class BatchDock final : public QDockWidget
{
    Q_OBJECT

public:
    BatchDock(const Profile &profile, Preferences &preferences, QUndoStack *history, QWidget *parent);
    ~BatchDock() override;
    void setLanguage(QString language);
    void enqueue(int target, const QStringList &paths);
    bool enqueue(const BatchTarget &target, const QStringList &paths, QString &error);
    // Undo plumbing for the removal command: apply the change and persist it.
    void removeTargetAt(int row);
    void insertTargetAt(int row, const BatchTarget &target);

signals:
    void outputsChanged(const QStringList &directories);

private:
    void editTarget(bool add);
    void rebuildTargets(int row);
    void updateActions();
    void removeOrCancelJob();
    void run(bool processWaiting, const QStringList &retryIds = {});
    void showJobs(const BatchResult &result);

    const Profile &profile_;
    Preferences &preferences_;
    QUndoStack *history_;
    QString journal_;
    QString language_;
    QThreadPool pool_;
    QFutureWatcher<BatchResult> watcher_;
    QList<BatchJob> jobs_;
    QListWidget *targets_;
    QStackedWidget *targetPages_;
    QStackedWidget *queuePages_;
    QListWidget *jobList_;
    QProgressBar *progress_;
    QLabel *status_;
    QPushButton *edit_;
    QPushButton *remove_;
    QPushButton *retry_;
    QPushButton *pause_;
    QPushButton *removeJob_;
    QPushButton *clear_;
    bool running_ = false;
    bool processing_ = false;
    bool pendingDrop_ = false;
};

} // namespace somium
