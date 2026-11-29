#include "platform/filemanager.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMimeData>
#include <QUrl>
#include <QtEndian>

#include <cerrno>
#include <system_error>
#include <utility>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <shlobj.h>
#elif defined(Q_OS_LINUX)
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#endif

namespace somium {
namespace {

const auto gnomeClipboard = QStringLiteral("x-special/gnome-copied-files");
const auto kdeClipboard = QStringLiteral("application/x-kde-cutselection");
const auto windowsDropEffect = QStringLiteral("application/x-qt-windows-mime;value=\"Preferred DropEffect\"");

} // namespace

bool renameFile(const QString &source, const QString &destination, QString &error)
{
#ifdef Q_OS_WIN
    const auto from = QDir::toNativeSeparators(source);
    const auto to = QDir::toNativeSeparators(destination);
    if (MoveFileExW(reinterpret_cast<LPCWSTR>(from.utf16()), reinterpret_cast<LPCWSTR>(to.utf16()), MOVEFILE_WRITE_THROUGH))
        return true;
    const int status = int(GetLastError());
#elif defined(Q_OS_LINUX)
    if (::syscall(SYS_renameat2, AT_FDCWD, QFile::encodeName(source).constData(),
                  AT_FDCWD, QFile::encodeName(destination).constData(), RENAME_NOREPLACE) == 0)
        return true;
    const int status = errno;
#else
    const int status = ENOSYS;
#endif
    error = QString::fromStdString(std::system_category().message(status));
    return false;
}

QMimeData *fileClipboardData(const QStringList &paths, bool move)
{
    auto *data = new QMimeData;
    QList<QUrl> urls;
    QByteArray gnome = move ? QByteArray("cut") : QByteArray("copy");
    for (const auto &path : paths) {
        auto url = QUrl::fromLocalFile(path);
        gnome += '\n' + url.toEncoded();
        urls.append(std::move(url));
    }
    data->setUrls(urls);
    data->setData(gnomeClipboard, gnome);
    data->setData(kdeClipboard, move ? "1" : "0");
#ifdef Q_OS_WIN
    QByteArray dropEffect(4, '\0');
    qToLittleEndian<quint32>(move ? DROPEFFECT_MOVE : DROPEFFECT_COPY, dropEffect.data());
    data->setData(windowsDropEffect, dropEffect);
#endif
    return data;
}

QStringList clipboardFiles(const QMimeData *data, bool &move)
{
    move = false;
    if (!data)
        return {};
    auto urls = data->urls();
    const auto gnome = data->data(gnomeClipboard).split('\n');
    if (!gnome.isEmpty() && (gnome.constFirst() == "cut" || gnome.constFirst() == "copy")) {
        move = gnome.constFirst() == "cut";
        if (urls.isEmpty()) {
            for (qsizetype index = 1; index < gnome.size(); ++index)
                urls.append(QUrl::fromEncoded(gnome.at(index), QUrl::StrictMode));
        }
    }
    if (data->data(kdeClipboard).trimmed() == "1")
        move = true;
#ifdef Q_OS_WIN
    const auto dropEffect = data->data(windowsDropEffect);
    if (dropEffect.size() >= 4 && qFromLittleEndian<quint32>(dropEffect.constData()) == DROPEFFECT_MOVE)
        move = true;
#endif
    QStringList paths;
    for (const auto &url : std::as_const(urls)) {
        const auto path = QDir::fromNativeSeparators(url.toLocalFile());
        if (url.isValid() && url.isLocalFile() && QDir::isAbsolutePath(path))
            paths.append(QDir::cleanPath(path));
    }
    paths.removeDuplicates();
    return paths;
}

void showInFileManager(const QString &path, QObject *parent)
{
    const auto directory = QUrl::fromLocalFile(QFileInfo(path).absolutePath());
#ifdef Q_OS_WIN
    const auto nativePath = QDir::toNativeSeparators(path).toStdWString();
    PIDLIST_ABSOLUTE item = nullptr;
    if (SUCCEEDED(SHParseDisplayName(nativePath.c_str(), nullptr, &item, 0, nullptr))) {
        const auto result = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
        CoTaskMemFree(item);
        if (SUCCEEDED(result))
            return;
    }
#elif defined(Q_OS_LINUX)
    const auto bus = QDBusConnection::sessionBus();
    if (bus.isConnected()) {
        auto message = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.FileManager1"),
            QStringLiteral("/org/freedesktop/FileManager1"), QStringLiteral("org.freedesktop.FileManager1"),
            QStringLiteral("ShowItems"));
        message << QStringList{QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded)} << QString{};
        auto *call = new QDBusPendingCallWatcher(bus.asyncCall(message, 1500), parent);
        QObject::connect(call, &QDBusPendingCallWatcher::finished, call, [directory](QDBusPendingCallWatcher *result) {
            if (result->isError())
                QDesktopServices::openUrl(directory);
            result->deleteLater();
        });
        return;
    }
#endif
    QDesktopServices::openUrl(directory);
}

} // namespace somium
