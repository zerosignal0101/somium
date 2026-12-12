#include "storage/usertags.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QPair>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>

#include <utility>

namespace somium {
namespace {

constexpr int maxTagsPerFile = 64;
constexpr int maxTagLength = 100;
// The tag table has never changed shape. The stamp is what lets a later build
// tell an old file from one it can no longer read, and a tag database is user
// data, so an unknown newer version is refused instead of rewritten.
constexpr int schemaVersion = 1;

struct UserTagsText {
    Q_DECLARE_TR_FUNCTIONS(UserTags)
};

class TagConnection
{
    QString name_;

public:
    TagConnection(const QString &path, bool readOnly)
        : name_(QUuid::createUuid().toString(QUuid::WithoutBraces)),
          database(QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name_))
    {
        database.setConnectOptions(readOnly ? QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=1000")
                                            : QStringLiteral("QSQLITE_BUSY_TIMEOUT=1000"));
        database.setDatabaseName(path);
        database.open();
    }

    ~TagConnection()
    {
        database = {};
        QSqlDatabase::removeDatabase(name_);
    }

    QSqlDatabase database;
};

bool readSchemaVersion(QSqlDatabase &database, int &version, QString &error)
{
    QSqlQuery query(database);
    if (!query.exec(QStringLiteral("PRAGMA user_version"))) {
        error = query.lastError().text();
        return false;
    }
    if (!query.next()) {
        error = UserTagsText::tr("Could not read the user tag schema version.");
        return false;
    }
    version = query.value(0).toInt();
    return true;
}

bool verifySchema(QSqlDatabase &database, QString &error)
{
    int version = 0;
    if (!readSchemaVersion(database, version, error))
        return false;
    if (version > schemaVersion) {
        error = UserTagsText::tr("The user tag database was written by a newer version of Somium. Update Somium before editing tags.");
        return false;
    }
    return true;
}

// Writing paths may create the table; reading paths only check that the file
// was not written by a build this one does not understand.
bool prepareSchema(QSqlDatabase &database, QString &error)
{
    int version = 0;
    if (!readSchemaVersion(database, version, error))
        return false;
    if (version > schemaVersion) {
        error = UserTagsText::tr("The user tag database was written by a newer version of Somium. Update Somium before editing tags.");
        return false;
    }
    QSqlQuery setup(database);
    if (!setup.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS user_tags (path TEXT NOT NULL, folded TEXT NOT NULL,"
                                   " tag TEXT NOT NULL, PRIMARY KEY (path, folded)) WITHOUT ROWID"))) {
        error = setup.lastError().text();
        return false;
    }
    if (version != schemaVersion
        && !setup.exec(QStringLiteral("PRAGMA user_version=%1").arg(schemaVersion))) {
        error = setup.lastError().text();
        return false;
    }
    return true;
}

bool begin(QSqlDatabase &database, QString &error)
{
    if (database.transaction())
        return true;
    error = database.lastError().text();
    return false;
}

bool finish(QSqlDatabase &database, QString &error)
{
    if (database.commit())
        return true;
    if (error.isEmpty())
        error = database.lastError().text();
    database.rollback();
    return false;
}

} // namespace

QStringList normalizeUserTags(const QStringList &input, QString &error)
{
    QStringList normalized;
    QSet<QString> seen;
    for (const auto &tag : input) {
        const auto text = tag.trimmed().normalized(QString::NormalizationForm_KC);
        if (text.isEmpty())
            continue;
        if (text.size() > maxTagLength || !text.isValidUtf16() || text.contains(u'\n') || text.contains(u'\r')
            || text.contains(u',') || text.contains(QChar::Null)) {
            error = UserTagsText::tr("Each tag must fit on one line and use at most 100 characters without commas.");
            return {};
        }
        const auto folded = text.toCaseFolded();
        if (!seen.contains(folded)) {
            normalized.append(text);
            seen.insert(folded);
        }
    }
    if (normalized.size() > maxTagsPerFile) {
        error = UserTagsText::tr("A file can have up to 64 user tags.");
        return {};
    }
    return normalized;
}

UserTags loadUserTags(const QString &databasePath, QString &error, const QString &path)
{
    UserTags result;
    if (databasePath.isEmpty() || !QFileInfo::exists(databasePath))
        return result;
    TagConnection connection(databasePath, true);
    if (!connection.database.isOpen()) {
        error = connection.database.lastError().text();
        return result;
    }
    if (!verifySchema(connection.database, error))
        return result;
    QSqlQuery query(connection.database);
    query.setForwardOnly(true);
    const auto statement = path.isEmpty() ? QStringLiteral("SELECT path, tag FROM user_tags ORDER BY path, folded")
        : QStringLiteral("SELECT path, tag FROM user_tags WHERE path=? ORDER BY folded");
    if (!query.prepare(statement)) {
        error = query.lastError().text();
        return result;
    }
    if (!path.isEmpty())
        query.addBindValue(path);
    if (!query.exec()) {
        error = query.lastError().text();
        return result;
    }
    while (query.next())
        result[query.value(0).toString()].append(query.value(1).toString());
    if (query.lastError().isValid()) {
        error = query.lastError().text();
        return {};
    }
    return result;
}

