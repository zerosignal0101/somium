#include "library/batchqueue.h"

#include "audio/clip.h"
#include "library/directory.h"
#include "metadata/tagencoding.h"
#include "storage/usertags.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDirListing>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QSaveFile>
#include <QSet>
#include <QTemporaryFile>
#include <QUuid>

#include <algorithm>
#include <cerrno>
#include <limits>
#include <system_error>
#include <utility>

#ifdef Q_OS_WIN
#include <io.h>
#include <qt_windows.h>
#elif defined(Q_OS_LINUX)
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/syscall.h>
#endif
#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace somium {
namespace {

constexpr qint64 maxJournalBytes = 64 * 1024 * 1024;
constexpr int blockBytes = 1024 * 1024;

struct BatchQueueText {
    Q_DECLARE_TR_FUNCTIONS(BatchQueue)
};

struct Revision
{
    qint64 size;
    QDateTime modified;
    QDateTime changed;

    bool operator==(const Revision &) const = default;
};

Revision revision(const QFileInfo &file)
{
    return {file.size(), file.lastModified(), file.metadataChangeTime()};
}

struct Record
{
    QString path;
    QString id;
    QJsonObject data;
    BatchTarget target;
    QJsonObject durable;

    bool save(QString &error)
    {
        const auto bytes = QJsonDocument(data).toJson(QJsonDocument::Compact);
        if (bytes.size() > maxJournalBytes) {
            error = BatchQueueText::tr("This batch is too large for one queue entry. Split it into smaller drops.");
            data = durable;
            return false;
        }
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
            error = BatchQueueText::tr("Could not save the batch queue. %1").arg(file.errorString());
            data = durable;
            return false;
        }
        durable = data;
        return true;
    }

    QString string(const char *key) const { return data.value(QLatin1StringView(key)).toString(); }
    bool finished() const { return string("phase") == u"finished"; }
    int index() const { return data.value(QStringLiteral("index")).toInt(); }
    int total() const { return data.value(QStringLiteral("total")).toInt(); }
    QString manifestPath() const { return path + QStringLiteral(".files"); }

    bool saveManifest(const QStringList &files, QString &error) const
    {
        const auto bytes = QJsonDocument(QJsonArray::fromStringList(files)).toJson(QJsonDocument::Compact);
        if (bytes.size() > maxJournalBytes) {
            error = BatchQueueText::tr("This batch has too many input paths. Split it into smaller drops.");
            return false;
        }
        QSaveFile file(manifestPath());
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
            error = BatchQueueText::tr("Could not save the batch input list. %1").arg(file.errorString());
            return false;
        }
        return true;
    }

    QJsonArray readManifest(QString &error) const
    {
        QFile file(manifestPath());
        if (file.open(QIODevice::ReadOnly) && file.size() <= maxJournalBytes) {
            const auto files = QJsonDocument::fromJson(file.readAll()).array();
            if (files.size() == total())
                return files;
        }
        error = BatchQueueText::tr("The recorded input list for this batch is missing or invalid.");
        return {};
    }

    BatchJob summary() const
    {
        const auto error = string("error");
        const auto state = finished() ? BatchState::Finished : !error.isEmpty() ? BatchState::Failed
            : string("phase") == u"waiting" ? BatchState::Waiting : BatchState::Paused;
        return {id, target.name, state, index(), total(), error};
    }
};

QList<Record> loadRecords(const QDir &directory, QString &error)
{
    QList<Record> records;
    for (const auto &entry : directory.entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
        QFile file(entry.absoluteFilePath());
        if (!file.open(QIODevice::ReadOnly) || file.size() > maxJournalBytes) {
            error = BatchQueueText::tr("Could not read batch queue entry %1.").arg(entry.fileName());
            continue;
        }
        auto data = QJsonDocument::fromJson(file.readAll()).object();
        const auto target = readBatchTarget(data.value(QStringLiteral("target")).toObject());
        if (data.value(QStringLiteral("version")).toInt() != 1 || target.directory.isEmpty() || target.name.isEmpty()
            || (!data.value(QStringLiteral("inputs")).isArray() && data.value(QStringLiteral("total")).toInt() <= 0)
            || data.value(QStringLiteral("index")).toInt(-1) < 0) {
            error = BatchQueueText::tr("Batch queue entry %1 is invalid.").arg(entry.fileName());
            continue;
        }
        records.append({entry.absoluteFilePath(), entry.completeBaseName(), data, target, data});
    }
    return records;
}

