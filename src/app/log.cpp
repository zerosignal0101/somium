#include "app/log.h"

#include <QDateTime>
#include <QMutex>
#include <QMutexLocker>
#include <QStringList>

#include <cstdio>
#include <cstdlib>

namespace somium {
namespace {

constexpr qsizetype kMaximumLines = 2000;

QMutex &lock()
{
    static QMutex mutex;
    return mutex;
}

QStringList &lines()
{
    static QStringList stored;
    return stored;
}

QtMessageHandler previous = nullptr;

const char *levelName(QtMsgType type)
{
    switch (type) {
    case QtDebugMsg:
        return "debug";
    case QtInfoMsg:
        return "info";
    case QtWarningMsg:
        return "warn";
    case QtCriticalMsg:
        return "error";
    case QtFatalMsg:
        return "fatal";
    }
    return "log";
}

void capture(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    {
        QMutexLocker guard(&lock());
        auto &stored = lines();
        stored.append(QStringLiteral("%1 %2 %3%4")
                          .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz")),
                               QLatin1String(levelName(type)),
                               context.category && *context.category
                                   ? QStringLiteral("[%1] ").arg(QLatin1String(context.category))
                                   : QString(),
                               message));
        if (stored.size() > kMaximumLines)
            stored.remove(0, stored.size() - kMaximumLines);
    }
    if (previous) {
        previous(type, context, message);
        return;
    }
    // The first install replaces Qt's default handler, which is not exposed for
    // chaining. Printing the message ourselves keeps stderr and the CTest log
    // exactly as loud as before.
    std::fprintf(stderr, "%s\n", message.toLocal8Bit().constData());
    std::fflush(stderr);
    // qFatal is a crash report, not a log line: keep the default handler's
    // promise that the process stops instead of continuing in a broken state.
    if (type == QtFatalMsg)
        std::abort();
}

} // namespace

void installLogCapture()
{
    previous = qInstallMessageHandler(capture);
    // qInstallMessageHandler returns the null handler the first time; make sure
    // the default output is not lost by leaving `previous` null (the default
    // handler prints to stderr and the debugger, which is what we want).
}

void clearCapturedLog()
{
    QMutexLocker guard(&lock());
    lines().clear();
}

QString capturedLog()
{
    QMutexLocker guard(&lock());
    return lines().join(QLatin1Char('\n'));
}

} // namespace somium