UserTags loadUserTagsForPaths(const QString &databasePath, const QStringList &paths, QString &error)
{
    UserTags result;
    if (databasePath.isEmpty() || paths.isEmpty() || !QFileInfo::exists(databasePath))
        return result;
    TagConnection connection(databasePath, true);
    if (!connection.database.isOpen()) {
        error = connection.database.lastError().text();
        return result;
    }
    if (!verifySchema(connection.database, error))
        return result;
    constexpr qsizetype batch = 400;
    QSqlQuery query(connection.database);
    query.setForwardOnly(true);
    for (qsizetype offset = 0; offset < paths.size(); offset += batch) {
        const auto count = qMin(batch, paths.size() - offset);
        QString statement = QStringLiteral("SELECT path, tag FROM user_tags WHERE path IN (");
        statement += QStringLiteral("?,").repeated(count).chopped(1) + QStringLiteral(") ORDER BY path, folded");
        if (!query.prepare(statement)) {
            error = query.lastError().text();
            return {};
        }
        for (qsizetype index = 0; index < count; ++index)
            query.addBindValue(QDir::cleanPath(paths.at(offset + index)));
        if (!query.exec()) {
            error = query.lastError().text();
            return {};
        }
        while (query.next())
            result[query.value(0).toString()].append(query.value(1).toString());
    }
    return result;
}

QStringList userTagNames(const QString &databasePath, QString &error)
{
    QStringList names;
    if (databasePath.isEmpty() || !QFileInfo::exists(databasePath))
        return names;
    TagConnection connection(databasePath, true);
    if (!connection.database.isOpen()) {
        error = connection.database.lastError().text();
        return names;
    }
    if (!verifySchema(connection.database, error))
        return names;
    QSqlQuery query(connection.database);
    query.setForwardOnly(true);
    if (!query.exec(QStringLiteral("SELECT tag FROM user_tags GROUP BY folded ORDER BY folded LIMIT 5000"))) {
        error = query.lastError().text();
        return names;
    }
    while (query.next())
        names.append(query.value(0).toString());
    return names;
}

bool changeUserTags(const QString &databasePath, const QStringList &paths, const QStringList &tags,
                    bool remove, QString &error)
{
    const auto names = normalizeUserTags(tags, error);
    if (!error.isEmpty() || databasePath.isEmpty() || paths.isEmpty() || names.isEmpty())
        return false;
    if (!QDir().mkpath(QFileInfo(databasePath).absolutePath())) {
        error = UserTagsText::tr("Could not create the profile directory for user tags.");
        return false;
    }
    TagConnection connection(databasePath, false);
    auto &database = connection.database;
    if (!database.isOpen()) {
        error = database.lastError().text();
        return false;
    }
    if (!prepareSchema(database, error) || !begin(database, error))
        return false;
    QSqlQuery edit(database), count(database);
    const auto prepared = edit.prepare(remove ? QStringLiteral("DELETE FROM user_tags WHERE path=? AND folded=?")
        : QStringLiteral("INSERT OR IGNORE INTO user_tags (path, folded, tag) VALUES (?, ?, ?)"))
        && count.prepare(QStringLiteral("SELECT COUNT(*) FROM user_tags WHERE path=?"));
    if (!prepared)
        error = edit.lastError().isValid() ? edit.lastError().text() : count.lastError().text();
    for (const auto &input : paths) {
        if (!error.isEmpty())
            break;
        const auto path = QDir::cleanPath(input);
        if (!QDir::isAbsolutePath(path)) {
            error = UserTagsText::tr("Tags require absolute file paths.");
            break;
        }
        for (const auto &tag : names) {
            edit.bindValue(0, path);
            edit.bindValue(1, tag.toCaseFolded());
            if (!remove)
                edit.bindValue(2, tag);
            if (!edit.exec()) {
                error = edit.lastError().text();
                break;
            }
        }
        if (!remove && error.isEmpty()) {
            count.bindValue(0, path);
            if (!count.exec() || !count.next())
                error = count.lastError().isValid() ? count.lastError().text() : UserTagsText::tr("Could not count user tags.");
            else if (count.value(0).toInt() > maxTagsPerFile)
                error = UserTagsText::tr("A file can have up to 64 user tags. %1").arg(path);
            count.finish();
        }
    }
    if (error.isEmpty())
        return finish(database, error);
    database.rollback();
    return false;
}