bool withinDirectory(const QString &directory, const QString &path)
{
    const auto relative = QDir(directory).relativeFilePath(path);
    return relative != u".." && !relative.startsWith(u"../") && !QDir::isAbsolutePath(relative);
}

bool expandInputs(Record &record, const std::function<bool()> &canceled, QString &error)
{
    const auto destination = QFileInfo(record.target.directory).canonicalFilePath();
    if (destination.isEmpty() || !QFileInfo(destination).isDir()) {
        error = BatchQueueText::tr("The batch destination is unavailable.");
        return false;
    }
    QStringList paths;
    QSet<QString> seen;
    const auto add = [&](const QFileInfo &file) {
        const auto path = file.canonicalFilePath();
        if (!path.isEmpty() && !seen.contains(path)) {
            seen.insert(path);
            paths.append(path);
        }
    };
    for (const auto &value : record.data.value(QStringLiteral("inputs")).toArray()) {
        if (canceled())
            return false;
        const QFileInfo source(value.toString());
        if (!source.isAbsolute() || source.isSymLink() || (!source.isFile() && !source.isDir())) {
            error = BatchQueueText::tr("The source is missing, is a link, or is not a regular file or folder. %1")
                        .arg(source.filePath());
            return false;
        }
        if (source.isFile()) {
            add(source);
            continue;
        }
        const auto root = source.canonicalFilePath();
        if (withinDirectory(root, destination)) {
            error = BatchQueueText::tr("Choose a destination outside the source folder. %1").arg(source.filePath());
            return false;
        }
        using Flag = QDirListing::IteratorFlag;
        for (const auto &entry : QDirListing(root, Flag::FilesOnly | Flag::Recursive)) {
            if (canceled())
                return false;
            if (!entry.fileInfo().isSymLink() && isAudioExtension(entry.suffix()))
                add(entry.fileInfo());
        }
    }
    if (paths.isEmpty()) {
        error = BatchQueueText::tr("The drop contained no audio files.");
        return false;
    }
    std::sort(paths.begin(), paths.end());
    if (canceled() || !record.saveManifest(paths, error))
        return false;
    record.data.insert(QStringLiteral("total"), int(paths.size()));
    record.data.insert(QStringLiteral("destination_root"), destination);
    record.data.remove(QStringLiteral("inputs"));
    return record.save(error);
}

QString outputName(const Record &record, const QFileInfo &source)
{
    if (record.target.clipboard)
        return source.fileName();
    const auto extension = record.target.format == BatchFormat::Wave ? QStringLiteral("wav") : source.suffix();
    const auto replaceToken = [&](QStringView token) -> QString {
        if (token == u"name")
            return source.completeBaseName();
        if (token == u"parent")
            return source.dir().dirName();
        if (token == u"index")
            return QStringLiteral("%1").arg(record.index() + 1, 3, 10, QChar(u'0'));
        return {};
    };
    QString stem;
    const auto pattern = QStringView(record.target.naming);
    qsizetype cursor = 0;
    while (cursor < pattern.size()) {
        const auto open = pattern.indexOf(u'{', cursor);
        const auto close = open >= 0 ? pattern.indexOf(u'}', open + 1) : -1;
        if (close < 0) {
            stem += pattern.sliced(cursor);
            break;
        }
        stem += pattern.sliced(cursor, open - cursor);
        const auto replacement = replaceToken(pattern.sliced(open + 1, close - open - 1));
        stem += replacement.isNull() ? pattern.sliced(open, close - open + 1).toString() : replacement;
        cursor = close + 1;
    }
    auto clean = [](QString text, qsizetype byteLimit) {
        for (auto &character : text) {
            if (character.unicode() < 32 || QStringView(u"<>:\"/\\|?*").contains(character))
                character = u'_';
        }
        text = text.trimmed();
        while (text.toUtf8().size() > byteLimit) {
            const auto last = text.back();
            text.chop(1);
            if (last.isLowSurrogate() && !text.isEmpty() && text.back().isHighSurrogate())
                text.chop(1);
        }
        while (!text.isEmpty() && (text.front() == u'.' || text.front() == u' '))
            text.remove(0, 1);
        while (!text.isEmpty() && (text.back() == u'.' || text.back() == u' '))
            text.chop(1);
        return text;
    };
    stem = clean(std::move(stem), 200);
    if (stem.isEmpty())
        stem = QStringLiteral("Audio");
    const auto device = stem.section(u'.', 0, 0).toUpper();
    if (device == u"CON" || device == u"PRN" || device == u"AUX" || device == u"NUL"
        || (device.size() == 4 && (device.startsWith(u"COM") || device.startsWith(u"LPT")) && device.back().isDigit()))
        stem.prepend(u'_');
    const auto suffix = clean(extension, 30);
    return suffix.isEmpty() ? stem : stem + u'.' + suffix;
}

