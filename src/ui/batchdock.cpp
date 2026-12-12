#include "ui/batchdock.h"

#include "ui/preferencesdialog.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QPushButton>
#include <QShortcut>
#include <QStackedWidget>
#include <QTimer>
#include <QUndoCommand>
#include <QUndoStack>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <algorithm>
#include <utility>

namespace somium {
namespace {

struct BatchDockText {
    Q_DECLARE_TR_FUNCTIONS(BatchDock)
};

class TargetRemovalCommand final : public QUndoCommand
{
public:
    TargetRemovalCommand(BatchDock *dock, int row, BatchTarget target)
        : QUndoCommand(BatchDockText::tr("Remove Batch Target")), dock_(dock), row_(row), target_(std::move(target))
    {
    }

    void undo() override { dock_->insertTargetAt(row_, target_); }
    void redo() override { dock_->removeTargetAt(row_); }

private:
    BatchDock *dock_;
    int row_;
    BatchTarget target_;
};

class DropTargets final : public QListWidget
{
public:
    explicit DropTargets(QWidget *parent) : QListWidget(parent)
    {
        setAcceptDrops(true);
        setDragDropMode(DropOnly);
        setDropIndicatorShown(false);
    }

    std::function<void(int, const QStringList &)> enqueue;

protected:
    void dragEnterEvent(QDragEnterEvent *event) override
    {
        if (accepts(*event))
            copyAction(*event);
        else
            event->ignore();
    }

    void dragMoveEvent(QDragMoveEvent *event) override
    {
        if (accepts(*event) && itemAt(event->position().toPoint())) {
            setCurrentItem(itemAt(event->position().toPoint()));
            copyAction(*event);
        } else {
            event->ignore();
        }
    }

    void dropEvent(QDropEvent *event) override
    {
        const auto index = row(itemAt(event->position().toPoint()));
        if (index < 0 || !accepts(*event)) {
            event->ignore();
            return;
        }
        QStringList paths;
        for (const auto &url : event->mimeData()->urls()) {
            if (url.isLocalFile())
                paths.append(url.toLocalFile());
        }
        copyAction(*event);
        QTimer::singleShot(0, this, [this, index, paths] { enqueue(index, paths); });
    }

private:
    bool accepts(const QDropEvent &event) const
    {
        return count() > 0 && event.possibleActions().testFlag(Qt::CopyAction) && event.mimeData()->hasUrls();
    }

