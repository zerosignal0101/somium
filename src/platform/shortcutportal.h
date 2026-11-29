#pragma once

#include <QDBusConnection>
#include <QKeySequence>
#include <QObject>

#include <functional>

class QDBusMessage;
class QDBusObjectPath;

namespace somium {

class ShortcutPortal final : public QObject
{
    Q_OBJECT

public:
    explicit ShortcutPortal(std::function<void(const QString &)> recall,
                            std::function<void()> registrationFailed);
    ~ShortcutPortal() override;

    void bind(QKeyCombination key);

private slots:
    void response(uint code, const QVariantMap &results);
    void activated(const QDBusObjectPath &session, const QString &id, qulonglong timestamp,
                   const QVariantMap &options);
    void closed();

private:
    void request(const QString &method, QVariantList args, QVariantMap options = {});
    void disconnectResponse();
    void close(const QString &object, const QString &interface);
    void fail();

    QDBusConnection bus_ = QDBusConnection::sessionBus();
    std::function<void(const QString &)> recall_;
    std::function<void()> registrationFailed_;
    QString trigger_;
    QString request_;
    QString session_;
    bool bound_ = false;
};

} // namespace somium
