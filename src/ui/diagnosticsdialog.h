#pragma once

#include <QDialog>
#include <QString>

#include <functional>

class QPlainTextEdit;

namespace somium {

// The window behind Help → Diagnostics: what this build is, where it keeps its
// files, the recent log, and the two repairs that otherwise require finding and
// deleting a database by hand. The report and the repairs are supplied by the
// window because only it knows the profile and the running index.
class DiagnosticsDialog final : public QDialog
{
    Q_OBJECT

public:
    DiagnosticsDialog(std::function<QString()> report, std::function<void()> resetIndex,
                      std::function<void()> clearCaches, QString settingsPath, QWidget *parent = nullptr);

    void refresh();

private:
    void saveLog();
    void copyReport();

    std::function<QString()> report_;
    std::function<void()> resetIndex_;
    std::function<void()> clearCaches_;
    QString settingsPath_;
    QPlainTextEdit *reportView_ = nullptr;
    QPlainTextEdit *logView_ = nullptr;
};

} // namespace somium