    static void copyAction(QDropEvent &event)
    {
        event.setDropAction(Qt::CopyAction);
        event.accept();
    }
};

// A dock that has never been configured is two blank lists. Each list gets one
// line naming what will fill it and which control fills it, so the empty panel
// reads as a starting point rather than as a failure.
QWidget *emptyPage(QWidget *parent, const QString &text)
{
    auto *page = new QWidget(parent);
    page->setProperty("surface", QStringLiteral("secondary"));
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    auto *label = new QLabel(text, page);
    label->setProperty("role", QStringLiteral("secondary"));
    label->setAlignment(Qt::AlignCenter);
    label->setWordWrap(true);
    layout->addStretch(1);
    layout->addWidget(label);
    layout->addStretch(1);
    return page;
}

std::optional<BatchTarget> targetDialog(QWidget *parent, BatchTarget target, bool add)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(add ? BatchDockText::tr("Add Batch Target") : BatchDockText::tr("Edit Batch Target"));
    dialog.resize(465, 0);
    auto *form = new QFormLayout(&dialog);
    auto *name = new QLineEdit(target.name, &dialog);
    name->setMaxLength(200);
    form->addRow(BatchDockText::tr("&Name"), name);
    auto *directory = new QLineEdit(QDir::toNativeSeparators(target.directory), &dialog);
    auto *browse = new QPushButton(BatchDockText::tr("Browse…"), &dialog);
    auto *folderLine = new QHBoxLayout;
    folderLine->addWidget(directory, 1);
    folderLine->addWidget(browse);
    form->addRow(BatchDockText::tr("&Destination"), folderLine);
    QObject::connect(browse, &QPushButton::clicked, &dialog, [&, directory, name] {
        const auto folder = QFileDialog::getExistingDirectory(
            &dialog, BatchDockText::tr("Choose Batch Destination"), directory->text());
        if (!folder.isEmpty()) {
            directory->setText(QDir::toNativeSeparators(folder));
            if (name->text().trimmed().isEmpty())
                name->setText(QDir(folder).dirName());
        }
    });
    auto *operation = new QComboBox(&dialog);
    operation->addItem(BatchDockText::tr("Copy"));
    operation->addItem(BatchDockText::tr("Move original to Trash after verification"));
    operation->setCurrentIndex(static_cast<int>(target.operation));
    form->addRow(BatchDockText::tr("&Operation"), operation);
    auto *format = new QComboBox(&dialog);
    format->addItem(BatchDockText::tr("Original file format"));
    format->addItem(BatchDockText::tr("Convert to WAV"));
    format->setCurrentIndex(static_cast<int>(target.format));
    form->addRow(BatchDockText::tr("&Format"), format);
    auto *preset = new QPushButton(BatchDockText::tr("WAV Preset…"), &dialog);
    preset->setEnabled(format->currentIndex() == int(BatchFormat::Wave));
    form->addRow(preset);
    QObject::connect(format, &QComboBox::currentIndexChanged, preset,
                     [preset](int choice) { preset->setEnabled(choice == int(BatchFormat::Wave)); });
    QObject::connect(preset, &QPushButton::clicked, &dialog, [&] {
        if (const auto selected = editClipPreset(&dialog, target.preset))
            target.preset = *selected;
    });
    auto *naming = new QLineEdit(target.naming, &dialog);
    naming->setMaxLength(250);
    naming->setToolTip(BatchDockText::tr("Use {name}, {parent}, and {index}. The output’s extension is added automatically."));
    form->addRow(BatchDockText::tr("Naming &template"), naming);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    const auto validate = [name, directory, naming, buttons] {
        buttons->button(QDialogButtonBox::Save)->setEnabled(!name->text().trimmed().isEmpty()
            && QDir::isAbsolutePath(QDir::fromNativeSeparators(directory->text())) && !naming->text().trimmed().isEmpty());
    };
    QObject::connect(name, &QLineEdit::textChanged, &dialog, validate);
    QObject::connect(directory, &QLineEdit::textChanged, &dialog, validate);
    QObject::connect(naming, &QLineEdit::textChanged, &dialog, validate);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    validate();
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    target.name = name->text().trimmed();
    target.directory = QDir::cleanPath(QDir::fromNativeSeparators(directory->text()));
    target.naming = naming->text().trimmed();
    target.operation = static_cast<BatchOperation>(operation->currentIndex());
    target.format = static_cast<BatchFormat>(format->currentIndex());
    return target;
}

} // namespace

