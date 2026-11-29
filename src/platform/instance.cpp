#include "platform/instance.h"

#include "app/trace.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>

#include <optional>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace somium {
namespace {

constexpr qint64 maxRequest = 128 * 1024;
constexpr qsizetype maxPaths = 256;
constexpr int launchTimeoutMs = 3000;
constexpr int protocolVersion = 1;

QString sessionId()
{
#ifdef Q_OS_WIN
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    return QString::number(session);
#else
    const auto wayland = qEnvironmentVariable("WAYLAND_DISPLAY");
    if (!wayland.isEmpty())
        return QStringLiteral("wayland:") + wayland;
    const auto display = qEnvironmentVariable("DISPLAY");
    return display.isEmpty() ? qEnvironmentVariable("XDG_SESSION_ID") : QStringLiteral("x11:") + display;
#endif
}

QString runtimeDirectory()
{
#ifdef Q_OS_WIN
    return QStandardPaths::writableLocation(QStandardPaths::TempLocation);
#else
    return QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
#endif
}

QString endpoint(const QString &profile)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QDir::homePath().toUtf8());
    hash.addData(QByteArrayView("\0", 1));
    hash.addData(profile.toUtf8());
    hash.addData(QByteArrayView("\0", 1));
    hash.addData(sessionId().toUtf8());
    const auto name = QStringLiteral("somium-") + QString::fromLatin1(hash.result().toHex().first(32));
#ifdef Q_OS_WIN
    return name;
#else
    const auto runtime = runtimeDirectory();
    return runtime.isEmpty() ? QString{} : QDir(runtime).filePath(name);
#endif
}

QString lockPath(const QString &socket)
{
#ifdef Q_OS_WIN
    const auto runtime = runtimeDirectory();
    return runtime.isEmpty() ? QString{} : QDir(runtime).filePath(socket + QStringLiteral(".lock"));
#else
    return socket.isEmpty() ? QString{} : socket + QStringLiteral(".lock");
#endif
}

QString actionName(LaunchAction action)
{
    switch (action) {
    case LaunchAction::Show: return QStringLiteral("show");
    case LaunchAction::Toggle: return QStringLiteral("toggle");
    case LaunchAction::Open: return QStringLiteral("open");
    case LaunchAction::EnsureRunning: return QStringLiteral("ensure_running");
    }
    return {};
}

QByteArray encode(const LaunchRequest &request)
{
    return QJsonDocument(QJsonObject{
        {QStringLiteral("version"), protocolVersion},
        {QStringLiteral("action"), actionName(request.action)},
        {QStringLiteral("paths"), QJsonArray::fromStringList(request.paths)},
    }).toJson(QJsonDocument::Compact) + '\n';
}

std::optional<LaunchRequest> decode(const QByteArray &message)
{
    const auto object = QJsonDocument::fromJson(message).object();
    if (object.value(QStringLiteral("version")).toInt() != protocolVersion)
        return {};
    const auto action = object.value(QStringLiteral("action")).toString();
    const auto files = object.value(QStringLiteral("paths")).toArray();
    if (action == QStringLiteral("show") && files.isEmpty())
        return LaunchRequest{LaunchAction::Show, {}};
    if (action == QStringLiteral("toggle") && files.isEmpty())
        return LaunchRequest{LaunchAction::Toggle, {}};
    if (action == QStringLiteral("ensure_running") && files.isEmpty())
        return LaunchRequest{LaunchAction::EnsureRunning, {}};
    if (action != QStringLiteral("open") || files.isEmpty() || files.size() > maxPaths)
        return {};

    QStringList paths;
    for (const auto &file : files) {
        const auto path = file.toString();
        if (!QDir::isAbsolutePath(path) || path.contains(QChar::Null))
            return {};
        paths.append(QDir::cleanPath(path));
    }
    return LaunchRequest{LaunchAction::Open, std::move(paths)};
}

} // namespace

Instance::Instance(const QString &profile)
    : socketName_(endpoint(profile)),
      lock_(lockPath(socketName_))
{
    lock_.setStaleLockTime(0);
    server_.setSocketOptions(QLocalServer::UserAccessOption);
    server_.setMaxPendingConnections(32);
    connect(&server_, &QLocalServer::newConnection, this, &Instance::acceptConnections);
}

void Instance::onRequest(std::function<void(const LaunchRequest &)> handler)
{
    handler_ = std::move(handler);
}

Instance::Result Instance::start(const LaunchRequest &request)
{
    if (socketName_.isEmpty() || lock_.fileName().isEmpty())
        return Result::Failed;

    const auto message = encode(request);
    if (message.size() > maxRequest || !decode(message))
        return Result::Failed;

    QElapsedTimer timer;
    timer.start();
    do {
        if (lock_.tryLock(0)) {
            QLocalServer::removeServer(socketName_);
            return server_.listen(socketName_) ? Result::Primary : Result::Failed;
        }

        QLocalSocket client;
        client.connectToServer(socketName_);
        if (client.state() != QLocalSocket::ConnectedState && !client.waitForConnected(50)) {
            if (lock_.error() != QLockFile::LockFailedError)
                return Result::Failed;
            QThread::msleep(15);
            continue;
        }

#ifdef Q_OS_WIN
        qint64 pid = 0;
        QString host;
        QString application;
        if (lock_.getLockInfo(&pid, &host, &application) && pid > 0)
            AllowSetForegroundWindow(static_cast<DWORD>(pid));
#endif
        const auto sent = monotonicNanoseconds();
        if (client.write(message) != message.size())
            return Result::Failed;
        while (client.bytesToWrite() > 0) {
            if (!client.waitForBytesWritten(launchTimeoutMs))
                return Result::Failed;
        }
        while (client.bytesAvailable() == 0) {
            if (!client.waitForReadyRead(launchTimeoutMs) && client.bytesAvailable() == 0)
                return Result::Failed;
        }
        if (client.read(1) != "1")
            return Result::Failed;
        trace(QStringLiteral("ipc.acknowledged"), monotonicNanoseconds() - sent);
        return Result::Forwarded;
    } while (timer.elapsed() < launchTimeoutMs);

    return Result::Failed;
}

void Instance::acceptConnections()
{
    while (auto *client = server_.nextPendingConnection()) {
        client->setReadBufferSize(maxRequest + 1);
        connect(client, &QLocalSocket::disconnected, client, &QObject::deleteLater);
        QTimer::singleShot(launchTimeoutMs, client, &QObject::deleteLater);

        const auto receive = [this, client] {
            if (client->canReadLine() && client->bytesAvailable() <= maxRequest) {
                const auto request = decode(client->readLine(maxRequest + 1));
                if (request && client->bytesAvailable() == 0 && handler_) {
                    trace(QStringLiteral("ipc.received.") + actionName(request->action));
                    handler_(*request);
                    client->write("1", 1);
                    client->disconnectFromServer();
                    return;
                }
            } else if (client->bytesAvailable() <= maxRequest) {
                return;
            }

            client->write("0", 1);
            client->disconnectFromServer();
        };
        connect(client, &QLocalSocket::readyRead, client, receive);
        receive();
    }
}

} // namespace somium
