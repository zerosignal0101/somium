#pragma once

#include <QDialog>
#include <QString>

namespace somium {

// What the About window needs from the running profile. The version, the
// toolchain and the library list are known where they are compiled; only the
// two folders the window offers to open travel in from the outside.
struct AboutInfo
{
    QString settingsPath;
    QString cachePath;
    // A portable profile keeps both folders beside the executable, which is
    // worth naming: otherwise the paths look like a misconfiguration.
    bool portable = false;
};

class AboutDialog final : public QDialog
{
    Q_OBJECT

public:
    explicit AboutDialog(const AboutInfo &info, QWidget *parent = nullptr);

private:
    AboutInfo info_;
    QString details_;
};

} // namespace somium
