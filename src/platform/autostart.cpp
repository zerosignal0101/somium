#include "platform/autostart.h"

#include <QCoreApplication>
#include <QDir>

#ifdef Q_OS_WIN
#include <QSettings>
#else
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#endif

namespace somium {
namespace {

#ifdef Q_OS_WIN
const auto runKey = QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run");
const auto entryKey = QStringLiteral("Somium");
#else
const auto marker = QByteArrayLiteral("X-Somium-Managed=true");

QString entryPath()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation))
        .filePath(QStringLiteral("autostart/somium.desktop"));
}

bool managedEntry(const QString &path)
{
    QFile file(path);
    return !QFileInfo(path).isSymLink() && file.open(QIODevice::ReadOnly)
        && file.size() < 4096 && file.readAll().split('\n').contains(marker);
}

QByteArray desktopExecutable(const QString &path)
{
    QString quoted(u'"');
    for (QChar character : path) {
        if (character == u'\\' || character == u'"' || character == u'`' || character == u'$')
            quoted.append(QStringLiteral("\\\\"));
        else if (character == u'%')
            quoted.append(u'%');
        if (character == u'\\')
            quoted.append(u'\\');
        quoted.append(character);
    }
    quoted.append(u'"');
    return quoted.toUtf8();
}
#endif

} // namespace

bool autostartEnabled()
{
#ifdef Q_OS_WIN
    return QSettings(runKey, QSettings::NativeFormat).contains(entryKey);
#else
    return managedEntry(entryPath());
#endif
}

bool setAutostartEnabled(bool enabled)
{
#ifdef Q_OS_WIN
    QSettings settings(runKey, QSettings::NativeFormat);
    if (enabled) {
        const auto command = QStringLiteral("\"%1\" --start-in-tray")
            .arg(QDir::toNativeSeparators(QCoreApplication::applicationFilePath()));
        if (command.size() > 260)
            return false;
        settings.setValue(entryKey, command);
    } else {
        settings.remove(entryKey);
    }
    settings.sync();
    return settings.status() == QSettings::NoError;
#else
    const auto path = entryPath();
    const QFileInfo info(path);
    if (info.isSymLink() || (info.exists() && !managedEntry(path)))
        return false;
    if (!enabled)
        return !info.exists() || QFile::remove(path);

    const auto executable = QCoreApplication::applicationFilePath();
    if (executable.contains(u'=') || executable.contains(u'\n') || executable.contains(u'\r')
        || executable.contains(u'\t') || !QDir().mkpath(info.absolutePath()))
        return false;

    const auto entry = "[Desktop Entry]\nType=Application\nName=Somium\n" + marker
        + "\nExec=" + desktopExecutable(executable) + " --start-in-tray\n";
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(entry) == entry.size() && file.commit();
#endif
}

} // namespace somium
