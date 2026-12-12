#pragma once

#include <QString>

class QCoreApplication;

namespace somium {

// Installs the interface catalogue that matches `preference`: "system" follows
// the desktop locale, "en" leaves the English source in place, and a Qt locale
// name such as "zh_CN" picks that catalogue. Returns the locale that ended up
// in effect, which is what the About and Diagnostics windows report.
QString installTranslator(QCoreApplication &application, const QString &preference);
QString interfaceLocale();

} // namespace somium
