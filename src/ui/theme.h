#pragma once

#include <QPalette>
#include <QStringList>

namespace somium {

struct ThemePack
{
    QString name;
    QPalette palette;
};

QStringList availableThemes(const QString &directory);
ThemePack loadTheme(const QString &directory, const QString &id, QString &error);
QString importTheme(const QString &directory, const QString &path, QString &error);

} // namespace somium
