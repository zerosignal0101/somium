#include "platform/appearance.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QStandardPaths>
#include <QStyleHints>

#include <cmath>
#include <optional>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

#ifdef Q_OS_LINUX
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusVariant>
#include <QSettings>
#endif

namespace somium {
namespace {

SystemAppearance &store()
{
    static SystemAppearance appearance;
    return appearance;
}

double luminance(const QColor &color)
{
    const auto linear = [](double channel) {
        return channel <= 0.04045 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF()) + 0.0722 * linear(color.blueF());
}

#ifdef Q_OS_LINUX

// The appearance portal is the one place GNOME, KDE and the tiling desktops
// agree on. ReadOne answers synchronously; the short timeout keeps a session
// without a portal service from holding up startup.
std::optional<QVariant> portalSetting(const char *key)
{
    const auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return std::nullopt;
    QDBusMessage call = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.portal.Desktop"),
        QStringLiteral("/org/freedesktop/portal/desktop"),
        QStringLiteral("org.freedesktop.portal.Settings"), QStringLiteral("ReadOne"));
    call << QStringLiteral("org.freedesktop.appearance") << QString::fromLatin1(key);
    const auto reply = bus.call(call, QDBus::Block, 300);
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty())
        return std::nullopt;
    auto value = reply.arguments().constFirst();
    if (value.canConvert<QDBusVariant>())
        value = value.value<QDBusVariant>().variant();
    return value;
}

std::optional<bool> gtkAnimationSetting()
{
    const auto path = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
        + QStringLiteral("/gtk-3.0/settings.ini");
    QSettings settings(path, QSettings::IniFormat);
    const auto value = settings.value(QStringLiteral("gtk-enable-animations"));
    if (!value.isValid())
        return std::nullopt;
    return value.toBool();
}

#endif

} // namespace

SystemAppearance captureSystemAppearance(const QPalette &desktopPalette)
{
    SystemAppearance appearance;
    appearance.palette = desktopPalette;

    if (const auto *hints = QGuiApplication::styleHints())
        appearance.colorScheme = hints->colorScheme();

    // X11 without a desktop portal leaves the scheme unknown; the desktop
    // palette is the remaining evidence, and a mid-grey window keeps the
    // light sheet that the platform default has always used.
    if (appearance.colorScheme == Qt::ColorScheme::Unknown) {
        const auto window = appearance.palette.color(QPalette::Window);
        if (window.isValid())
            appearance.colorScheme = luminance(window) < 0.18 ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light;
    }

#ifdef Q_OS_WIN
    HIGHCONTRASTW contrast{};
    contrast.cbSize = sizeof(contrast);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0))
        appearance.highContrast = (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
    BOOL animations = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0))
        appearance.reduceMotion = animations == FALSE;
#elif defined(Q_OS_LINUX)
    if (const auto contrast = portalSetting("contrast"); contrast && contrast->isValid())
        appearance.highContrast = contrast->toUInt() != 0;
    if (const auto animations = portalSetting("enable-animations"); animations && animations->isValid())
        appearance.reduceMotion = !animations->toBool();
    else if (const auto gtk = gtkAnimationSetting())
        appearance.reduceMotion = !*gtk;
#endif

    store() = appearance;
    return appearance;
}

const SystemAppearance &systemAppearance()
{
    return store();
}

bool motionReduced(MotionSetting setting)
{
    switch (setting) {
    case MotionSetting::Reduced:
        return true;
    case MotionSetting::Full:
        return false;
    case MotionSetting::System:
        return store().reduceMotion;
    }
    return false;
}

} // namespace somium
