#include "app/trace.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

#include <chrono>

namespace somium {
namespace {

const auto programEntered = std::chrono::steady_clock::now();
QString tracePath;

} // namespace

void enableTrace(const QString &filePath)
{
    tracePath = filePath;
}

qint64 monotonicNanoseconds()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - programEntered).count();
}

void trace(const QString &event, qint64 value)
{
    if (tracePath.isEmpty())
        return;

    QJsonObject record{
        {QStringLiteral("event"), event},
        {QStringLiteral("elapsed_ns"), monotonicNanoseconds()},
    };
    if (value >= 0)
        record.insert(QStringLiteral("value"), value);

    QFile file(tracePath);
    if (file.open(QIODevice::WriteOnly | QIODevice::Append))
        file.write(QJsonDocument(record).toJson(QJsonDocument::Compact) + '\n');
}

} // namespace somium
