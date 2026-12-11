#include "ui/activitystatus.h"

#include "ui/metrics.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QToolButton>

namespace somium {

ActivityStatus::ActivityStatus(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(6, 0, 4, 0);
    layout->setSpacing(6);
    text_ = new QLabel(this);
    text_->setProperty("role", QStringLiteral("secondary"));
    text_->setTextFormat(Qt::PlainText);
    bar_ = new QProgressBar(this);
    bar_->setRange(0, 0);
    bar_->setTextVisible(false);
    bar_->setFixedWidth(metrics::scaled(104, font()));
    bar_->setAccessibleName(tr("Task progress"));
    cancel_ = new QToolButton(this);
    cancel_->setProperty("flatAction", true);
    cancel_->setAutoRaise(true);
    cancel_->setToolButtonStyle(Qt::ToolButtonTextOnly);
    cancel_->hide();
    layout->addWidget(text_);
    layout->addWidget(bar_);
    layout->addWidget(cancel_);
    connect(cancel_, &QToolButton::clicked, this, &ActivityStatus::cancelRequested);
    hide();
}

void ActivityStatus::setTask(const QString &text, int percent, const QString &cancelText)
{
    if (!isVisible())
        show();
    if (text_->text() != text)
        text_->setText(text);
    if (percent < 0) {
        if (bar_->maximum() != 0)
            bar_->setRange(0, 0);
    } else {
        if (bar_->maximum() != 100)
            bar_->setRange(0, 100);
        bar_->setValue(qBound(0, percent, 100));
    }
    if (cancelText.isEmpty()) {
        if (cancel_->isVisible())
            cancel_->hide();
        return;
    }
    if (cancel_->text() != cancelText)
        cancel_->setText(cancelText);
    if (!cancel_->isVisible())
        cancel_->show();
}

void ActivityStatus::clearTask()
{
    bar_->setRange(0, 100);
    bar_->setValue(0);
    text_->clear();
    cancel_->hide();
    hide();
}

} // namespace somium
