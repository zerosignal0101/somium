#include "app/localization.h"

#include <QCoreApplication>
#include <QDebug>
#include <QLocale>
#include <QTranslator>

namespace somium {
namespace {

QTranslator *loaded = nullptr;
QString active = QStringLiteral("en");

QString install(QCoreApplication &application, const QLocale &locale)
{
    if (loaded) {
        application.removeTranslator(loaded);
        delete loaded;
        loaded = nullptr;
    }
    active = QStringLiteral("en");
    if (locale.language() == QLocale::English || locale.language() == QLocale::C) {
        qInfo("Interface locale: en (source strings)");
        return active;
    }

    auto *translator = new QTranslator(&application);
    // Qt searches somium_<language>_<territory>.qm, then the language alone, so
    // a zh_CN desktop still finds a future somium_zh.qm.
    if (!translator->load(locale, QStringLiteral("somium"), QStringLiteral("_"), QStringLiteral(":/i18n"))) {
        delete translator;
        qInfo("Interface locale: en (no catalogue for %s)", qUtf8Printable(locale.name()));
        return active;
    }
    application.installTranslator(translator);
    loaded = translator;
    active = locale.name();
    qInfo("Interface locale: %s", qUtf8Printable(active));
    return active;
}

} // namespace

QString installTranslator(QCoreApplication &application, const QString &preference)
{
    if (preference.isEmpty() || preference == QStringLiteral("system"))
        return install(application, QLocale::system());
    return install(application, QLocale(preference));
}

QString interfaceLocale()
{
    return active;
}

} // namespace somium
