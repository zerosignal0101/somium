#include "app/localization.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QLibraryInfo>
#include <QLocale>
#include <QTranslator>

namespace somium {
namespace {

QTranslator *loaded = nullptr;
QTranslator *qtLoaded = nullptr;
QString active = QStringLiteral("en");

void unload(QCoreApplication &application, QTranslator *&translator)
{
    if (!translator)
        return;
    application.removeTranslator(translator);
    delete translator;
    translator = nullptr;
}

// Standard buttons, the file dialog and the line-edit context menu are drawn by
// Qt itself, so Cancel, Save and Close only follow the interface language once
// the matching qtbase catalogue is installed next to ours.
void loadQtCatalogue(QCoreApplication &application, const QLocale &locale)
{
    const QStringList roots{
        QLibraryInfo::path(QLibraryInfo::TranslationsPath),
        QCoreApplication::applicationDirPath() + QStringLiteral("/translations"),
    };
    for (const auto &root : roots) {
        if (root.isEmpty())
            continue;
        auto *translator = new QTranslator(&application);
        if (translator->load(locale, QStringLiteral("qtbase"), QStringLiteral("_"), root)) {
            application.installTranslator(translator);
            qtLoaded = translator;
            return;
        }
        delete translator;
    }
    qInfo("Qt locale: en (no qtbase catalogue for %s)", qUtf8Printable(locale.name()));
}

QString install(QCoreApplication &application, const QLocale &locale)
{
    unload(application, loaded);
    unload(application, qtLoaded);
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
    loadQtCatalogue(application, locale);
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
