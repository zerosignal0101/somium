#pragma once

#include <QHash>
#include <QStringList>

namespace somium {

using UserTags = QHash<QString, QStringList>;

QStringList normalizeUserTags(const QStringList &input, QString &error);
UserTags loadUserTags(const QString &databasePath, QString &error, const QString &path = {});
bool changeUserTags(const QString &databasePath, const QStringList &paths, const QStringList &tags,
                    bool remove, QString &error);
bool renameUserTagPath(const QString &databasePath, const QString &previous, const QString &next, QString &error);

} // namespace somium
