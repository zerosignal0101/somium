#include "storage/usertags.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>

namespace somium {
namespace {

constexpr int maxTagsPerFile = 64;
constexpr int maxTagLength = 100;

QString tr(const char *text)
{
    return QCoreApplication::translate("UserTags", text);
}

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
            error = tr("Each tag must fit on one line and use at most 100 characters without commas.");
            return {};
        }
        const auto folded = text.toCaseFolded();
        if (!seen.contains(folded)) {
            normalized.append(text);
            seen.insert(folded);
        }
    }
    if (normalized.size() > maxTagsPerFile) {
        error = tr("A file can have up to 64 user tags.");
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
        error = tr("Could not create the profile directory for user tags.");
        return false;
    }
    TagConnection connection(databasePath, false);
    auto &database = connection.database;
    if (!database.isOpen()) {
        error = database.lastError().text();
        return false;
    }
    QSqlQuery setup(database);
    if (!setup.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS user_tags (path TEXT NOT NULL, folded TEXT NOT NULL,"
                                   " tag TEXT NOT NULL, PRIMARY KEY (path, folded)) WITHOUT ROWID"))) {
        error = setup.lastError().text();
        return false;
    }
    if (!database.transaction()) {
        error = database.lastError().text();
        return false;
    }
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
            error = tr("Tags require absolute file paths.");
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
                error = count.lastError().isValid() ? count.lastError().text() : tr("Could not count user tags.");
            else if (count.value(0).toInt() > maxTagsPerFile)
                error = tr("A file can have up to 64 user tags. %1").arg(path);
            count.finish();
        }
    }
    if (error.isEmpty() && database.commit())
        return true;
    if (error.isEmpty())
        error = database.lastError().text();
    database.rollback();
    return false;
}

bool renameUserTagPath(const QString &databasePath, const QString &previous, const QString &next, QString &error)
{
    if (!QFileInfo::exists(databasePath) || previous == next)
        return true;
    TagConnection connection(databasePath, false);
    auto &database = connection.database;
    if (!database.isOpen() || !database.transaction()) {
        error = database.lastError().text();
        return false;
    }
    QSqlQuery remove(database), move(database);
    bool valid = remove.prepare(QStringLiteral("DELETE FROM user_tags WHERE path=?"))
        && move.prepare(QStringLiteral("UPDATE user_tags SET path=? WHERE path=?"));
    if (valid) {
        remove.addBindValue(next);
        move.addBindValue(next);
        move.addBindValue(previous);
        valid = remove.exec() && move.exec();
    }
    if (valid && database.commit())
        return true;
    error = remove.lastError().isValid() ? remove.lastError().text()
        : move.lastError().isValid() ? move.lastError().text() : database.lastError().text();
    database.rollback();
    return false;
}

} // namespace somium
