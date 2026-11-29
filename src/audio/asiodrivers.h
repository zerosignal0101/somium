#pragma once

#include <QSettings>

namespace somium {

inline QSettings asioDriverRegistry()
{
    return QSettings(QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\ASIO"), QSettings::NativeFormat);
}

inline QString asioDriverDescription(const QSettings &registry, const QString &name)
{
    const auto description = registry.value(name + QStringLiteral("/Description")).toString();
    return description.isEmpty() ? name : description;
}

} // namespace somium
