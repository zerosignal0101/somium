#include "search/libraryindex.h"

#include "audio/decoder.h"
#include "audio/midifile.h"
#include "library/directory.h"
#include "metadata/aiffmarkers.h"
#include "metadata/tagencoding.h"
#include "storage/usertags.h"

#include <QDir>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QFuture>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <queue>
#include <vector>

namespace somium {
namespace {

class Connection
{
public:
    Connection(const QString &path, const QString &options)
        : name_(QUuid::createUuid().toString(QUuid::WithoutBraces)),
          database(QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name_))
    {
        database.setConnectOptions(options);
        database.setDatabaseName(path);
        database.open();
    }

    ~Connection()
    {
        database = {};
        QSqlDatabase::removeDatabase(name_);
    }

private:
    QString name_;

public:
    QSqlDatabase database;
};

bool execute(QSqlQuery &query, QString &error)
{
    if (query.exec())
        return true;
    error = query.lastError().text();
    return false;
}

bool execute(QSqlQuery &query, QString &error, const QString &statement)
{
    if (query.exec(statement))
        return true;
    error = query.lastError().text();
    return false;
}

bool prepare(QSqlQuery &query, QString &error, const QString &statement)
{
    if (query.prepare(statement))
        return true;
    error = query.lastError().text();
    return false;
}

// Both cache databases are derived from the library and can be rebuilt, but a
// newer build may have added columns this one does not know about. Stamping
// the schema lets a mismatch fail with a readable message instead of a query
// error halfway through a scan.
constexpr int librarySchemaVersion = 1;
// 2: cached rows stopped mining the containing folders for inferred keywords,
// so rows written by 1 answer searches that this build must not answer.
constexpr int folderCacheSchemaVersion = 2;

bool readUserVersion(QSqlDatabase &database, int &version, QString &error)
{
    QSqlQuery query(database);
    if (!query.exec(QStringLiteral("PRAGMA user_version"))) {
        error = query.lastError().text();
        return false;
    }
    if (!query.next()) {
        error = QStringLiteral("Could not read the database schema version.");
        return false;
    }
    version = query.value(0).toInt();
    return true;
}

bool checkUserVersion(QSqlDatabase &database, int supported, int &version, QString &error)
{
    if (!readUserVersion(database, version, error))
        return false;
    if (version > supported) {
        error = QStringLiteral("The database was written by a newer version of Somium. "
                               "Delete it from the cache folder so this build can rebuild it.");
        return false;
    }
    return true;
}

bool stampUserVersion(QSqlDatabase &database, int version, QString &error)
{
    QSqlQuery query(database);
    return execute(query, error, QStringLiteral("PRAGMA user_version=%1").arg(version));
}

#ifdef Q_OS_WIN
constexpr auto rootPathCase = Qt::CaseInsensitive;
#else
constexpr auto rootPathCase = Qt::CaseSensitive;
#endif

QJsonArray fromStrings(const QStringList &values)
{
    return QJsonArray::fromStringList(values);
}

QStringList toStrings(const QJsonValue &value)
{
    QStringList values;
    for (const auto item : value.toArray())
        values.append(item.toString());
    return values;
}

QJsonArray packAcoustics(const AcousticFeatures &features)
{
    QJsonArray values{features.durationSeconds, features.loudness, features.centroidHz, features.loopable};
    for (const auto band : features.bands)
        values.append(band);
    return values;
}

std::optional<AcousticFeatures> unpackAcoustics(const QJsonValue &value)
{
    const auto values = value.toArray();
    AcousticFeatures result;
    if (values.size() != 4 + qsizetype(result.bands.size()))
        return std::nullopt;
    result.durationSeconds = values.at(0).toDouble(-1);
    result.loudness = values.at(1).toDouble(1000);
    result.centroidHz = values.at(2).toDouble(-1);
    result.loopable = values.at(3).toBool();
    if (result.durationSeconds <= 0 || result.loudness < -120 || result.loudness > 30 || result.centroidHz <= 0)
        return std::nullopt;
    for (size_t index = 0; index < result.bands.size(); ++index) {
        const auto band = values.at(index + 4).toDouble(-1);
        if (band < 0 || band > 1)
            return std::nullopt;
        result.bands[index] = band;
    }
    return result;
}

QString pack(const SearchMetadata &metadata)
{
    QJsonObject document = {
        {QStringLiteral("description"), metadata.description},
        {QStringLiteral("desc"), fromStrings(metadata.descriptions)},
        {QStringLiteral("artist"), fromStrings(metadata.artists)},
        {QStringLiteral("orig"), fromStrings(metadata.originators)},
        {QStringLiteral("musical_keys"), fromStrings(metadata.musicalKeys)},
        {QStringLiteral("tags"), fromStrings(metadata.tags)},
        {QStringLiteral("inferred_tags"), fromStrings(metadata.inferredTags)},
        {QStringLiteral("lossless"), metadata.lossless ? QJsonValue(*metadata.lossless) : QJsonValue()},
        {QStringLiteral("bpm"), metadata.bpm},
    };
    QJsonArray fields;
    for (const auto &field : metadata.cachedFields)
        fields.append(QJsonArray{field.key, field.label, QJsonValue::fromVariant(field.value), field.replaced});
    document.insert(QStringLiteral("fields"), fields);
    if (metadata.acoustics)
        document.insert(QStringLiteral("acoustics"), packAcoustics(*metadata.acoustics));
    return QString::fromUtf8(QJsonDocument(document).toJson(QJsonDocument::Compact));
}

SearchMetadata unpack(const QSqlQuery &row)
{
    const auto object = QJsonDocument::fromJson(row.value(3).toByteArray()).object();
    SearchMetadata metadata;
    metadata.description = object.value(QStringLiteral("description")).toString();
    metadata.descriptions = toStrings(object.value(QStringLiteral("desc")));
    metadata.artists = toStrings(object.value(QStringLiteral("artist")));
    metadata.originators = toStrings(object.value(QStringLiteral("orig")));
    metadata.musicalKeys = toStrings(object.value(QStringLiteral("musical_keys")));
    metadata.tags = toStrings(object.value(QStringLiteral("tags")));
    metadata.inferredTags = toStrings(object.value(QStringLiteral("inferred_tags")));
    metadata.acoustics = unpackAcoustics(object.value(QStringLiteral("acoustics")));
    const auto lossless = object.value(QStringLiteral("lossless"));
    if (lossless.isBool())
        metadata.lossless = lossless.toBool();
    metadata.sampleRate = row.value(4).toInt();
    metadata.bits = row.value(5).toInt();
    metadata.channels = row.value(6).toInt();
    metadata.duration = row.value(7).toLongLong();
    metadata.bpm = object.value(QStringLiteral("bpm")).toDouble(-1);
    if (row.value(8).toBool()) {
        const auto fields = object.value(QStringLiteral("fields")).toArray();
        for (const auto &entry : fields) {
            const auto field = entry.toArray();
            if (field.size() == 4 && field.at(0).isString() && field.at(1).isString()) {
                auto value = field.at(2).isNull() ? QVariant{} : field.at(2).toVariant();
                metadata.cachedFields.append({field.at(0).toString(), field.at(1).toString(),
                                             std::move(value), field.at(3).toBool()});
            }
        }
        if (metadata.cachedFields.isEmpty()) {
            MediaProperties legacy;
            legacy.sampleRate = metadata.sampleRate;
            legacy.bits = metadata.bits;
            legacy.channels = metadata.channels;
            legacy.durationMs = metadata.duration;
            legacy.lossless = metadata.lossless;
            metadata.cachedFields = streamMetadata(legacy);
            if (!metadata.description.isEmpty())
                metadata.cachedFields.append({QStringLiteral("description"), QStringLiteral("Description"), metadata.description});
        }
    }
    return metadata;
}

// The revision makes a cached row answer only the code that wrote it. Move it
// whenever a cached field changes what a row means, because the key is the only
// thing the folder cache and the index compare before reusing metadata.
// 7: inferred keywords stopped mining the containing folders.
constexpr int metadataCacheRevision = 7;

QString metadataCacheKey(const QString &path, TagEncoding encoding, const QString &language, bool acoustics,
                         const QStringList &tags)
{
    auto key = QStringLiteral("%1:%2:%3:%4").arg(metadataCacheRevision)
                   .arg(int(encoding)).arg(language).arg(acoustics);
    if (isMidiPath(path)) {
        key += QStringLiteral(":midi%1").arg(midiRenderFormatRevision);
        if (acoustics)
            key += u':' + QString::fromLatin1(midiSoundFontRevision());
    } else if (path.endsWith(u".dsf", Qt::CaseInsensitive) || path.endsWith(u".dff", Qt::CaseInsensitive)) {
        key += QStringLiteral(":dsd1");
    } else if (path.endsWith(u".ape", Qt::CaseInsensitive) || path.endsWith(u".mod", Qt::CaseInsensitive)
               || path.endsWith(u".xm", Qt::CaseInsensitive) || path.endsWith(u".it", Qt::CaseInsensitive)
               || path.endsWith(u".s3m", Qt::CaseInsensitive)) {
        key += QStringLiteral(":ape-tracker1");
    } else if (isWavePath(path)) {
        key += QStringLiteral(":wave-tags1");
    } else if (isAiffPath(path)) {
        key += QStringLiteral(":loops1");
    }
    if (!tags.isEmpty())
        key += u':' + QString::fromLatin1(QCryptographicHash::hash(tags.join(u'\n').toUtf8(),
                                                                 QCryptographicHash::Sha256).toHex());
    return key;
}

constexpr auto folderColumns =
    "SELECT path, size, modified, tags, rate, bits, channels, duration, 1, encoding ";

bool initializeFolderCache(QSqlDatabase &database, QString &error)
{
    if (!database.isOpen()) {
        error = database.lastError().text();
        return false;
    }
    int version = 0;
    if (!checkUserVersion(database, folderCacheSchemaVersion, version, error))
        return false;
    QSqlQuery sql(database);
    if (!execute(sql, error, QStringLiteral("PRAGMA journal_mode=WAL"))
        || !execute(sql, error, QStringLiteral(
            "CREATE TABLE IF NOT EXISTS folders (folder TEXT, recursive INTEGER,"
            " PRIMARY KEY(folder, recursive)) WITHOUT ROWID"))
        || !execute(sql, error, QStringLiteral(
            "CREATE TABLE IF NOT EXISTS folder_files (folder TEXT, recursive INTEGER, path TEXT,"
            " ordinal INTEGER, size INTEGER, modified INTEGER, tags TEXT, rate INTEGER, bits INTEGER,"
            " channels INTEGER, duration INTEGER, encoding TEXT, PRIMARY KEY(folder, recursive, path)) WITHOUT ROWID")))
        return false;
    if (version < folderCacheSchemaVersion) {
        // The stored rows predate a change in what a cached field means. The
        // listing is only an optimisation, so drop it and let the next scan
        // refill it instead of reusing answers this build no longer gives.
        if (!execute(sql, error, QStringLiteral("DELETE FROM folder_files"))
            || !execute(sql, error, QStringLiteral("DELETE FROM folders")))
            return false;
    }
    return version == folderCacheSchemaVersion || stampUserVersion(database, folderCacheSchemaVersion, error);
}

bool replaceFolderRows(QSqlDatabase &database, const QString &folder, bool recursive, const QList<AudioFile> &files,
                       const QList<SearchMetadata> &metadata, const QStringList &keys, ScanCheckpoint &scan,
                       QString &error)
{
    QSqlQuery addFolder(database);
    QSqlQuery removeRows(database);
    QSqlQuery insert(database);
    if (!prepare(addFolder, error, QStringLiteral("INSERT OR IGNORE INTO folders VALUES (?, ?)"))
        || !prepare(removeRows, error, QStringLiteral("DELETE FROM folder_files WHERE folder=? AND recursive=?"))
        || !prepare(insert, error, QStringLiteral("INSERT INTO folder_files VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)")))
        return false;
    addFolder.addBindValue(folder);
    addFolder.addBindValue(recursive);
    removeRows.addBindValue(folder);
    removeRows.addBindValue(recursive);
    if (!execute(addFolder, error) || !execute(removeRows, error))
        return false;
    insert.bindValue(0, folder);
    insert.bindValue(1, recursive);
    for (qsizetype index = 0; index < files.size(); ++index) {
        if (scan.stop())
            return false;
        const auto &file = files.at(index);
        const auto &row = metadata.at(index);
        insert.bindValue(2, file.path);
        insert.bindValue(3, index);
        insert.bindValue(4, file.size);
        insert.bindValue(5, file.modifiedMs);
        insert.bindValue(6, pack(row));
        insert.bindValue(7, row.sampleRate);
        insert.bindValue(8, row.bits);
        insert.bindValue(9, row.channels);
        insert.bindValue(10, row.duration);
        insert.bindValue(11, keys.at(index));
        if (!execute(insert, error))
            return false;
    }
    return !scan.stop();
}

bool initialize(QSqlDatabase &database, QString &error)
{
    if (!database.isOpen()) {
        error = database.lastError().text();
        return false;
    }
    int version = 0;
    if (!checkUserVersion(database, librarySchemaVersion, version, error))
        return false;
    QSqlQuery sql(database);
    for (const auto *statement : {
        "PRAGMA journal_mode=WAL",
        "PRAGMA foreign_keys=ON",
        "CREATE TABLE IF NOT EXISTS documents (id INTEGER PRIMARY KEY, path TEXT UNIQUE NOT NULL, size INTEGER,"
        " modified INTEGER, encoding TEXT, tags TEXT, rate INTEGER, bits INTEGER, channels INTEGER,"
        " duration INTEGER, searchable TEXT NOT NULL)",
        "CREATE TABLE IF NOT EXISTS memberships (root TEXT NOT NULL, document INTEGER NOT NULL REFERENCES"
        " documents(id) ON DELETE CASCADE, PRIMARY KEY (root, document)) WITHOUT ROWID",
        "CREATE INDEX IF NOT EXISTS memberships_document ON memberships(document)",
        "CREATE TABLE IF NOT EXISTS index_roots (root TEXT PRIMARY KEY, volume TEXT NOT NULL,"
        " relative TEXT NOT NULL, last_path TEXT NOT NULL, online INTEGER NOT NULL) WITHOUT ROWID",
        "CREATE VIRTUAL TABLE IF NOT EXISTS phrases USING fts5(searchable, content='documents',"
        " content_rowid='id', tokenize='trigram case_sensitive 1')",
        "CREATE TRIGGER IF NOT EXISTS documents_insert AFTER INSERT ON documents BEGIN"
        " INSERT INTO phrases(rowid, searchable) VALUES (new.id, new.searchable); END",
        "CREATE TRIGGER IF NOT EXISTS documents_delete AFTER DELETE ON documents BEGIN"
        " INSERT INTO phrases(phrases, rowid, searchable) VALUES ('delete', old.id, old.searchable); END",
        "CREATE TRIGGER IF NOT EXISTS documents_update AFTER UPDATE OF searchable ON documents"
        " WHEN old.searchable != new.searchable BEGIN"
        " INSERT INTO phrases(phrases, rowid, searchable) VALUES ('delete', old.id, old.searchable);"
        " INSERT INTO phrases(rowid, searchable) VALUES (new.id, new.searchable); END",
    }) {
        if (!execute(sql, error, QString::fromLatin1(statement)))
            return false;
    }
    return version == librarySchemaVersion || stampUserVersion(database, librarySchemaVersion, error);
}

bool synchronizeRoot(ScanCheckpoint &scan, QSqlDatabase &database, const QString &root,
                     const DirectoryListing &listing, const Preferences &preferences, const QString &language,
                     const UserTags &userTags, const QSet<QString> &forceMetadata, QString &error)
{
    QSqlQuery existing(database);
    QSqlQuery upsert(database);
    QSqlQuery seen(database);
    if (!execute(seen, error, QStringLiteral("DELETE FROM scan_seen"))
        || !prepare(existing, error, QStringLiteral("SELECT id, size, modified, encoding FROM documents WHERE path = ?"))
        || !prepare(upsert, error, QStringLiteral(
            "INSERT INTO documents(path, size, modified, encoding, tags, rate, bits, channels, duration, searchable)"
            " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT(path) DO UPDATE SET size=excluded.size,"
            " modified=excluded.modified, encoding=excluded.encoding, tags=excluded.tags, rate=excluded.rate,"
            " bits=excluded.bits, channels=excluded.channels, duration=excluded.duration, searchable=excluded.searchable"
            " RETURNING id"))
        || !prepare(seen, error, QStringLiteral("INSERT OR IGNORE INTO scan_seen VALUES (?)")))
        return false;

    for (qsizetype index = 0; index < listing.files.size(); ++index) {
        if (scan.stop())
            return false;
        const auto &file = listing.files.at(index);
        const auto &search = listing.searchRows.at(index);
        qint64 id = 0;
        const auto encoding = tagEncodingForFile(preferences, file.path);
        const auto tags = userTags.value(file.path);
        const auto cacheKey = metadataCacheKey(file.path, encoding, language, preferences.indexAcoustics, tags);
        existing.bindValue(0, file.path);
        if (!execute(existing, error))
            return false;
        if (existing.next() && !forceMetadata.contains(file.path) && existing.value(1).toLongLong() == file.size
            && existing.value(2).toLongLong() == file.modifiedMs && existing.value(3).toString() == cacheKey)
            id = existing.value(0).toLongLong();
        existing.finish();
        if (id == 0) {
            if (scan.stop(1))
                return false;
            const auto properties = mediaProperties(file.path, encoding, language);
            auto metadata = searchMetadata(properties, file.path, tags);
            metadata.cachedFields = streamMetadata(properties);
            if (preferences.indexAcoustics) {
                metadata.acoustics = analyzeAcoustics(file.path, [&scan] { return scan.stop(); });
                if (scan.stop())
                    return false;
                if (metadata.acoustics) {
                    metadata.inferredTags += acousticKeywords(*metadata.acoustics);
                    metadata.inferredTags.removeDuplicates();
                }
            }
            QString searchable = search.path + u'\n' + search.joinedName + u'\n' + metadata.tags.join(u'\n')
                + u'\n' + metadata.inferredTags.join(u'\n');
            upsert.bindValue(0, file.path);
            upsert.bindValue(1, file.size);
            upsert.bindValue(2, file.modifiedMs);
            upsert.bindValue(3, cacheKey);
            upsert.bindValue(4, pack(metadata));
            upsert.bindValue(5, metadata.sampleRate);
            upsert.bindValue(6, metadata.bits);
            upsert.bindValue(7, metadata.channels);
            upsert.bindValue(8, metadata.duration);
            upsert.bindValue(9, std::move(searchable));
            if (!execute(upsert, error))
                return false;
            if (!upsert.next()) {
                error = upsert.lastError().text();
                return false;
            }
            id = upsert.value(0).toLongLong();
            upsert.finish();
        }
        seen.bindValue(0, id);
        if (!execute(seen, error))
            return false;
    }

    QSqlQuery prune(database);
    QSqlQuery assign(database);
    if (!prepare(prune, error, QStringLiteral(
            "DELETE FROM memberships WHERE root=? AND document NOT IN (SELECT document FROM scan_seen)"))
        || !prepare(assign, error, QStringLiteral(
            "INSERT OR IGNORE INTO memberships SELECT ?, document FROM scan_seen")))
        return false;
    prune.bindValue(0, root);
    assign.bindValue(0, root);
    return execute(prune, error) && execute(assign, error);
}

} // namespace

