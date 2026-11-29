#include "platform/shortcutportal.h"

#include <QDBusArgument>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QUuid>

namespace somium {

struct PortalShortcut
{
    QString id;
    QVariantMap properties;
};

QDBusArgument &operator<<(QDBusArgument &argument, const PortalShortcut &shortcut)
{
    argument.beginStructure();
    argument << shortcut.id << shortcut.properties;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, PortalShortcut &shortcut)
{
    argument.beginStructure();
    argument >> shortcut.id >> shortcut.properties;
    argument.endStructure();
    return argument;
}

} // namespace somium

Q_DECLARE_METATYPE(somium::PortalShortcut)

namespace somium {
namespace {

const auto service = QStringLiteral("org.freedesktop.portal.Desktop");
const auto desktop = QStringLiteral("/org/freedesktop/portal/desktop");
const auto shortcutsInterface = QStringLiteral("org.freedesktop.portal.GlobalShortcuts");
const auto requestInterface = QStringLiteral("org.freedesktop.portal.Request");
const auto sessionInterface = QStringLiteral("org.freedesktop.portal.Session");
const auto recallId = QStringLiteral("toggle-window");

QString token()
{
    return QStringLiteral("somium_") + QUuid::createUuid().toString(QUuid::Id128);
}

QString triggerText(QKeyCombination key)
{
    const auto modifiers = key.keyboardModifiers();
    QStringList parts;
    if (modifiers.testFlag(Qt::ControlModifier))
        parts.append(QStringLiteral("CTRL"));
    if (modifiers.testFlag(Qt::AltModifier))
        parts.append(QStringLiteral("ALT"));
    if (modifiers.testFlag(Qt::ShiftModifier))
        parts.append(QStringLiteral("SHIFT"));
    if (modifiers.testFlag(Qt::MetaModifier))
        parts.append(QStringLiteral("LOGO"));
    const auto code = key.key();
    if (code >= Qt::Key_F1 && code <= Qt::Key_F11)
        parts.append(QStringLiteral("F%1").arg(1 + code - Qt::Key_F1));
    else if (code == Qt::Key_Space)
        parts.append(QStringLiteral("space"));
    else
        parts.append(QString(QChar(static_cast<char16_t>(code)).toLower()));
    return parts.join(u'+');
}

} // namespace

ShortcutPortal::ShortcutPortal(std::function<void(const QString &)> recall,
                               std::function<void()> registrationFailed)
    : recall_(std::move(recall)), registrationFailed_(std::move(registrationFailed))
{
    qDBusRegisterMetaType<PortalShortcut>();
    qDBusRegisterMetaType<QList<PortalShortcut>>();
    auto *watcher = new QDBusServiceWatcher(service, bus_, QDBusServiceWatcher::WatchForUnregistration, this);
    connect(watcher, &QDBusServiceWatcher::serviceUnregistered, this, [this] {
        if (!request_.isEmpty() || !session_.isEmpty())
            fail();
    });
}

ShortcutPortal::~ShortcutPortal()
{
    close(request_, requestInterface);
    close(session_, sessionInterface);
}

void ShortcutPortal::bind(QKeyCombination key)
{
    trigger_ = triggerText(key);
    if (!bus_.isConnected() || !bus_.connect(service, desktop, shortcutsInterface, QStringLiteral("Activated"),
                this, SLOT(activated(QDBusObjectPath,QString,qulonglong,QVariantMap)))) {
        fail();
        return;
    }
    request(QStringLiteral("CreateSession"), {}, {{QStringLiteral("session_handle_token"), token()}});
}

void ShortcutPortal::request(const QString &method, QVariantList args, QVariantMap options)
{
    const auto handleToken = token();
    options.insert(QStringLiteral("handle_token"), handleToken);
    args.append(options);
    auto sender = bus_.baseService().mid(1);
    sender.replace(u'.', u'_');
    request_ = desktop + QStringLiteral("/request/") + sender + u'/' + handleToken;
    const auto responseSignal = QStringLiteral("Response");
    if (!bus_.connect(service, request_, requestInterface, responseSignal, this, SLOT(response(uint,QVariantMap)))) {
        fail();
        return;
    }
    auto call = QDBusMessage::createMethodCall(service, desktop, shortcutsInterface, method);
    call.setArguments(args);
    auto *pending = new QDBusPendingCallWatcher(bus_.asyncCall(call), this);
    const auto expected = request_;
    connect(pending, &QDBusPendingCallWatcher::finished, this, [this, expected, responseSignal](QDBusPendingCallWatcher *watcher) {
        const QDBusPendingReply<QDBusObjectPath> reply = *watcher;
        watcher->deleteLater();
        if (request_ != expected)
            return;
        if (reply.isError() || reply.value().path().isEmpty()) {
            fail();
            return;
        }
        if (reply.value().path() != expected) {
            disconnectResponse();
            request_ = reply.value().path();
            if (!bus_.connect(service, request_, requestInterface, responseSignal, this, SLOT(response(uint,QVariantMap))))
                fail();
        }
    });
}

void ShortcutPortal::response(uint code, const QVariantMap &results)
{
    disconnectResponse();
    request_.clear();
    if (code != 0) {
        fail();
        return;
    }
    if (session_.isEmpty()) {
        session_ = results.value(QStringLiteral("session_handle")).toString();
        if (session_.isEmpty() || !bus_.connect(service, session_, sessionInterface, QStringLiteral("Closed"),
                                                this, SLOT(closed()))) {
            fail();
            return;
        }
        const QList<PortalShortcut> shortcuts{
            {recallId, {{QStringLiteral("description"), tr("Toggle the Somium window")},
                        {QStringLiteral("preferred_trigger"), trigger_}}}
        };
        request(QStringLiteral("BindShortcuts"), {QVariant::fromValue(QDBusObjectPath(session_)),
                QVariant::fromValue(shortcuts), QString{}});
        return;
    }
    const auto shortcuts = qdbus_cast<QList<PortalShortcut>>(results.value(QStringLiteral("shortcuts")));
    for (const auto &shortcut : shortcuts) {
        if (shortcut.id == recallId) {
            bound_ = true;
            return;
        }
    }
    fail();
}

void ShortcutPortal::activated(const QDBusObjectPath &session, const QString &id, qulonglong,
                               const QVariantMap &options)
{
    if (bound_ && session.path() == session_ && id == recallId)
        recall_(options.value(QStringLiteral("activation_token")).toString());
}

void ShortcutPortal::closed()
{
    session_.clear();
    fail();
}

void ShortcutPortal::disconnectResponse()
{
    bus_.disconnect(service, request_, requestInterface, QStringLiteral("Response"), this, SLOT(response(uint,QVariantMap)));
}

void ShortcutPortal::close(const QString &object, const QString &interface)
{
    if (!object.isEmpty())
        bus_.call(QDBusMessage::createMethodCall(service, object, interface, QStringLiteral("Close")), QDBus::NoBlock);
}

void ShortcutPortal::fail()
{
    bound_ = false;
    if (!request_.isEmpty()) {
        disconnectResponse();
        close(request_, requestInterface);
        request_.clear();
    }
    if (!session_.isEmpty()) {
        bus_.disconnect(service, session_, sessionInterface, QStringLiteral("Closed"), this, SLOT(closed()));
        close(session_, sessionInterface);
        session_.clear();
    }
    registrationFailed_();
}

} // namespace somium