BatchDock::BatchDock(const Profile &profile, Preferences &preferences, QUndoStack *history, QWidget *parent)
    : QDockWidget(BatchDockText::tr("Batch Targets"), parent), profile_(profile), preferences_(preferences), history_(history),
      journal_(profile.batchJournal())
{
    setObjectName(QStringLiteral("batchTargets"));
    pool_.setMaxThreadCount(1);
    pool_.setThreadPriority(QThread::LowPriority);
    auto *contents = new QWidget(this);
    contents->setProperty("surface", QStringLiteral("secondary"));
    auto *layout = new QVBoxLayout(contents);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(6);
    auto *targetsLabel = new QLabel(BatchDockText::tr("Drop Targets"), contents);
    targetsLabel->setProperty("role", QStringLiteral("muted"));
    layout->addWidget(targetsLabel);
    auto *targets = new DropTargets(contents);
    targets_ = targets;
    targets_->setAccessibleName(BatchDockText::tr("Batch drop targets"));
    targets->enqueue = [this](int index, const QStringList &paths) { enqueue(index, paths); };
    // The list only appears once a destination exists; until then the page
    // points at Add… instead of showing an empty box with no explanation.
    targetPages_ = new QStackedWidget(contents);
    targetPages_->addWidget(targets_);
    targetPages_->addWidget(emptyPage(targetPages_,
        BatchDockText::tr("No drop targets yet. Use Add… to choose a destination for exported clips.")));
    layout->addWidget(targetPages_);
    auto *filters = new QHBoxLayout;
    filters->setSpacing(4);
    auto *add = new QPushButton(BatchDockText::tr("Add…"), contents);
    edit_ = new QPushButton(BatchDockText::tr("Edit…"), contents);
    remove_ = new QPushButton(BatchDockText::tr("Remove"), contents);
    for (auto *button : {add, edit_, remove_})
        filters->addWidget(button);
    layout->addLayout(filters);
    auto *queueLabel = new QLabel(BatchDockText::tr("&Queue"), contents);
    queueLabel->setProperty("role", QStringLiteral("muted"));
    jobList_ = new QListWidget(contents);
    jobList_->setAccessibleName(BatchDockText::tr("Batch queue"));
    jobList_->setTextElideMode(Qt::ElideMiddle);
    queueLabel->setBuddy(jobList_);
    layout->addWidget(queueLabel);
    queuePages_ = new QStackedWidget(contents);
    queuePages_->addWidget(jobList_);
    queuePages_->addWidget(emptyPage(queuePages_,
        BatchDockText::tr("Nothing queued yet. Drop files on a target to start a batch.")));
    queuePages_->setCurrentIndex(1);
    layout->addWidget(queuePages_);
    progress_ = new QProgressBar(contents);
    progress_->setRange(0, 0);
    progress_->setTextVisible(false);
    progress_->setAccessibleName(BatchDockText::tr("Batch progress"));
    progress_->hide();
    layout->addWidget(progress_);
    auto *controls = new QHBoxLayout;
    controls->setSpacing(4);
    retry_ = new QPushButton(BatchDockText::tr("Run / Retry"), contents);
    pause_ = new QPushButton(BatchDockText::tr("Pause"), contents);
    removeJob_ = new QPushButton(BatchDockText::tr("Remove"), contents);
    removeJob_->setToolTip(BatchDockText::tr("Remove the selected job, or cancel it while the queue runs"));
    clear_ = new QPushButton(BatchDockText::tr("Clear Done"), contents);
    for (auto *button : {retry_, pause_, removeJob_, clear_})
        controls->addWidget(button);
    layout->addLayout(controls);
    status_ = new QLabel(contents);
    status_->setProperty("role", QStringLiteral("secondary"));
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    layout->addWidget(status_);
    setWidget(contents);
    setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    connect(add, &QPushButton::clicked, this, [this] { editTarget(true); });
    connect(edit_, &QPushButton::clicked, this, [this] { editTarget(false); });
    connect(targets_, &QListWidget::itemDoubleClicked, this, [this] { editTarget(false); });
    connect(targets_, &QListWidget::currentRowChanged, this, [this] { updateActions(); });
    connect(remove_, &QPushButton::clicked, this, [this] {
        const int row = targets_->currentRow();
        if (row < 0)
            return;
        const auto target = preferences_.batchTargets.at(row);
        const auto answer = QMessageBox::question(this, BatchDockText::tr("Remove Batch Target"),
            BatchDockText::tr("Remove the “%1” target? Its settings will be discarded. You can undo this with Edit → Undo.")
                .arg(target.name),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer == QMessageBox::Yes)
            history_->push(new TargetRemovalCommand(this, row, target));
    });
    connect(jobList_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (!running_ && row >= 0 && row < jobs_.size())
            status_->setText(jobs_.at(row).detail);
        updateActions();
    });
    connect(retry_, &QPushButton::clicked, this, [this] {
        const auto row = jobList_->currentRow();
        run(true, row >= 0 && row < jobs_.size() ? QStringList{jobs_.at(row).id} : QStringList{});
    });
    connect(pause_, &QPushButton::clicked, this, [this] {
        pendingDrop_ = false;
        processing_ = false;
        watcher_.cancel();
        status_->setText(BatchDockText::tr("Pausing batch work…"));
        pause_->setEnabled(false);
    });
    connect(clear_, &QPushButton::clicked, this, [this] {
        QString error;
        if (clearCompletedBatchJobs(journal_, error))
            run(false);
        else
            status_->setText(error);
    });
    connect(removeJob_, &QPushButton::clicked, this, &BatchDock::removeOrCancelJob);
    // Delete is the direct gesture for the row under the pointer; the button
    // stays for discoverability.
    auto *deleteJob = new QShortcut(QKeySequence::Delete, jobList_);
    deleteJob->setContext(Qt::WidgetWithChildrenShortcut);
    connect(deleteJob, &QShortcut::activated, this, &BatchDock::removeOrCancelJob);
    connect(&watcher_, &QFutureWatcher<BatchResult>::progressTextChanged, this, [this](const QString &text) {
        if (processing_ && !text.isEmpty())
            status_->setText(text);
    });
    connect(&watcher_, &QFutureWatcher<BatchResult>::finished, this, [this] {
        running_ = false;
        processing_ = false;
        progress_->hide();
        const auto future = watcher_.future();
        if (pendingDrop_) {
            pendingDrop_ = false;
            if (!future.isCanceled() && future.resultCount())
                emit outputsChanged(future.result().directories);
            run(true);
        } else if (future.isCanceled()) {
            run(false);
        } else if (future.resultCount()) {
            const auto result = future.result();
            showJobs(result);
            emit outputsChanged(result.directories);
        } else {
            updateActions();
        }
    });
    rebuildTargets(0);
    if (QFileInfo::exists(journal_))
        QTimer::singleShot(0, this, [this] { run(false); });
}