void loadFolderListing(QPromise<DirectoryListing> &promise, const QString &databasePath,
                       const QString &folder, bool recursive, const ScanThrottle &throttle)
{
    ScanCheckpoint scan(promise, throttle);
    if (scan.stop())
        return;
    DirectoryListing result;
    result.fromCache = true;
    if (QFileInfo::exists(databasePath)) {
        Connection connection(databasePath, QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=1000"));
        QSqlQuery rows(connection.database);
        rows.setForwardOnly(true);
        QString error;
        int version = 0;
        const bool readable = readUserVersion(connection.database, version, error);
        if (!readable)
            qWarning().noquote() << error;
        // Rows from another schema were written to mean something this build no
        // longer agrees with, so they are not read at all; the folder scan then
        // refills the cache under the current schema.
        if (readable && version == folderCacheSchemaVersion
            && prepare(rows, error, QString::fromLatin1(folderColumns) + QStringLiteral(
                "FROM folders LEFT JOIN folder_files USING(folder, recursive)"
                " WHERE folders.folder=? AND folders.recursive=? ORDER BY ordinal"))) {
            rows.addBindValue(folder);
            rows.addBindValue(recursive);
            if (execute(rows, error)) {
                while (rows.next()) {
                    if (scan.stop())
                        return;
                    result.cacheHit = true;
                    if (rows.value(0).isNull())
                        break;
                    result.files.append({rows.value(0).toString(), rows.value(1).toLongLong(),
                                         rows.value(2).toLongLong()});
                    result.searchRows.append(searchFile(result.files.constLast()));
                    result.metadata.append(unpack(rows));
                }
                if (rows.lastError().isValid())
                    error = rows.lastError().text();
            }
        }
        if (!error.isEmpty()) {
            qWarning().noquote() << error;
            result = {};
            result.fromCache = true;
        }
    }
    if (!scan.stop())
        promise.addResult(std::move(result));
}

void cacheFolderMetadata(QPromise<QList<SearchMetadata>> &promise, const QString &databasePath,
                         const QString &folder, bool recursive, const QList<AudioFile> &files,
                         const Preferences &preferences, const QString &language, const QString &userTagDatabase,
                         bool force, const ScanThrottle &throttle)
{
    ScanCheckpoint scan(promise, throttle);
    if (scan.stop())
        return;
    QString tagError;
    const auto userTags = loadUserTags(userTagDatabase, tagError);
    if (!tagError.isEmpty())
        qWarning().noquote() << tagError;
    QDir().mkpath(QFileInfo(databasePath).absolutePath());
    Connection connection(databasePath, QStringLiteral("QSQLITE_BUSY_TIMEOUT=1000"));
    auto &database = connection.database;
    QString error;
    const bool initialized = initializeFolderCache(database, error);
    QSqlQuery existing(database);
    const bool reuse = initialized && !force && prepare(existing, error,
        QString::fromLatin1(folderColumns) + QStringLiteral(
            "FROM folder_files WHERE folder=? AND recursive=? AND path=? AND size=? AND modified=? AND encoding=?"));
    QList<SearchMetadata> metadata;
    QStringList keys;
    metadata.reserve(files.size());
    keys.reserve(files.size());
    for (const auto &file : files) {
        if (scan.stop())
            return;
        const auto encoding = tagEncodingForFile(preferences, file.path);
        const auto tags = userTags.value(file.path);
        keys.append(metadataCacheKey(file.path, encoding, language, false, tags));
        if (reuse) {
            existing.bindValue(0, folder);
            existing.bindValue(1, recursive);
            existing.bindValue(2, file.path);
            existing.bindValue(3, file.size);
            existing.bindValue(4, file.modifiedMs);
            existing.bindValue(5, keys.constLast());
            if (execute(existing, error) && existing.next()) {
                metadata.append(unpack(existing));
                existing.finish();
                continue;
            }
            existing.finish();
        }
        if (scan.stop(1))
            return;
        const auto properties = mediaProperties(file.path, encoding, language);
        auto row = searchMetadata(properties, file.path, tags);
        row.cachedFields = streamMetadata(properties);
        metadata.append(std::move(row));
    }
    if (scan.stop())
        return;
    if (initialized && error.isEmpty() && tagError.isEmpty()) {
        if (!database.transaction()) {
            error = database.lastError().text();
        } else if (!replaceFolderRows(database, folder, recursive, files, metadata, keys, scan, error)) {
            database.rollback();
        } else if (!database.commit()) {
            error = database.lastError().text();
            database.rollback();
        }
    }
    if (!error.isEmpty())
        qWarning().noquote() << error;
    if (!scan.stop())
        promise.addResult(std::move(metadata));
}

void updateLibraryIndex(QPromise<IndexState> &promise, const QString &databasePath, const QStringList &roots,
                        const Preferences &preferences, const QString &language, const QString &userTagDatabase,
                        const QSet<QString> &forceMetadata, const std::function<LibraryVolumes()> &readVolumes,
                        const ScanThrottle &throttle)
{
    ScanCheckpoint checkpoint(promise, throttle);
    if (checkpoint.stop())
        return;
    IndexState state;
    const auto userTags = loadUserTags(userTagDatabase, state.error);
    if (!state.error.isEmpty()) {
        promise.addResult(state);
        return;
    }
    if (!QDir().mkpath(QFileInfo(databasePath).absolutePath())) {
        state.error = QStringLiteral("Could not create the library index directory.");
        promise.addResult(state);
        return;
    }
    Connection connection(databasePath, QStringLiteral("QSQLITE_BUSY_TIMEOUT=1000"));
    auto &database = connection.database;
    if (!initialize(database, state.error) || !database.transaction()) {
        if (state.error.isEmpty())
            state.error = database.lastError().text();
        promise.addResult(state);
        return;
    }
    QSqlQuery sql(database);
    QSqlQuery storedRoot(database);
    QSqlQuery writeRoot(database);
    if (!execute(sql, state.error, QStringLiteral("CREATE TEMP TABLE scan_seen (document INTEGER PRIMARY KEY)"))
        || !execute(sql, state.error, QStringLiteral("CREATE TEMP TABLE scan_roots (path TEXT PRIMARY KEY)"))
        || !prepare(sql, state.error, QStringLiteral("INSERT OR IGNORE INTO scan_roots VALUES (?)"))
        || !prepare(storedRoot, state.error, QStringLiteral("SELECT volume, relative, last_path FROM index_roots WHERE root=?"))
        || !prepare(writeRoot, state.error, QStringLiteral(
            "INSERT INTO index_roots VALUES (?, ?, ?, ?, ?) ON CONFLICT(root) DO UPDATE SET volume=excluded.volume,"
            " relative=excluded.relative, last_path=excluded.last_path, online=excluded.online"))) {
        promise.addResult(state);
        return;
    }
    const auto volumes = roots.isEmpty() ? LibraryVolumes{} : readVolumes();
    // A directory watch reports entries being added, removed, renamed, and
    // rewritten inside it, so the budget goes to directories only. Watching each
    // file as well used to halve the reach of any library with more than a few
    // thousand files, and those watches were what pushed a collection over the
    // platform limit and into periodic reconciliation.
    constexpr int watchBudget = 8192;
    QStringList directories;
    QStringList rootWatchPaths;
    struct RootScan
    {
        QString root;
        VolumeLocation location;
        QString lastPath;
        QString currentPath;
    };
    QList<RootScan> scans;
    for (const auto &root : roots) {
        if (checkpoint.stop())
            return;
        sql.bindValue(0, root);
        if (!execute(sql, state.error))
            break;
        storedRoot.bindValue(0, root);
        if (!execute(storedRoot, state.error))
            break;
        auto location = preferences.indexVolumeLocations.value(root);
        QString lastPath = root;
        if (storedRoot.next()) {
            if (!validVolumeLocation(location))
                location = {storedRoot.value(0).toString(), storedRoot.value(1).toString()};
            lastPath = storedRoot.value(2).toString();
        }
        storedRoot.finish();
        if (!validVolumeLocation(location) && QFileInfo(root).isDir()) {
            const auto canonical = QFileInfo(root).canonicalFilePath();
            if (!canonical.isEmpty()) {
                const auto candidate = libraryVolumeForPath(volumes, canonical);
                if (validVolumeLocation(candidate))
                    location = candidate;
            }
        }
        QString currentPath = root;
        if (validVolumeLocation(location)) {
            state.tracksVolumes = true;
            state.volumeLocations.insert(root, location);
            const auto canonical = QFileInfo(root).canonicalFilePath();
            const auto actual = libraryVolumeForPath(volumes, canonical.isEmpty() ? root : canonical);
            if (actual.identity != location.identity
                || actual.relativePath.compare(location.relativePath, rootPathCase) != 0)
                currentPath = resolveLibraryVolume(volumes, location, lastPath);
        }
        scans.append({root, std::move(location), std::move(lastPath), std::move(currentPath)});
    }
    QStringList unavailablePrefixes;
    QStringList reactivatedPaths;
    for (const auto &scan : scans) {
        if (!scan.currentPath.isEmpty() && QFileInfo(scan.currentPath).isDir())
            reactivatedPaths.append(scan.currentPath);
    }
    for (const auto &scan : scans) {
        if (!validVolumeLocation(scan.location))
            continue;
        for (const auto &path : {scan.root, scan.lastPath}) {
            if (!reactivatedPaths.contains(path, rootPathCase))
                unavailablePrefixes.append(path.endsWith(u'/') ? path : path + u'/');
        }
    }
    unavailablePrefixes.removeDuplicates();
    for (const auto &scan : scans) {
        if (!state.error.isEmpty() || checkpoint.stop())
            break;
        auto ancestor = QFileInfo(scan.currentPath.isEmpty() ? scan.lastPath : scan.currentPath).absolutePath();
        while (!ancestor.isEmpty() && !QFileInfo(ancestor).isDir()) {
            const auto parent = QFileInfo(ancestor).absolutePath();
            if (parent == ancestor)
                break;
            ancestor = parent;
        }
        if (!ancestor.isEmpty())
            rootWatchPaths.append(ancestor);
        DirectoryListing listing;
        if (scan.currentPath.isEmpty())
            listing.unavailable = true;
        else
            listing = enumerateDirectory(scan.currentPath, true, true, [&checkpoint] { return checkpoint.stop(); });
        if (checkpoint.stop())
            return;
        writeRoot.bindValue(0, scan.root);
        writeRoot.bindValue(1, scan.location.identity.isEmpty() ? QStringLiteral("") : scan.location.identity);
        writeRoot.bindValue(2, scan.location.relativePath.isEmpty() ? QStringLiteral("") : scan.location.relativePath);
        writeRoot.bindValue(3, listing.unavailable ? scan.lastPath : scan.currentPath);
        writeRoot.bindValue(4, !listing.unavailable);
        if (!execute(writeRoot, state.error))
            break;
        if (listing.unavailable) {
            state.offlineRoots.append(scan.lastPath);
            continue;
        }
        if (!unavailablePrefixes.isEmpty()) {
            const auto unavailable = [&unavailablePrefixes](const QString &path) {
                return std::any_of(unavailablePrefixes.cbegin(), unavailablePrefixes.cend(),
                    [&path](const QString &prefix) { return path.startsWith(prefix, rootPathCase); });
            };
            qsizetype result = 0;
            for (qsizetype row = 0; row < listing.files.size(); ++row) {
                if (unavailable(std::as_const(listing.files).at(row).path))
                    continue;
                if (result != row) {
                    listing.files[result] = std::move(listing.files[row]);
                    listing.searchRows[result] = std::move(listing.searchRows[row]);
                }
                ++result;
            }
            listing.files.resize(result);
            listing.searchRows.resize(result);
            listing.subdirectories.removeIf([&unavailable](const QString &path) { return unavailable(path + u'/'); });
        }
        if (directories.size() <= watchBudget) {
            directories.append(scan.currentPath);
            directories += listing.subdirectories;
        }
        if (!synchronizeRoot(checkpoint, database, scan.root, listing, preferences, language, userTags, forceMetadata,
                             state.error)) {
            if (state.error.isEmpty() && !promise.isCanceled())
                state.error = QStringLiteral("Could not synchronize the index folder.");
            break;
        }
    }
    if (checkpoint.stop())
        return;
    if (state.error.isEmpty() && state.tracksVolumes && readVolumes() != volumes) {
        database.rollback();
        state.volumesChanged = true;
        state.forceMetadata = forceMetadata;
        promise.addResult(std::move(state));
        return;
    }
    QSqlQuery cleanup(database);
    const bool complete = state.error.isEmpty()
        && execute(cleanup, state.error, QStringLiteral("DELETE FROM memberships WHERE root NOT IN (SELECT path FROM scan_roots)"))
        && execute(cleanup, state.error, QStringLiteral("DELETE FROM index_roots WHERE root NOT IN (SELECT path FROM scan_roots)"))
        && execute(cleanup, state.error, QStringLiteral(
            "DELETE FROM documents WHERE id NOT IN (SELECT document FROM memberships)"))
        && execute(cleanup, state.error, QStringLiteral("SELECT COUNT(*) FROM documents"))
        && cleanup.next();
    if (complete) {
        state.files = cleanup.value(0).toLongLong();
        cleanup.finish();
        if (!database.commit())
            state.error = database.lastError().text();
        rootWatchPaths.removeDuplicates();
        directories = rootWatchPaths + directories;
        directories.removeDuplicates();
        state.coverageLimited = directories.size() > watchBudget;
        state.watchedPaths = directories.first(qMin<qsizetype>(directories.size(), watchBudget));
        if (state.tracksVolumes)
            state.observedVolumes = volumes;
    } else if (state.error.isEmpty()) {
        state.error = QStringLiteral("Could not read the updated index.");
    }
    if (!state.error.isEmpty())
        database.rollback();
    promise.addResult(std::move(state));
}

void searchLibraryIndex(QPromise<IndexResult> &promise, const QString &databasePath, const Query &query,
                        int limit, int offset, const QString &similarTo)
{
    IndexResult result;
    if (!QFileInfo::exists(databasePath)) {
        if (!similarTo.isEmpty())
            result.error = QStringLiteral("The reference sound has no indexed acoustic features.");
        promise.addResult(result);
        return;
    }
    Connection connection(databasePath, QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=1000"));
    if (!connection.database.isOpen()) {
        result.error = connection.database.lastError().text();
        promise.addResult(result);
        return;
    }
    const auto candidate = query.indexExpression();
    QSqlQuery rows(connection.database);
    rows.setForwardOnly(true);
    auto columns = QStringLiteral("SELECT path, size, modified, tags, rate, bits, channels, duration, 0 FROM documents");
    QSqlQuery status(connection.database);
    const bool hasUnconfirmedRoots = status.exec(QStringLiteral("SELECT 1 FROM index_roots WHERE online=0 LIMIT 1")) && status.next();
    if (hasUnconfirmedRoots) {
        columns = QStringLiteral(
            "SELECT path, size, modified, tags, rate, bits, channels, duration,"
            " EXISTS(SELECT 1 FROM memberships WHERE document=documents.id) AND NOT EXISTS("
            " SELECT 1 FROM memberships JOIN index_roots USING(root) WHERE document=documents.id AND online=1)"
            " FROM documents");
    }
    status.finish();
    const int pageLimit = qBound(1, limit, 10000);
    const int pageOffset = qMax(0, offset);
    std::optional<AcousticFeatures> reference;
    if (!similarTo.isEmpty()) {
        if (prepare(rows, result.error, columns + QStringLiteral(" WHERE documents.path=?"))) {
            rows.addBindValue(similarTo);
            if (execute(rows, result.error) && rows.next())
                reference = unpack(rows).acoustics;
        }
        rows.finish();
        if (!reference && result.error.isEmpty())
            reference = analyzeAcoustics(similarTo, [&promise] { return promise.isCanceled(); });
        if (promise.isCanceled())
            return;
        if (!reference) {
            if (result.error.isEmpty())
                result.error = QStringLiteral("Could not analyze the reference sound.");
            promise.addResult(result);
            return;
        }
    }
    if (query.isEmpty() && !reference) {
        if (prepare(rows, result.error, columns + QStringLiteral(" ORDER BY path LIMIT ? OFFSET ?"))) {
            rows.bindValue(0, pageLimit + 1);
            rows.bindValue(1, pageOffset);
            if (execute(rows, result.error)) {
                while (!promise.isCanceled() && rows.next()) {
                    if (result.files.size() == pageLimit) {
                        result.hasMore = true;
                        break;
                    }
                    result.files.append({rows.value(0).toString(), rows.value(1).toLongLong(),
                                         rows.value(2).toLongLong(), rows.value(8).toBool()});
                    result.metadata.append(unpack(rows));
                }
            }
        }
        if (!promise.isCanceled() && result.error.isEmpty()) {
            // The unfiltered listing still needs a total for the page readout;
            // the caller only kept one page of rows, so count separately.
            QSqlQuery count(connection.database);
            if (count.exec(QStringLiteral("SELECT COUNT(*) FROM documents")) && count.next())
                result.total = count.value(0).toLongLong();
            count.finish();
        }
        if (!promise.isCanceled())
            promise.addResult(std::move(result));
        return;
    }
    if (candidate.isEmpty()) {
        execute(rows, result.error, columns);
    } else if (prepare(rows, result.error, columns
                       + QStringLiteral(" JOIN phrases ON phrases.rowid=documents.id WHERE phrases MATCH ?"))) {
        rows.bindValue(0, candidate);
        execute(rows, result.error);
    }
    struct Hit
    {
        AudioFile file;
        SearchMetadata metadata;
        double priority;
    };
    const auto better = [](const Hit &left, const Hit &right) {
        return left.priority != right.priority ? left.priority > right.priority : left.file.path < right.file.path;
    };
    std::priority_queue<Hit, std::vector<Hit>, decltype(better)> page(better);
    const size_t maximum = static_cast<size_t>(pageLimit) + static_cast<size_t>(pageOffset);
    size_t matches = 0;
    while (rows.next() && !promise.isCanceled()) {
        AudioFile file{rows.value(0).toString(), rows.value(1).toLongLong(), rows.value(2).toLongLong(), rows.value(8).toBool()};
        const auto normalized = searchFile(file);
        auto metadata = unpack(rows);
        if (reference && (!metadata.acoustics || file.path == similarTo))
            continue;
        if (!query.matches(normalized, &metadata))
            continue;
        ++matches;
        const double priority = reference ? -acousticDistance(*reference, *metadata.acoustics)
                                          : query.namePriority(normalized, &metadata);
        Hit hit{std::move(file), std::move(metadata), priority};
        if (page.size() < maximum) {
            page.push(std::move(hit));
        } else if (better(hit, page.top())) {
            page.pop();
            page.push(std::move(hit));
        }
    }
    if (promise.isCanceled())
        return;
    if (rows.lastError().isValid() && result.error.isEmpty())
        result.error = rows.lastError().text();
    result.hasMore = matches > maximum;
    result.total = static_cast<qint64>(matches);
    while (page.size() > static_cast<size_t>(pageOffset)) {
        result.files.prepend(page.top().file);
        result.metadata.prepend(page.top().metadata);
        page.pop();
    }
    promise.addResult(std::move(result));
}

} // namespace somium
