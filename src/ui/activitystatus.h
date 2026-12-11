#pragma once

#include <QWidget>

class QLabel;
class QProgressBar;
class QToolButton;

namespace somium {

// One line in the status bar for work that outlives a transient message:
// a short task label, an optional percentage, and an optional cancel action.
// The window decides which background task currently owns the strip; the
// widget only renders that decision.
class ActivityStatus final : public QWidget
{
    Q_OBJECT

public:
    explicit ActivityStatus(QWidget *parent = nullptr);

    // percent < 0 shows the bar in its busy state. An empty cancelText hides
    // the cancel button. Passing the same text and percentage twice is cheap,
    // so a progress callback can call this directly.
    void setTask(const QString &text, int percent, const QString &cancelText = {});
    void clearTask();

signals:
    void cancelRequested();

private:
    QLabel *text_;
    QProgressBar *bar_;
    QToolButton *cancel_;
};

} // namespace somium
