#include "storage/usertags.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>

namespace {

using namespace somium;

int storedSchemaVersion(const QString &database)
{
    const QString name = QStringLiteral("usertags-schema-check");
    int version = -1;
    {
        auto connection = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        connection.setDatabaseName(database);
        if (connection.open()) {
            QSqlQuery query(connection);
            if (query.exec(QStringLiteral("PRAGMA user_version")) && query.next())
                version = query.value(0).toInt();
            query.finish();
            connection.close();
        }
    }
    QSqlDatabase::removeDatabase(name);
    return version;
}

bool schemaAndEditing(const QDir &root)
{
    const auto database = root.filePath(QStringLiteral("profile/user-tags.sqlite"));
    const auto first = root.filePath(QStringLiteral("library/one.wav"));
    const auto second = root.filePath(QStringLiteral("library/two.wav"));
    QString error;
    // Folded duplicates collapse, so the stored list keeps the first spelling.
    if (!changeUserTags(database, {first}, {QStringLiteral("Foley Kit"), QStringLiteral("foley kit"),
                                           QStringLiteral("Rain")}, false, error)
        || !error.isEmpty())
        return false;
    if (loadUserTags(database, error, first).value(first)
            != QStringList{QStringLiteral("Foley Kit"), QStringLiteral("Rain")}
        || !error.isEmpty())
        return false;
    if (storedSchemaVersion(database) != 1)
        return false;
    // A comma cannot round-trip through the editor's field.
    if (changeUserTags(database, {second}, {QStringLiteral("a,b")}, false, error) || error.isEmpty())
        return false;
    return true;
}

bool renameMergesAndRepeats(const QDir &root)
{
    const auto database = root.filePath(QStringLiteral("rename/user-tags.sqlite"));
    const auto source = root.filePath(QStringLiteral("library/source.wav"));
    const auto target = root.filePath(QStringLiteral("library/target.wav"));
    QString error;
    if (!changeUserTags(database, {source}, {QStringLiteral("Loop"), QStringLiteral("Take 2")}, false, error)
        || !changeUserTags(database, {target}, {QStringLiteral("Keep")}, false, error))
        return false;
    if (!renameUserTagPath(database, source, target, error) || !error.isEmpty())
        return false;
    // A resumed batch move repeats this call; it must not drop what it moved.
    if (!renameUserTagPath(database, source, target, error) || !error.isEmpty())
        return false;
    const auto tags = loadUserTags(database, error);
    return error.isEmpty() && !tags.contains(source)
        && tags.value(target) == QStringList{QStringLiteral("Keep"), QStringLiteral("Loop"), QStringLiteral("Take 2")};
}

bool forgetRetiresRows(const QDir &root)
{
    const auto database = root.filePath(QStringLiteral("forget/user-tags.sqlite"));
    const auto gone = root.filePath(QStringLiteral("library/gone.wav"));
    const auto kept = root.filePath(QStringLiteral("library/kept.wav"));
    QString error;
    if (!changeUserTags(database, {gone}, {QStringLiteral("Orphan")}, false, error)
        || !changeUserTags(database, {kept}, {QStringLiteral("Kept")}, false, error))
        return false;
    if (!forgetUserTagPaths(database, {gone}, error) || !error.isEmpty())
        return false;
    const auto tags = loadUserTags(database, error);
    return error.isEmpty() && !tags.contains(gone) && tags.value(kept) == QStringList{QStringLiteral("Kept")}
        && userTagNames(database, error) == QStringList{QStringLiteral("Kept")} && error.isEmpty();
}

bool remapFollowsMovedProfile(const QDir &root)
{
    const auto database = root.filePath(QStringLiteral("remap/user-tags.sqlite"));
    const auto oldRoot = root.filePath(QStringLiteral("old-sounds"));
    const auto newRoot = root.filePath(QStringLiteral("new-sounds"));
    const auto elsewhere = root.filePath(QStringLiteral("elsewhere/near-miss.wav"));
    const auto movedA = QDir(oldRoot).filePath(QStringLiteral("metal/one.wav"));
    const auto movedB = QDir(oldRoot).filePath(QStringLiteral("two.wav"));
    const auto landedA = QDir(newRoot).filePath(QStringLiteral("metal/one.wav"));
    const auto landedB = QDir(newRoot).filePath(QStringLiteral("two.wav"));
    QString error;
    if (!changeUserTags(database, {movedA, movedB, elsewhere},
                        {QStringLiteral("Foley"), QStringLiteral("Rain")}, false, error)
        || !changeUserTags(database, {landedA}, {QStringLiteral("Landed")}, false, error))
        return false;
    const auto map = [oldRoot, newRoot](const QString &path) {
        const auto prefix = oldRoot + u'/';
        return path.startsWith(prefix) ? QDir(newRoot).filePath(path.mid(prefix.size())) : path;
    };
    const auto moved = remapUserTagPaths(database, map, error);
    if (moved != 2 || !error.isEmpty())
        return false;
    const auto tags = loadUserTags(database, error);
    return error.isEmpty() && !tags.contains(movedA) && !tags.contains(movedB)
        && tags.value(landedA) == QStringList{QStringLiteral("Foley"), QStringLiteral("Landed"), QStringLiteral("Rain")}
        && tags.value(landedB) == QStringList{QStringLiteral("Foley"), QStringLiteral("Rain")}
        && tags.value(elsewhere) == QStringList{QStringLiteral("Foley"), QStringLiteral("Rain")}
        && remapUserTagPaths(database, [](const QString &path) { return path; }, error) == 0 && error.isEmpty();
}

bool newerSchemaIsRefused(const QDir &root)
{
    const auto database = root.filePath(QStringLiteral("future/user-tags.sqlite"));
    const auto path = root.filePath(QStringLiteral("library/future.wav"));
    QString error;
    if (!changeUserTags(database, {path}, {QStringLiteral("Earlier")}, false, error))
        return false;
    {
        const QString name = QStringLiteral("usertags-future-writer");
        {
            auto connection = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
            connection.setDatabaseName(database);
            if (!connection.open())
                return false;
            QSqlQuery query(connection);
            if (!query.exec(QStringLiteral("PRAGMA user_version=2")))
                return false;
            connection.close();
        }
        QSqlDatabase::removeDatabase(name);
    }
    error.clear();
    const auto before = loadUserTags(database, error);
    if (error.isEmpty() || before.contains(path))
        return false;
    error.clear();
    if (changeUserTags(database, {path}, {QStringLiteral("Later")}, false, error) || error.isEmpty())
        return false;
    // The refusal must not rewrite what the newer build wrote.
    return storedSchemaVersion(database) == 2;
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    QTemporaryDir workspace;
    if (!workspace.isValid())
        return 1;
    const QDir root(QFileInfo(workspace.path()).canonicalFilePath());
    if (!schemaAndEditing(root)) {
        qCritical("User tag editing, folding, or schema stamping failed.");
        return 1;
    }
    if (!renameMergesAndRepeats(root)) {
        qCritical("User tags did not follow a rename, or a repeated rename dropped them.");
        return 1;
    }
    if (!forgetRetiresRows(root)) {
        qCritical("User tags survived a path being forgotten.");
        return 1;
    }
    if (!remapFollowsMovedProfile(root)) {
        qCritical("User tags did not follow a moved profile through path remapping.");
        return 1;
    }
    if (!newerSchemaIsRefused(root)) {
        qCritical("A user tag database from a newer build was read or rewritten.");
        return 1;
    }
    return 0;
}
