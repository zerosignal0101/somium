#pragma once

#include <QHash>
#include <QStringList>

#include <functional>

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
// Moves the tags of one path to another, merging with whatever the destination
// already carries. Safe to repeat: a resumed rename or batch move that already
// migrated its tags leaves them where they are instead of dropping them.
bool renameUserTagPath(const QString &databasePath, const QString &previous, const QString &next, QString &error);
// Drops every tag of the given paths, for files that left the library through
// the Trash instead of a rename.
bool forgetUserTagPaths(const QString &databasePath, const QStringList &paths, QString &error);
// Rewrites stored paths through `map` so tags follow a profile that moved
// between platforms through its Path Aliases. Returns how many paths changed.
int remapUserTagPaths(const QString &databasePath, const std::function<QString(const QString &)> &map,
                      QString &error);

} // namespace somium
