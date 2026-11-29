#pragma once

#include <QLocalServer>
#include <QLockFile>
#include <QStringList>

#include <functional>

namespace somium {

enum class LaunchAction
{
    Show,
    Toggle,
    Open,
    EnsureRunning,
};

struct LaunchRequest
{
    LaunchAction action = LaunchAction::Show;
    QStringList paths;
};

class Instance final : public QObject
{
public:
    enum class Result
    {
        Primary,
        Forwarded,
        Failed,
    };

    explicit Instance(const QString &profile);

    Result start(const LaunchRequest &request);
    void onRequest(std::function<void(const LaunchRequest &)> handler);

private:
    void acceptConnections();

    QString socketName_;
    QLockFile lock_;
    QLocalServer server_;
    std::function<void(const LaunchRequest &)> handler_;
};

} // namespace somium