QString unusedPath(const QDir &directory, const QString &name)
{
    const QFileInfo file(name);
    const auto extension = file.suffix().isEmpty() ? QString{} : u'.' + file.suffix();
    for (int collision = 0; collision < 10000; ++collision) {
        const auto path = directory.filePath(collision == 0 ? name
            : QStringLiteral("%1 (%2)%3").arg(file.completeBaseName()).arg(collision + 1).arg(extension));
        const QFileInfo existing(path);
        if (!existing.exists() && !existing.isSymLink())
            return path;
    }
    return {};
}

bool directChild(const QString &path, const QString &folder)
{
    return !path.isEmpty() && QDir::isAbsolutePath(path) && QDir::cleanPath(path) == path
        && QFileInfo(path).absolutePath() == folder;
}

QByteArray readFile(const QString &path, const std::function<bool()> &canceled, QString &error, QFile *copy = nullptr)
{
    if (QFileInfo(path).isSymLink() || !QFileInfo(path).isFile()) {
        error = BatchQueueText::tr("The queued file is missing or is a link. %1").arg(path);
        return {};
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        error = file.errorString();
        return {};
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QByteArray block(blockBytes, Qt::Uninitialized);
    while (!canceled()) {
        const auto count = file.read(block.data(), block.size());
        if (count < 0 || (copy && copy->write(block.constData(), count) != count)) {
            error = count < 0 ? file.errorString() : copy->errorString();
            return {};
        }
        if (count == 0)
            return hash.result().toHex();
        hash.addData(QByteArrayView(block.constData(), count));
    }
    return {};
}

bool publish(const QString &stage, const QString &destination, QString &error)
{
#ifdef Q_OS_WIN
    const auto from = QDir::toNativeSeparators(stage);
    const auto to = QDir::toNativeSeparators(destination);
    if (MoveFileExW(reinterpret_cast<LPCWSTR>(from.utf16()), reinterpret_cast<LPCWSTR>(to.utf16()),
                    MOVEFILE_WRITE_THROUGH))
        return true;
    const auto systemError = int(GetLastError());
#elif defined(Q_OS_LINUX)
    const auto from = QFile::encodeName(stage);
    const auto to = QFile::encodeName(destination);
    if (::syscall(SYS_renameat2, AT_FDCWD, from.constData(), AT_FDCWD, to.constData(), RENAME_NOREPLACE) == 0)
        return true;
    const auto systemError = errno;
#else
    const auto systemError = ENOSYS;
#endif
    error = BatchQueueText::tr("Could not publish the staged output. %1")
        .arg(QString::fromStdString(std::system_category().message(systemError)));
    return false;
}

bool syncStage(QFile &stage, QString &error)
{
    if (!stage.flush()) {
        error = stage.errorString();
        return false;
    }
#ifdef Q_OS_WIN
    const auto status = ::_commit(stage.handle());
#elif defined(Q_OS_UNIX)
    const auto status = ::fsync(stage.handle());
#else
    const auto status = 0;
#endif
    if (status == 0)
        return true;
    error = BatchQueueText::tr("Could not flush the staged output to storage. %1")
        .arg(QString::fromStdString(std::generic_category().message(errno)));
    return false;
}

bool syncDestination(const QDir &directory, QString &error)
{
#ifdef Q_OS_LINUX
    const auto path = QFile::encodeName(directory.absolutePath());
    const auto handle = ::open(path.constData(), O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    int status = handle < 0 ? errno : 0;
    if (handle >= 0) {
        status = ::fsync(handle) == 0 ? 0 : errno;
        ::close(handle);
    }
    if (status) {
        error = BatchQueueText::tr("Could not flush the destination folder before moving the original. %1")
            .arg(QString::fromStdString(std::generic_category().message(status)));
        return false;
    }
#else
    Q_UNUSED(directory);
    Q_UNUSED(error);
#endif
    return true;
}

QString stagedPath(const Record &record, const QString &folder)
{
    const auto path = record.string("stage");
    return directChild(path, folder) && QFileInfo(path).fileName().startsWith(QStringLiteral(".somium-batch-") + record.id + u'-')
        ? path : QString{};
}

QString entryPath(const QDir &directory, const QString &id)
{
    return directory.filePath(id + QStringLiteral(".json"));
}

QString cancelPath(const QDir &directory, const QString &id)
{
    return directory.filePath(id + QStringLiteral(".cancel"));
}

// Drop an entry's journal record, its expanded input list and any staged
// output. Called when the user removes a queued job or asks a running worker
// to abandon one, so a cancelled copy does not leave a hidden sibling behind.
bool removeRecordFiles(const QDir &directory, Record &record, QString &error)
{
    const auto stage = stagedPath(record, record.string("destination_root"));
    if (!stage.isEmpty() && QFileInfo::exists(stage) && !QFile::remove(stage)) {
        error = BatchQueueText::tr("Could not remove the staged batch output. %1").arg(stage);
        return false;
    }
    if (!QFile::remove(entryPath(directory, record.id))) {
        error = BatchQueueText::tr("Could not remove the batch queue entry. %1").arg(record.target.name);
        return false;
    }
    QFile::remove(record.manifestPath());
    QFile::remove(cancelPath(directory, record.id));
    return true;
}

bool verify(const QString &path, const QString &digest, const std::function<bool()> &canceled, QString &error)
{
    const auto actual = readFile(path, canceled, error);
    if (!actual.isEmpty() && actual == digest.toLatin1())
        return true;
    if (!canceled() && error.isEmpty())
        error = BatchQueueText::tr("The file no longer matches the verified batch data. %1").arg(path);
    return false;
}

bool stageFile(Record &record, const QString &source, const QDir &folder, const Preferences &preferences,
               const QString &language, const std::function<bool()> &canceled, QString &error)
{
    const QFileInfo input(source);
    if (!input.isFile() || input.isSymLink() || input.canonicalFilePath() != source) {
        error = BatchQueueText::tr("The queued source has been moved or replaced. %1").arg(source);
        return false;
    }
    const auto name = outputName(record, input);
    if (record.target.operation == BatchOperation::Move && QFileInfo(folder.filePath(name)).canonicalFilePath() == source) {
        error = BatchQueueText::tr("Choose another destination or name for this move. %1").arg(source);
        return false;
    }
    const auto destination = unusedPath(folder, name);
    if (destination.isEmpty()) {
        error = BatchQueueText::tr("Could not find an unused name for %1.").arg(name);
        return false;
    }
    QTemporaryFile stage(folder.filePath(QStringLiteral(".somium-batch-%1-XXXXXX").arg(record.id)));
    if (!stage.open()) {
        error = stage.errorString();
        return false;
    }
    const auto stagePath = stage.fileName();
    record.data.insert(QStringLiteral("phase"), QStringLiteral("working"));
    record.data.insert(QStringLiteral("stage"), stagePath);
    if (!record.save(error))
        return false;

    const auto before = revision(input);
    QByteArray sourceHash;
    if (record.target.format == BatchFormat::Original) {
        sourceHash = readFile(source, canceled, error, &stage);
        if (sourceHash.isEmpty())
            return false;
    } else {
        if (record.target.operation == BatchOperation::Move) {
            sourceHash = readFile(source, canceled, error);
            if (sourceHash.isEmpty())
                return false;
        }
        if (!writeWaveAsset(stage, source, record.target.preset, tagEncodingForFile(preferences, source), language,
                            canceled, error))
            return false;
    }
    if (!syncStage(stage, error))
        return false;
    stage.close();
    const auto outputHash = readFile(stagePath, canceled, error);
    const QFileInfo current(source);
    if (outputHash.isEmpty())
        return false;
    if (current.isSymLink() || revision(current) != before
        || (record.target.format == BatchFormat::Original && outputHash != sourceHash)) {
        error = BatchQueueText::tr("The source changed during processing or the staged copy failed verification. %1").arg(source);
        return false;
    }
    record.data.insert(QStringLiteral("phase"), QStringLiteral("prepared"));
    record.data.insert(QStringLiteral("destination"), destination);
    record.data.insert(QStringLiteral("source_hash"), QString::fromLatin1(sourceHash));
    record.data.insert(QStringLiteral("output_hash"), QString::fromLatin1(outputHash));
    if (!record.save(error))
        return false;
    stage.setAutoRemove(false);
    return true;
}

bool finishFile(Record &record, const QString &source, const QDir &folder, const QString &userTagDatabase,
                const std::function<bool()> &canceled, QString &error)
{
    auto destination = record.string("destination");
    if (!directChild(destination, folder.absolutePath()) || !QDir::isAbsolutePath(source)
        || record.string("output_hash").size() != 64) {
        error = BatchQueueText::tr("The batch checkpoint has invalid paths or verification data.");
        return false;
    }
    if (record.string("phase") == u"prepared") {
        const auto stage = stagedPath(record, folder.absolutePath());
        if (stage.isEmpty()) {
            error = BatchQueueText::tr("The batch checkpoint has an invalid staging path.");
            return false;
        }
        if (QFileInfo::exists(stage)) {
            if (!verify(stage, record.string("output_hash"), canceled, error))
                return false;
            if (QFileInfo(destination).exists() || QFileInfo(destination).isSymLink()) {
                destination = unusedPath(folder, outputName(record, QFileInfo(source)));
                if (destination.isEmpty()) {
                    error = BatchQueueText::tr("Could not find an unused name for this output.");
                    return false;
                }
                record.data.insert(QStringLiteral("destination"), destination);
                if (!record.save(error))
                    return false;
            }
            if (canceled() || !publish(stage, destination, error))
                return false;
        } else if (!verify(destination, record.string("output_hash"), canceled, error)) {
            return false;
        }
        record.data.insert(QStringLiteral("phase"), QStringLiteral("published"));
        record.data.remove(QStringLiteral("stage"));
        if (!record.save(error))
            return false;
    }

    if (record.target.operation == BatchOperation::Move) {
        if (!verify(destination, record.string("output_hash"), canceled, error) || !syncDestination(folder, error))
            return false;
        const QFileInfo current(source);
        const bool remains = current.exists() || current.isSymLink();
        if (remains) {
            const auto before = revision(current);
            if (current.canonicalFilePath() != source || !verify(source, record.string("source_hash"), canceled, error)
                || revision(QFileInfo(source)) != before || canceled()) {
                if (error.isEmpty() && !canceled())
                    error = BatchQueueText::tr("The source changed before it could be moved to Trash. %1").arg(source);
                return false;
            }
        }
        // Tags follow the verified copy before the original leaves the tree.
        // The hand-over merges instead of replacing, so an attempt that is
        // repeated after a crash keeps the tags it already moved, and a
        // checkpoint left by an older build still hands them over.
        if (!userTagDatabase.isEmpty() && !renameUserTagPath(userTagDatabase, source, destination, error)) {
            error = BatchQueueText::tr("The moved copy is verified, but its user tags could not follow it. %1").arg(error);
            return false;
        }
        if (remains) {
            QFile file(source);
            if (!file.moveToTrash()) {
                error = BatchQueueText::tr("The output was verified. The original could not be moved to Trash. %1")
                            .arg(file.errorString());
                return false;
            }
        }
    }
    record.data.insert(QStringLiteral("index"), record.index() + 1);
    record.data.insert(QStringLiteral("phase"), QStringLiteral("waiting"));
    record.data.remove(QStringLiteral("destination"));
    record.data.remove(QStringLiteral("source_hash"));
    record.data.remove(QStringLiteral("output_hash"));
    return record.save(error);
}

bool runJob(Record &record, const Preferences &preferences, const QString &language,
            const QString &userTagDatabase, const std::function<bool()> &canceled,
            const std::function<void()> &progress, QSet<QString> &changed, QString &error)
{
    if (record.total() == 0 && !expandInputs(record, canceled, error))
        return false;
    const auto root = record.string("destination_root");
    if (root.isEmpty() || QFileInfo(record.target.directory).canonicalFilePath() != root || !QFileInfo(root).isDir()) {
        error = BatchQueueText::tr("The original batch destination is unavailable. Reconnect it and retry.");
        return false;
    }
    const QDir folder(root);
    const auto files = record.readManifest(error);
    if (files.isEmpty())
        return false;
    if (record.index() > files.size()) {
        error = BatchQueueText::tr("The batch checkpoint contains an invalid file index.");
        return false;
    }
    const auto abandonedStage = stagedPath(record, root);
    if (record.string("phase") == u"working" && !abandonedStage.isEmpty()
        && QFileInfo::exists(abandonedStage) && !QFile::remove(abandonedStage)) {
        error = BatchQueueText::tr("Could not clear the interrupted staging file. %1").arg(abandonedStage);
        return false;
    }
    for (int index = record.index(); index < files.size(); ++index) {
        if (canceled())
            return false;
        const auto source = files.at(index).toString();
        const auto phase = record.string("phase");
        if (record.target.clipboard && record.target.operation == BatchOperation::Move && phase == u"waiting"
            && QFileInfo(source).absolutePath() == folder.absolutePath()) {
            record.data.insert(QStringLiteral("index"), index + 1);
            if (!record.save(error))
                return false;
            progress();
            continue;
        }
        if (phase != u"prepared" && phase != u"published"
            && !stageFile(record, source, folder, preferences, language, canceled, error))
            return false;
        if (canceled())
            return false;
        const bool finished = finishFile(record, source, folder, userTagDatabase, canceled, error);
        if (finished || record.string("phase") == u"published")
            changed.insert(record.target.directory);
        if (!finished)
            return false;
        if (record.target.operation == BatchOperation::Move)
            changed.insert(QFileInfo(source).absolutePath());
        progress();
    }
    record.data.insert(QStringLiteral("phase"), QStringLiteral("finished"));
    return record.save(error);
}

} // namespace

bool enqueueBatch(const QString &journal, const BatchTarget &target, const QStringList &paths, QString &error)
{
    if (paths.isEmpty() || target.name.isEmpty() || !QDir::isAbsolutePath(target.directory)) {
        error = BatchQueueText::tr("Choose a Batch Target and at least one file or folder.");
        return false;
    }
    if (!QDir().mkpath(journal)) {
        error = BatchQueueText::tr("Could not create the batch queue folder.");
        return false;
    }
    const auto id = QStringLiteral("%1-%2").arg(QDateTime::currentMSecsSinceEpoch())
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    Record record{QDir(journal).filePath(id + QStringLiteral(".json")), id, {
        {QStringLiteral("version"), 1}, {QStringLiteral("target"), writeBatchTarget(target)},
        {QStringLiteral("inputs"), QJsonArray::fromStringList(paths)}, {QStringLiteral("index"), 0},
        {QStringLiteral("phase"), QStringLiteral("waiting")},
    }, target};
    return record.save(error);
}

void runBatchQueue(QPromise<BatchResult> &promise, const QString &journal, const Preferences &preferences,
                   const QString &language, const QString &userTagDatabase, const QStringList &retryIds,
                   bool processWaiting)
{
    BatchResult result;
    const QDir directory(journal);
    if (!directory.exists()) {
        promise.addResult(std::move(result));
        return;
    }
    QLockFile lock(directory.filePath(QStringLiteral("worker.lock")));
    lock.setStaleLockTime(0);
    if (!lock.tryLock()) {
        result.error = BatchQueueText::tr("The batch queue is already in use.");
        promise.addResult(std::move(result));
        return;
    }
    const auto canceled = [&promise] { return promise.isCanceled(); };
    auto records = loadRecords(directory, result.error);
    QSet<QString> changed;
    int processed = 0;
    promise.setProgressRange(0, std::numeric_limits<int>::max());
    for (qsizetype index = 0; index < records.size(); ++index) {
        auto &record = records[index];
        if (canceled())
            return;
        const auto marker = cancelPath(directory, record.id);
        const bool cancelRequested = QFileInfo::exists(marker);
        if (record.finished()) {
            QFile::remove(marker);
            continue;
        }
        const bool interrupted = record.string("phase") != u"waiting";
        // A marker can arrive before this entry starts or while another one
        // runs. Drop it before the run filters decide whether this pass would
        // touch the entry, so even a listing run consumes the request.
        if (cancelRequested) {
            QString removeError;
            if (!removeRecordFiles(directory, record, removeError) && !removeError.isEmpty())
                result.error = removeError;
            records.removeAt(index--);
            continue;
        }
        if (!retryIds.contains(record.id) && (!processWaiting || interrupted || !record.string("error").isEmpty()))
            continue;
        record.data.remove(QStringLiteral("error"));
        QString error;
        const auto progress = [&] {
            if (processed < std::numeric_limits<int>::max())
                ++processed;
            promise.setProgressValueAndText(processed, BatchQueueText::tr("%1 · %2/%3 files processed")
                .arg(record.target.name).arg(record.index()).arg(record.total()));
        };
        // The worker also watches this entry's marker between files, so a
        // cancel reaches a long copy or conversion instead of waiting for the
        // next job in the queue.
        const auto recordCanceled = [&promise, marker] {
            return promise.isCanceled() || QFileInfo::exists(marker);
        };
        const bool complete = runJob(record, preferences, language, userTagDatabase, recordCanceled, progress,
                                     changed, error);
        if (!complete && recordCanceled()) {
            if (canceled())
                return;
            QString removeError;
            if (!removeRecordFiles(directory, record, removeError) && !removeError.isEmpty())
                result.error = removeError;
            records.removeAt(index--);
            continue;
        }
        if (!complete) {
            record.data.insert(QStringLiteral("error"), error);
            QString saveError;
            if (!record.save(saveError))
                result.error = saveError;
        }
    }
    for (const auto &record : std::as_const(records))
        result.jobs.append(record.summary());
    result.directories = changed.values();
    if (!canceled())
        promise.addResult(std::move(result));
}

bool removeBatchJob(const QString &journal, const QString &id, QString &error)
{
    if (id.isEmpty() || QFileInfo(id).fileName() != id) {
        error = BatchQueueText::tr("This batch entry could not be identified.");
        return false;
    }
    const QDir directory(journal);
    QString ignored;
    for (auto &record : loadRecords(directory, ignored)) {
        if (record.id != id)
            continue;
        return removeRecordFiles(directory, record, error);
    }
    error = BatchQueueText::tr("This batch entry is no longer queued.");
    return false;
}

bool cancelBatchJob(const QString &journal, const QString &id, QString &error)
{
    if (id.isEmpty() || QFileInfo(id).fileName() != id) {
        error = BatchQueueText::tr("This batch entry could not be identified.");
        return false;
    }
    const QDir directory(journal);
    if (!QFileInfo::exists(entryPath(directory, id))) {
        error = BatchQueueText::tr("This batch entry is no longer queued.");
        return false;
    }
    // An empty sidecar is enough: the worker only tests for its existence and
    // removes it with the entry it cancels.
    QSaveFile marker(cancelPath(directory, id));
    if (!marker.open(QIODevice::WriteOnly) || !marker.commit()) {
        error = BatchQueueText::tr("Could not cancel the batch entry. %1").arg(marker.errorString());
        return false;
    }
    return true;
}

bool clearCompletedBatchJobs(const QString &journal, QString &error)
{
    for (const auto &record : loadRecords(QDir(journal), error)) {
        if (!record.finished())
            continue;
        if (!QFile::remove(record.path)) {
            error = BatchQueueText::tr("Could not remove the completed batch entry. %1").arg(record.target.name);
            return false;
        }
        if (QFileInfo::exists(record.manifestPath()) && !QFile::remove(record.manifestPath())) {
            error = BatchQueueText::tr("Could not remove the completed batch input list. %1").arg(record.target.name);
            return false;
        }
    }
    return error.isEmpty();
}

} // namespace somium