bool renameUserTagPath(const QString &databasePath, const QString &previous, const QString &next, QString &error)
{
    if (!QFileInfo::exists(databasePath) || previous == next)
        return true;
    TagConnection connection(databasePath, false);
    auto &database = connection.database;
    if (!database.isOpen()) {
        error = database.lastError().text();
        return false;
    }
    if (!prepareSchema(database, error) || !begin(database, error))
        return false;
    // Copy-then-delete instead of UPDATE: a move that already reached the
    // destination on an earlier attempt keeps its tags, and an interrupted
    // rename can be repeated without the second pass deleting what the first
    // one wrote.
    QSqlQuery copy(database), drop(database);
    bool valid = copy.prepare(QStringLiteral(
        "INSERT OR IGNORE INTO user_tags (path, folded, tag) SELECT ?, folded, tag FROM user_tags WHERE path=?"))
        && drop.prepare(QStringLiteral("DELETE FROM user_tags WHERE path=?"));
    if (valid) {
        copy.addBindValue(QDir::cleanPath(next));
        copy.addBindValue(previous);
        drop.addBindValue(previous);
        valid = copy.exec() && drop.exec();
    }
    if (valid)
        return finish(database, error);
    error = copy.lastError().isValid() ? copy.lastError().text()
        : drop.lastError().isValid() ? drop.lastError().text()
        : database.lastError().isValid() ? database.lastError().text() : UserTagsText::tr("Could not move the user tags.");
    database.rollback();
    return false;
}

bool forgetUserTagPaths(const QString &databasePath, const QStringList &paths, QString &error)
{
    if (databasePath.isEmpty() || paths.isEmpty() || !QFileInfo::exists(databasePath))
        return true;
    TagConnection connection(databasePath, false);
    auto &database = connection.database;
    if (!database.isOpen()) {
        error = database.lastError().text();
        return false;
    }
    if (!verifySchema(database, error) || !begin(database, error))
        return false;
    QSqlQuery drop(database);
    if (!drop.prepare(QStringLiteral("DELETE FROM user_tags WHERE path=?"))) {
        error = drop.lastError().text();
        database.rollback();
        return false;
    }
    for (const auto &input : paths) {
        drop.bindValue(0, QDir::cleanPath(input));
        if (!drop.exec()) {
            error = drop.lastError().text();
            database.rollback();
            return false;
        }
    }
    return finish(database, error);
}

int remapUserTagPaths(const QString &databasePath, const std::function<QString(const QString &)> &map,
                      QString &error)
{
    if (databasePath.isEmpty() || !map || !QFileInfo::exists(databasePath))
        return 0;
    TagConnection connection(databasePath, false);
    auto &database = connection.database;
    if (!database.isOpen()) {
        error = database.lastError().text();
        return 0;
    }
    if (!verifySchema(database, error))
        return 0;

    QStringList stored;
    {
        QSqlQuery read(database);
        read.setForwardOnly(true);
        if (!read.exec(QStringLiteral("SELECT DISTINCT path FROM user_tags"))) {
            error = read.lastError().text();
            return 0;
        }
        while (read.next())
            stored.append(read.value(0).toString());
    }
    // Map outside the transaction: a path alias may be asked to look at the
    // file system, and an open write transaction would hold the database while
    // it does.
    QList<QPair<QString, QString>> moves;
    for (const auto &path : std::as_const(stored)) {
        // The mapping is the caller's, and it already returns the form stored
        // elsewhere in the profile; cleaning it here would fold the leading
        // double slash a UNC path needs.
        const auto mapped = map(path);
        if (!mapped.isEmpty() && mapped != path && !mapped.contains(QChar::Null))
            moves.append({path, mapped});
    }
    if (moves.isEmpty())
        return 0;
    if (!begin(database, error))
        return 0;
    QSqlQuery copy(database), drop(database);
    if (!copy.prepare(QStringLiteral(
            "INSERT OR IGNORE INTO user_tags (path, folded, tag) SELECT ?, folded, tag FROM user_tags WHERE path=?"))
        || !drop.prepare(QStringLiteral("DELETE FROM user_tags WHERE path=?"))) {
        error = copy.lastError().isValid() ? copy.lastError().text()
            : drop.lastError().isValid() ? drop.lastError().text() : UserTagsText::tr("Could not move the user tags.");
        database.rollback();
        return 0;
    }
    int moved = 0;
    for (const auto &[previous, next] : moves) {
        copy.bindValue(0, next);
        copy.bindValue(1, previous);
        drop.bindValue(0, previous);
        if (!copy.exec() || !drop.exec()) {
            error = copy.lastError().isValid() ? copy.lastError().text() : drop.lastError().text();
            break;
        }
        ++moved;
    }
    if (error.isEmpty() && finish(database, error))
        return moved;
    if (error.isEmpty())
        error = database.lastError().text();
    database.rollback();
    return 0;
}

} // namespace somium
