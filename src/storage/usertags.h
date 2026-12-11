#pragma once

#include <QHash>
#include <QStringList>

namespace somium {

using UserTags = QHash<QString, QStringList>;

QStringList normalizeUserTags(const QStringList &input, QString &error);
UserTags loadUserTags(const QString &databasePath, QString &error, const QString &path = {});
// Tags for a selection, fetched in bounded batches so a large selection does not
// exceed SQLite's parameter limit.
UserTags loadUserTagsForPaths(const QString &databasePath, const QStringList &paths, QString &error);
// Every distinct tag in the profile, for the editor's completion list.
QStringList userTagNames(const QString &databasePath, QString &error);
bool changeUserTags(const QString &databasePath, const QStringList &paths, const QStringList &tags,
                    bool remove, QString &error);
bool renameUserTagPath(const QString &databasePath, const QString &previous, const QString &next, QString &error);

} // namespace somium
