#include "ui/diagnosticsdialog.h"

#include "app/log.h"
#include "ui/metrics.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QTabWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <utility>

namespace somium {
namespace {

QPlainTextEdit *view(QWidget *parent)
{
    auto *edit = new QPlainTextEdit(parent);
    edit->setReadOnly(true);
    edit->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    edit->setLineWrapMode(QPlainTextEdit::NoWrap);
    edit->setTabChangesFocus(true);
    return edit;
}

} // namespace

DiagnosticsDialog::DiagnosticsDialog(std::function<QString()> report, std::function<void()> resetIndex,
                                     std::function<void()> clearCaches, QString settingsPath, QWidget *parent)
    : QDialog(parent)
    , report_(std::move(report))
    , resetIndex_(std::move(resetIndex))
    , clearCaches_(std::move(clearCaches))
    , settingsPath_(std::move(settingsPath))
{
    setWindowTitle(tr("Diagnostics"));
    setModal(false);
    resize(metrics::scaled(780, font()), metrics::scaled(560, font()));

    auto *intro = new QLabel(tr("Copy the report into a bug report. The log holds the last %1 messages this run "
                                "printed, including the ones the status bar never showed.")
                                 .arg(2000),
                             this);
    intro->setWordWrap(true);

    auto *tabs = new QTabWidget(this);
    reportView_ = view(tabs);
    logView_ = view(tabs);
    tabs->addTab(reportView_, tr("Report"));
    tabs->addTab(logView_, tr("Log"));

    auto *refreshButton = new QPushButton(tr("Refresh"), this);
    auto *copyButton = new QPushButton(tr("Copy Report"), this);
    auto *saveButton = new QPushButton(tr("Save Log…"), this);
    auto *settingsButton = new QPushButton(tr("Open Settings Folder"), this);
    auto *resetButton = new QPushButton(tr("Reset Library Index…"), this);
    auto *cacheButton = new QPushButton(tr("Clear Caches…"), this);
    resetButton->setToolTip(tr("Deletes the search index so the next scan rebuilds it. Offline folders lose their cached "
                         "metadata."));
    cacheButton->setToolTip(tr("Deletes the waveform and folder-listing caches. The library index, tags and preferences "
                          "are kept."));

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(refreshButton, &QPushButton::clicked, this, &DiagnosticsDialog::refresh);
    connect(copyButton, &QPushButton::clicked, this, &DiagnosticsDialog::copyReport);
    connect(saveButton, &QPushButton::clicked, this, &DiagnosticsDialog::saveLog);
    connect(settingsButton, &QPushButton::clicked, this, [this] {
        QDir().mkpath(settingsPath_);
        QDesktopServices::openUrl(QUrl::fromLocalFile(settingsPath_));
    });
    connect(resetButton, &QPushButton::clicked, this, [this] {
        if (resetIndex_)
            resetIndex_();
        refresh();
    });
    connect(cacheButton, &QPushButton::clicked, this, [this] {
        if (clearCaches_)
            clearCaches_();
        refresh();
    });

    auto *actions = new QHBoxLayout;
    actions->addWidget(refreshButton);
    actions->addWidget(copyButton);
    actions->addWidget(saveButton);
    actions->addWidget(settingsButton);
    actions->addStretch(1);
    actions->addWidget(resetButton);
    actions->addWidget(cacheButton);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addWidget(tabs, 1);
    layout->addLayout(actions);
    layout->addWidget(buttons);

    refresh();
}

void DiagnosticsDialog::refresh()
{
    reportView_->setPlainText(report_ ? report_() : QString());
    logView_->setPlainText(capturedLog());
}

void DiagnosticsDialog::copyReport()
{
    QGuiApplication::clipboard()->setText(reportView_->toPlainText());
}

void DiagnosticsDialog::saveLog()
{
    const auto suggested = QDir(QDir::homePath()).filePath(QStringLiteral("somium-diagnostics.txt"));
    const auto path = QFileDialog::getSaveFileName(this, tr("Save Diagnostics"), suggested,
                                                   tr("Text files (*.txt);;All files (*)"));
    if (path.isEmpty())
        return;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QMessageBox::warning(this, tr("Save Diagnostics"), tr("Could not write %1.").arg(path));
        return;
    }
    const auto text = reportView_->toPlainText() + QStringLiteral("\n\n--- log ---\n\n") + logView_->toPlainText()
        + QLatin1Char('\n');
    file.write(text.toUtf8());
    if (!file.commit())
        QMessageBox::warning(this, tr("Save Diagnostics"), tr("Could not write %1.").arg(path));
}

} // namespace somium