BatchDock::~BatchDock()
{
    watcher_.cancel();
    pool_.waitForDone();
}

void BatchDock::setLanguage(QString language)
{
    language_ = std::move(language);
}

void BatchDock::enqueue(int row, const QStringList &paths)
{
    if (row < 0 || row >= preferences_.batchTargets.size() || paths.isEmpty())
        return;
    const auto target = preferences_.batchTargets.at(row);
    if (target.operation == BatchOperation::Move) {
        QMessageBox confirm(QMessageBox::Question, BatchDockText::tr("Move to Batch Target"),
                            BatchDockText::tr("Send to %1 and move verified originals to the system Trash?").arg(target.name),
                            QMessageBox::Yes | QMessageBox::Cancel, this);
        confirm.setTextFormat(Qt::PlainText);
        confirm.setDefaultButton(QMessageBox::Cancel);
        if (confirm.exec() != QMessageBox::Yes)
            return;
    }
    QString error;
    if (!enqueue(target, paths, error))
        status_->setText(error);
}

bool BatchDock::enqueue(const BatchTarget &target, const QStringList &paths, QString &error)
{
    if (!enqueueBatch(journal_, target, paths, error))
        return false;
    if (running_)
        pendingDrop_ = true;
    else
        run(true);
    return true;
}

void BatchDock::editTarget(bool add)
{
    const auto row = targets_->currentRow();
    if (!add && row < 0)
        return;
    BatchTarget initial;
    initial.preset = preferences_.clipPreset;
    const auto edited = targetDialog(this, add ? initial : preferences_.batchTargets.at(row), add);
    if (!edited)
        return;
    const auto previous = preferences_.batchTargets;
    if (add)
        preferences_.batchTargets.append(*edited);
    else
        preferences_.batchTargets[row] = *edited;
    if (!profile_.savePreferences(preferences_)) {
        preferences_.batchTargets = previous;
        status_->setText(BatchDockText::tr("Could not save Batch Targets."));
        return;
    }
    rebuildTargets(add ? preferences_.batchTargets.size() - 1 : row);
}

void BatchDock::removeTargetAt(int row)
{
    if (row < 0 || row >= preferences_.batchTargets.size())
        return;
    const auto removed = preferences_.batchTargets.takeAt(row);
    if (!profile_.savePreferences(preferences_)) {
        preferences_.batchTargets.insert(row, removed);
        status_->setText(BatchDockText::tr("Could not save Batch Targets."));
        return;
    }
    rebuildTargets(row);
}

void BatchDock::insertTargetAt(int row, const BatchTarget &target)
{
    const auto position = qBound(0, row, int(preferences_.batchTargets.size()));
    preferences_.batchTargets.insert(position, target);
    if (!profile_.savePreferences(preferences_)) {
        preferences_.batchTargets.removeAt(position);
        status_->setText(BatchDockText::tr("Could not save Batch Targets."));
        return;
    }
    rebuildTargets(position);
}

void BatchDock::rebuildTargets(int row)
{
    targets_->clear();
    for (const auto &target : preferences_.batchTargets) {
        auto *item = new QListWidgetItem(target.name, targets_);
        item->setToolTip(QDir::toNativeSeparators(target.directory));
    }
    if (targets_->count())
        targets_->setCurrentRow(qMin(row, targets_->count() - 1));
    targetPages_->setCurrentIndex(targets_->count() ? 0 : 1);
    updateActions();
}

