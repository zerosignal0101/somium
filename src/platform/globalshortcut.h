#pragma once

#include <QKeySequence>

#include <functional>
#include <memory>

namespace somium {

class GlobalShortcut
{
public:
    GlobalShortcut();
    ~GlobalShortcut();

    static bool supported();
    static bool valid(const QKeySequence &key);
    bool activate(const QKeySequence &key, std::function<void(const QString &)> recall,
                  std::function<void()> registrationFailed);

private:
    struct Platform;
    std::unique_ptr<Platform> platform_;
};

} // namespace somium