void BatchDock::updateActions()
{
    const bool selectedTarget = targets_->currentRow() >= 0;
    edit_->setEnabled(selectedTarget);
    remove_->setEnabled(selectedTarget);
    const auto row = jobList_->currentRow();
    const bool waiting = std::any_of(jobs_.cbegin(), jobs_.cend(), [](const BatchJob &job) {
        return job.state == BatchState::Waiting;
    });
    retry_->setEnabled(!running_ && (waiting || (row >= 0 && row < jobs_.size()
        && jobs_.at(row).state != BatchState::Finished)));
    pause_->setEnabled(processing_);
    // A finished job is cleared in bulk; everything else can leave the queue,
    // and a running worker is asked to stop instead of touching the journal.
    const bool removable = row >= 0 && row < jobs_.size() && jobs_.at(row).state != BatchState::Finished;
    removeJob_->setEnabled(removable);
    removeJob_->setText(running_ ? BatchDockText::tr("Cancel") : BatchDockText::tr("Remove"));
    clear_->setEnabled(!running_ && std::any_of(jobs_.cbegin(), jobs_.cend(), [](const BatchJob &job) {
        return job.state == BatchState::Finished;
    }));
}

void BatchDock::removeOrCancelJob()
{
    const auto row = jobList_->currentRow();
    if (row < 0 || row >= jobs_.size())
        return;
    const auto job = jobs_.at(row);
    if (job.state == BatchState::Finished)
        return;
    QString error;
    if (running_) {
        // The worker owns the journal while it runs; a marker is the only
        // signal it can safely observe from another thread.
        if (!cancelBatchJob(journal_, job.id, error)) {
            status_->setText(error);
            return;
        }
        status_->setText(BatchDockText::tr("Canceling %1…").arg(job.target));
        updateActions();
        return;
    }
    if (job.state == BatchState::Paused) {
        const auto answer = QMessageBox::question(this, BatchDockText::tr("Remove Batch Job"),
            BatchDockText::tr("Remove “%1” from the queue? Its saved progress will be discarded.").arg(job.target),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Yes)
            return;
    }
    if (!removeBatchJob(journal_, job.id, error)) {
        status_->setText(error);
        return;
    }
    run(false);
}

void BatchDock::run(bool processWaiting, const QStringList &retryIds)
{
    if (running_)
        return;
    running_ = true;
    processing_ = processWaiting || !retryIds.isEmpty();
    if (processing_)
        progress_->show();
    else
        progress_->hide();
    if (processWaiting)
        status_->setText(BatchDockText::tr("Processing queued files…"));
    updateActions();
    watcher_.setFuture(QtConcurrent::run(&pool_, &runBatchQueue, journal_, preferences_, language_,
                                         profile_.userTagDatabase(), retryIds, processWaiting));
}

void BatchDock::showJobs(const BatchResult &result)
{
    const auto row = jobList_->currentRow();
    const auto selected = row >= 0 && row < jobs_.size() ? jobs_.at(row).id : QString{};
    jobList_->clear();
    jobs_ = result.jobs;
    int nextRow = -1;
    for (const auto &job : std::as_const(jobs_)) {
        QString state;
        switch (job.state) {
        case BatchState::Waiting: state = BatchDockText::tr("Waiting"); break;
        case BatchState::Finished: state = BatchDockText::tr("Done"); break;
        case BatchState::Paused: state = BatchDockText::tr("Interrupted"); break;
        case BatchState::Failed: state = BatchDockText::tr("Failed"); break;
        }
        if (job.id == selected || (nextRow < 0 && job.state != BatchState::Finished))
            nextRow = jobList_->count();
        auto *item = new QListWidgetItem(BatchDockText::tr("%1 · %2 · %3/%4")
            .arg(job.target, state).arg(job.completed).arg(job.total), jobList_);
        item->setToolTip(job.detail);
    }
    status_->setText(result.error);
    if (nextRow >= 0) {
        jobList_->setCurrentRow(nextRow);
        if (!result.error.isEmpty())
            status_->setText(result.error);
    }
    queuePages_->setCurrentIndex(jobs_.isEmpty() ? 1 : 0);
    updateActions();
}

} // namespace somium
