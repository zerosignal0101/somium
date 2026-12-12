#include "metadata/writeback.h"

#include "metadata/flacedits.h"
#include "metadata/id3edits.h"
#include "metadata/oggedits.h"
#include "metadata/waveedits.h"
#include "metadata/wavemetadata.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>
#include <QSet>
#include <QUuid>

#include <cerrno>
#include <system_error>

#ifdef Q_OS_LINUX
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/xattr.h>
#include <unistd.h>
#elif defined(Q_OS_WIN)
#include <io.h>
#include <qt_windows.h>
#endif

using namespace Qt::StringLiterals;

namespace somium {
namespace {

struct TagWriteText {
    Q_DECLARE_TR_FUNCTIONS(TagWrite)
};

QString systemError(int code)
{
    return QString::fromStdString(std::system_category().message(code));
}

bool exists(const QString &path)
{
    const QFileInfo info(path);
    return info.exists() || info.isSymLink();
}

struct Revision
{
    qint64 size = -1;
    qint64 modified = 0;
    qint64 changed = 0;
    quint64 device = 0;
    quint64 inode = 0;
    qint64 modifiedNs = 0;
    qint64 changedNs = 0;
    quint64 links = 0;

    bool operator==(const Revision &) const = default;
};

Revision revision(const QString &path)
{
#ifdef Q_OS_LINUX
    struct stat state{};
    if (::lstat(QFile::encodeName(path).constData(), &state) == 0 && S_ISREG(state.st_mode))
        return {state.st_size, state.st_mtim.tv_sec, state.st_ctim.tv_sec, state.st_dev, state.st_ino,
                state.st_mtim.tv_nsec, state.st_ctim.tv_nsec, state.st_nlink};
#elif defined(Q_OS_WIN)
    const auto native = QDir::toNativeSeparators(path);
    const auto handle = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), FILE_READ_ATTRIBUTES,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return {};
    BY_HANDLE_FILE_INFORMATION identity{};
    FILE_BASIC_INFO times{};
    const bool regular = GetFileInformationByHandle(handle, &identity)
        && !(identity.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
        && GetFileInformationByHandleEx(handle, FileBasicInfo, &times, sizeof(times));
    CloseHandle(handle);
    if (regular)
        return {qint64((quint64(identity.nFileSizeHigh) << 32) | identity.nFileSizeLow),
                times.LastWriteTime.QuadPart, times.ChangeTime.QuadPart, identity.dwVolumeSerialNumber,
                (quint64(identity.nFileIndexHigh) << 32) | identity.nFileIndexLow, 0, 0, identity.nNumberOfLinks};
#endif
    return {};
}

bool syncFolder(const QString &folder, QString &error)
{
#ifdef Q_OS_LINUX
    const auto handle = ::open(QFile::encodeName(folder).constData(), O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    const int status = handle < 0 || ::fsync(handle) != 0 ? errno : 0;
    if (handle >= 0)
        ::close(handle);
    if (status) {
        error = TagWriteText::tr("Could not flush the directory. %1").arg(systemError(status));
        return false;
    }
#else
    Q_UNUSED(folder);
    Q_UNUSED(error);
#endif
    return true;
}

bool copyFileAttributes(QFile &source, QFile &stage, QString &error)
{
#ifdef Q_OS_LINUX
    struct stat original{}, staged{};
    const auto fail = [&] {
        error = TagWriteText::tr("Could not preserve the original file's attributes. %1").arg(systemError(errno));
        return false;
    };
    if (::fstat(source.handle(), &original) != 0 || ::fstat(stage.handle(), &staged) != 0)
        return fail();
    if (original.st_nlink != 1) {
        error = TagWriteText::tr("The original is shared by multiple hard links.");
        return false;
    }
    if ((original.st_uid != staged.st_uid || original.st_gid != staged.st_gid)
        && ::fchown(stage.handle(), original.st_uid, original.st_gid) != 0)
        return fail();
    if (::fchmod(stage.handle(), original.st_mode & 07777) != 0)
        return fail();
    const auto length = ::flistxattr(source.handle(), nullptr, 0);
    if (length < 0 && errno != ENOTSUP)
        return fail();
    if (length > 0) {
        QByteArray names(length, Qt::Uninitialized);
        const auto used = ::flistxattr(source.handle(), names.data(), names.size());
        if (used < 0)
            return fail();
        auto remaining = QByteArrayView(names).first(used);
        while (!remaining.isEmpty()) {
            const auto end = remaining.indexOf('\0');
            if (end <= 0)
                return fail();
            const auto *name = remaining.data();
            const auto size = ::fgetxattr(source.handle(), name, nullptr, 0);
            if (size < 0)
                return fail();
            QByteArray value(size, Qt::Uninitialized);
            if (::fgetxattr(source.handle(), name, value.data(), value.size()) != size
                || ::fsetxattr(stage.handle(), name, value.constData(), value.size(), 0) != 0)
                return fail();
            remaining = remaining.sliced(end + 1);
        }
    }
#else
    Q_UNUSED(source);
    Q_UNUSED(stage);
    Q_UNUSED(error);
#endif
    return true;
}

bool canceled(const TagWriteCallbacks &callbacks)
{
    return callbacks.canceled && callbacks.canceled();
}

void reportBoundary(const TagWriteCallbacks &callbacks, TagWriteBoundary boundary)
{
    if (callbacks.boundary)
        callbacks.boundary(boundary);
}

struct Transaction
{
    QString source;
    QString id;
    bool backup = false;
    QByteArray originalDigest;
    QByteArray stagedDigest;

    QString folder() const { return QFileInfo(source).absolutePath(); }
    QString sibling(QStringView suffix) const
    {
        return QDir(folder()).filePath(u".somium-tag-"_s + id + suffix.toString());
    }
    QString stage() const { return sibling(u".new"); }
    QString displaced() const
    {
#ifdef Q_OS_WIN
        return sibling(u".old");
#else
        return stage();
#endif
    }
    QString backupPath() const
    {
        const auto name = QFileInfo(source).fileName().left(48);
        return QDir(folder()).filePath(name + u".somium-"_s + id + u".bak"_s);
    }

    bool save(const QString &journal, QString &error) const
    {
        const QJsonObject object{
            {u"source"_s, source}, {u"id"_s, id}, {u"backup"_s, backup},
            {u"original"_s, QString::fromLatin1(originalDigest.toHex())},
            {u"staged"_s, QString::fromLatin1(stagedDigest.toHex())}
        };
        const auto bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
        QSaveFile file(journal);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
            error = TagWriteText::tr("Could not save the metadata recovery journal. %1").arg(file.errorString());
            return false;
        }
        return syncFolder(QFileInfo(journal).absolutePath(), error);
    }
};

Transaction loadTransaction(const QString &journal, QString &error)
{
    QFile file(journal);
    if (!exists(journal))
        return {};
    if (!QFileInfo(journal).isSymLink() && file.open(QIODevice::ReadOnly) && file.size() <= 65536) {
        const auto object = QJsonDocument::fromJson(file.readAll()).object();
        const auto source = object.value(u"source"_s).toString();
        const auto id = object.value(u"id"_s).toString();
        const auto original = object.value(u"original"_s).toString().toLatin1();
        const auto staged = object.value(u"staged"_s).toString().toLatin1();
        const auto originalDigest = QByteArray::fromHex(original);
        const auto stagedDigest = QByteArray::fromHex(staged);
        if (QDir::isAbsolutePath(source) && QDir::cleanPath(source) == source
            && !QUuid(id).isNull() && QUuid(id).toString(QUuid::WithoutBraces) == id
            && ((original.isEmpty() && staged.isEmpty())
                || (originalDigest.size() == 32 && stagedDigest.size() == 32
                    && originalDigest.toHex() == original && stagedDigest.toHex() == staged))) {
            return {source, id, object.value(u"backup"_s).toBool(), originalDigest, stagedDigest};
        }
    }
    error = TagWriteText::tr("The metadata recovery journal is unreadable. Keep it with any staged files for recovery.");
    return {};
}

bool removeFile(const QString &path, QString &error)
{
    if (!exists(path) || (!QFileInfo(path).isSymLink() && QFile::remove(path)))
        return true;
    error = TagWriteText::tr("Could not remove %1.").arg(path);
    return false;
}

bool clearTransaction(const QString &journal, const Transaction &transaction, QString &error)
{
    return syncFolder(transaction.folder(), error) && removeFile(journal, error)
        && syncFolder(QFileInfo(journal).absolutePath(), error);
}

bool moveWithoutOverwrite(const QString &from, const QString &to, QString &error)
{
#ifdef Q_OS_LINUX
    if (::syscall(SYS_renameat2, AT_FDCWD, QFile::encodeName(from).constData(),
                  AT_FDCWD, QFile::encodeName(to).constData(), RENAME_NOREPLACE) == 0)
        return true;
    const auto status = errno;
#elif defined(Q_OS_WIN)
    const auto nativeFrom = QDir::toNativeSeparators(from);
    const auto nativeTo = QDir::toNativeSeparators(to);
    if (MoveFileExW(reinterpret_cast<LPCWSTR>(nativeFrom.utf16()), reinterpret_cast<LPCWSTR>(nativeTo.utf16()),
                    MOVEFILE_WRITE_THROUGH))
        return true;
    const auto status = int(GetLastError());
#else
    const auto status = ENOSYS;
#endif
    error = TagWriteText::tr("Could not move the original to %1. %2").arg(to, systemError(status));
    return false;
}

bool replaceOriginal(const Transaction &transaction, bool restore, QString &error)
{
    const auto stage = restore ? transaction.displaced() : transaction.stage();
#ifdef Q_OS_LINUX
    if (::syscall(SYS_renameat2, AT_FDCWD, QFile::encodeName(stage).constData(),
                  AT_FDCWD, QFile::encodeName(transaction.source).constData(), RENAME_EXCHANGE) == 0)
        return true;
    const auto status = errno;
#elif defined(Q_OS_WIN)
    const auto original = QDir::toNativeSeparators(transaction.source);
    const auto replacement = QDir::toNativeSeparators(stage);
    const auto displaced = QDir::toNativeSeparators(restore ? transaction.stage() : transaction.displaced());
    if (!exists(displaced)
        && ReplaceFileW(reinterpret_cast<LPCWSTR>(original.utf16()), reinterpret_cast<LPCWSTR>(replacement.utf16()),
                        reinterpret_cast<LPCWSTR>(displaced.utf16()), 0, nullptr, nullptr))
        return true;
    const auto status = int(GetLastError());
#else
    Q_UNUSED(stage);
    const auto status = ENOSYS;
#endif
    error = TagWriteText::tr("Could not atomically replace the original. %1").arg(systemError(status));
    return false;
}

struct Digests
{
    QByteArray original;
    QByteArray staged;
};

using PlanEdits = bool (*)(QFile &, const TagEdits &, QList<TagPatch> &, QString &);

PlanEdits planner(TagFormat format)
{
    switch (format) {
    case TagFormat::Wave: return planWaveEdits;
    case TagFormat::Flac: return planFlacEdits;
    case TagFormat::Ogg: return planOggEdits;
    case TagFormat::Mp3: return planMp3Edits;
    case TagFormat::Unsupported: return nullptr;
    }
    return nullptr;
}

bool copyAndHash(QFile &source, qint64 count, QByteArray &data, QCryptographicHash &hash,
                 QFile *stage = nullptr, QCryptographicHash *outputHash = nullptr,
                 const TagWriteCallbacks &callbacks = {})
{
    while (count > 0 && !canceled(callbacks)) {
        const auto length = source.read(data.data(), qMin(count, data.size()));
        if (length <= 0)
            return false;
        const QByteArrayView bytes(data.constData(), length);
        hash.addData(bytes);
        if (stage) {
            if (stage->write(bytes.data(), bytes.size()) != bytes.size())
                return false;
            outputHash->addData(bytes);
        }
        count -= length;
    }
    return count == 0;
}

Digests buildStage(QFile &source, QFile &stage, const QList<TagPatch> &patches, const TagWriteCallbacks &callbacks)
{
    QCryptographicHash original(QCryptographicHash::Sha256);
    QCryptographicHash staged(QCryptographicHash::Sha256);
    QByteArray data(1024 * 1024, Qt::Uninitialized);
    if (!source.seek(0))
        return {};
    for (const auto &patch : patches) {
        if (patch.offset < source.pos()
            || !copyAndHash(source, patch.offset - source.pos(), data, original, &stage, &staged, callbacks)
            || !copyAndHash(source, patch.length, data, original, nullptr, nullptr, callbacks)
            || stage.write(patch.bytes) != patch.bytes.size())
            return {};
        staged.addData(patch.bytes);
    }
    if (!copyAndHash(source, source.size() - source.pos(), data, original, &stage, &staged, callbacks))
        return {};
    return {original.result(), staged.result()};
}

QByteArray digest(const QString &path, QString &error, const TagWriteCallbacks &callbacks = {})
{
    const auto before = revision(path);
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QByteArray data(1024 * 1024, Qt::Uninitialized);
    if (before.size < 0 || !file.open(QIODevice::ReadOnly)
        || !copyAndHash(file, before.size, data, hash, nullptr, nullptr, callbacks)
        || revision(path) != before) {
        error = TagWriteText::tr("Could not verify %1 or the file changed during verification.").arg(path);
        return {};
    }
    return hash.result();
}

bool syncFile(QFile &file, QString &error)
{
    if (!file.flush()) {
        error = file.errorString();
        return false;
    }
#ifdef Q_OS_LINUX
    const auto status = ::fsync(file.handle());
#elif defined(Q_OS_WIN)
    const auto status = ::_commit(file.handle());
#else
    const auto status = -1;
#endif
    if (status != 0)
        error = TagWriteText::tr("Could not flush the staged file. %1").arg(systemError(errno));
    return status == 0;
}

bool resolve(const QString &journal, const Transaction &transaction, const TagWriteCallbacks &callbacks,
             TagWriteResult &result, QString &error)
{
    if (transaction.stagedDigest.isEmpty()) {
        return removeFile(transaction.stage(), error) && clearTransaction(journal, transaction, error);
    }
    const auto &source = transaction.source;
    const auto old = transaction.displaced();
    const auto stage = transaction.stage();
    const auto backup = transaction.backupPath();
    const auto sourceBefore = revision(source);
    const auto oldBefore = revision(old);
    if (sourceBefore.size < 0 && !exists(source) && oldBefore.size >= 0 && old != stage) {
        const auto saved = digest(old, error);
        if (saved != transaction.originalDigest || !moveWithoutOverwrite(old, source, error))
            return false;
        result.errors.append(TagWriteText::tr("Restored the original after an incomplete replacement. %1").arg(source));
        return removeFile(stage, error) && clearTransaction(journal, transaction, error);
    }

    const auto current = digest(source, error);
    if (current.isEmpty())
        return false;
    if (current == transaction.originalDigest) {
        if (exists(stage) && digest(stage, error) != transaction.stagedDigest)
            return false;
        return removeFile(stage, error) && clearTransaction(journal, transaction, error);
    }
    if (current != transaction.stagedDigest) {
        error = TagWriteText::tr("The source now differs from both recorded versions. Recovery files are still available.");
        return false;
    }
    if (exists(old)) {
        const auto displacedDigest = digest(old, error);
        if (displacedDigest.isEmpty())
            return false;
        if (revision(source) != sourceBefore || revision(old) != oldBefore) {
            error = TagWriteText::tr("The source or recovery file changed during replacement verification.");
            return false;
        }
        if (displacedDigest != transaction.originalDigest) {
            if (!replaceOriginal(transaction, true, error))
                return false;
            result.errors.append(TagWriteText::tr("The original changed during replacement and was restored. %1").arg(source));
            return removeFile(stage, error) && clearTransaction(journal, transaction, error);
        }
        if (transaction.backup ? !moveWithoutOverwrite(old, backup, error) : !removeFile(old, error))
            return false;
        reportBoundary(callbacks, TagWriteBoundary::OriginalReleased);
    } else if (transaction.backup && digest(backup, error) != transaction.originalDigest) {
        if (error.isEmpty())
            error = TagWriteText::tr("The requested backup does not match the recorded original.");
        return false;
    }
    if (!clearTransaction(journal, transaction, error))
        return false;
    result.changed.append(source);
    return true;
}

bool recover(const QString &journal, const TagWriteCallbacks &callbacks, TagWriteResult &result, QString &error)
{
    const auto transaction = loadTransaction(journal, error);
    if (transaction.source.isEmpty())
        return error.isEmpty();
    reportBoundary(callbacks, TagWriteBoundary::RecoveryStarted);
    return resolve(journal, transaction, callbacks, result, error);
}

bool writeOne(const QString &journal, const QString &path, TagFormat format, const TagEdits &edits, bool backup,
              const TagWriteCallbacks &callbacks, TagWriteResult &result, QString &error)
{
    const auto before = revision(path);
    QFile source(path);
    QList<TagPatch> patches;
    if (tagWriteFormat(path) != format || before.size < 0 || !source.open(QIODevice::ReadOnly)) {
        error = TagWriteText::tr("The selection is unsupported, missing, unreadable, or a link.");
        return false;
    }
    if (before.links != 1) {
        error = TagWriteText::tr("The original is shared by multiple hard links.");
        return false;
    }
    const auto planEdits = planner(format);
    if (!planEdits(source, edits, patches, error))
        return false;
    if (patches.isEmpty()) {
        ++result.unchanged;
        return true;
    }

    Transaction transaction{path, QUuid::createUuid().toString(QUuid::WithoutBraces), backup, {}, {}};
    if (!transaction.save(journal, error))
        return false;
    QFile stage(transaction.stage());
    if (!stage.open(QIODevice::ReadWrite | QIODevice::NewOnly, QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        error = stage.errorString();
        return false;
    }
    reportBoundary(callbacks, TagWriteBoundary::StageCreated);
    const auto sums = buildStage(source, stage, patches, callbacks);
    if (sums.staged.isEmpty() || !copyFileAttributes(source, stage, error) || !syncFile(stage, error)) {
        if (error.isEmpty())
            error = TagWriteText::tr("Could not write the staged file. %1").arg(stage.errorString());
        return false;
    }
    QList<TagPatch> remaining;
    if (!planEdits(stage, edits, remaining, error) || !remaining.isEmpty()) {
        if (error.isEmpty())
            error = TagWriteText::tr("The staged file did not contain the requested metadata.");
        return false;
    }
    stage.close();
    source.close();
    const auto stagedRevision = revision(transaction.stage());
    if (digest(transaction.stage(), error, callbacks) != sums.staged) {
        if (error.isEmpty())
            error = TagWriteText::tr("The staged file did not match the expected bytes.");
        return false;
    }
    if (!syncFolder(transaction.folder(), error))
        return false;
    transaction.originalDigest = sums.original;
    transaction.stagedDigest = sums.staged;
    if (!transaction.save(journal, error))
        return false;
    reportBoundary(callbacks, TagWriteBoundary::Prepared);
    if (revision(path) != before || revision(transaction.stage()) != stagedRevision || canceled(callbacks)) {
        error = canceled(callbacks) ? QString{} : TagWriteText::tr("The original or staged file changed before replacement.");
        return removeFile(transaction.stage(), error) && clearTransaction(journal, transaction, error) && error.isEmpty();
    }
    if (!replaceOriginal(transaction, false, error))
        return false;
    reportBoundary(callbacks, TagWriteBoundary::Replaced);
    return syncFolder(transaction.folder(), error) && resolve(journal, transaction, callbacks, result, error);
}

} // namespace

TagFormat tagWriteFormat(const QString &path)
{
    const auto suffix = QFileInfo(path).suffix().toCaseFolded();
    if (suffix == u"flac")
        return TagFormat::Flac;
    if (suffix == u"ogg" || suffix == u"oga" || suffix == u"opus")
        return TagFormat::Ogg;
    if (suffix == u"mp3")
        return TagFormat::Mp3;
    return !suffix.isEmpty() && isWavePath(path) ? TagFormat::Wave : TagFormat::Unsupported;
}

QList<TagFieldInfo> writeableTags(TagFormat format)
{
    if (format == TagFormat::Wave)
        return waveTagFields();
    if (format == TagFormat::Flac || format == TagFormat::Ogg)
        return vorbisTagFields();
    if (format == TagFormat::Mp3)
        return id3TagFields();
    return {};
}

QString validateTagEdits(TagFormat format, const TagEdits &edits)
{
    if (format == TagFormat::Wave)
        return validateWaveTagEdits(edits);
    if (format == TagFormat::Flac || format == TagFormat::Ogg)
        return validateVorbisTagEdits(edits);
    if (format == TagFormat::Mp3)
        return validateId3TagEdits(edits);
    return TagWriteText::tr("The selected file format does not support metadata editing.");
}

QStringList tagFieldKeys(TagField field)
{
    switch (field) {
    case TagField::Description:
        return {u"description"_s, u"desc"_s};
    case TagField::Originator:
        return {u"originator"_s, u"orig"_s};
    case TagField::OriginatorReference:
        return {u"originator_reference"_s};
    case TagField::OriginationDate:
        return {u"origination_date"_s};
    case TagField::OriginationTime:
        return {u"origination_time"_s};
    case TagField::TimeReference:
        return {u"time_reference"_s};
    case TagField::Umid:
        return {u"umid"_s};
    case TagField::Project:
        return {u"project"_s};
    case TagField::Scene:
        return {u"scene"_s};
    case TagField::Take:
        return {u"take"_s};
    case TagField::Tape:
        return {u"tape"_s};
    case TagField::Note:
        return {u"note"_s};
    case TagField::Title:
        return {u"title"_s};
    case TagField::Artist:
        return {u"artist"_s};
    case TagField::Album:
        return {u"album"_s};
    case TagField::AlbumArtist:
        return {u"album_artist"_s, u"albumartist"_s};
    case TagField::Genre:
        return {u"genre"_s};
    case TagField::Date:
        return {u"date"_s, u"year"_s};
    case TagField::TrackNumber:
        return {u"track_number"_s, u"track"_s, u"tracknumber"_s};
    case TagField::Comment:
        return {u"comment"_s};
    case TagField::Copyright:
        return {u"copyright"_s};
    }
    return {};
}

TagWriteResult recoverTagWrite(const QString &journal, const TagWriteCallbacks &callbacks)
{
    TagWriteResult result;
    if (!exists(journal))
        return result;
    QLockFile lock(journal + u".lock"_s);
    QString error;
    if (!lock.tryLock() || !recover(journal, callbacks, result, error)) {
        result.errors.append(error.isEmpty() ? TagWriteText::tr("Another Somium session is editing metadata.") : error);
        result.recoveryPending = true;
    }
    return result;
}

TagWriteResult writeTags(const QString &journal, const QStringList &paths, const TagEdits &edits,
                         bool backup, const TagWriteCallbacks &callbacks)
{
    return writeTagGroups(journal, {{tagWriteFormat(paths.value(0)), paths, edits}}, backup, callbacks);
}

TagWriteResult writeTagGroups(const QString &journal, const QList<TagWriteGroup> &groups, bool backup,
                              const TagWriteCallbacks &callbacks)
{
    TagWriteResult result;
    QList<TagWriteGroup> active;
    qsizetype total = 0;
    for (const auto &group : groups) {
        if (group.paths.isEmpty() || group.edits.isEmpty())
            continue;
        const auto error = validateTagEdits(group.format, group.edits);
        if (!error.isEmpty()) {
            result.errors.append(error);
            return result;
        }
        total += group.paths.size();
        active.append(group);
    }
    if (active.isEmpty())
        return result;
    if (!QDir().mkpath(QFileInfo(journal).absolutePath())) {
        result.errors.append(TagWriteText::tr("Could not create the metadata journal directory."));
        return result;
    }
    QLockFile lock(journal + u".lock"_s);
    if (!lock.tryLock()) {
        result.errors.append(TagWriteText::tr("Another Somium session is editing metadata."));
        return result;
    }
    QString error;
    if (!recover(journal, callbacks, result, error)) {
        result.errors.append(error.isEmpty() ? TagWriteText::tr("Metadata recovery could not finish.") : error);
        result.recoveryPending = true;
        return result;
    }
    qsizetype completed = 0;
    if (callbacks.progress)
        callbacks.progress(0, int(total));
    for (const auto &group : std::as_const(active)) {
        if (canceled(callbacks) || result.recoveryPending)
            break;
        QSet<QString> seen;
        for (const auto &input : group.paths) {
            if (canceled(callbacks))
                break;
            const auto path = QDir::cleanPath(QFileInfo(input).absoluteFilePath());
            if (!seen.contains(path)) {
                seen.insert(path);
                error.clear();
                if (!writeOne(journal, path, group.format, group.edits, backup, callbacks, result, error)) {
                    if (!canceled(callbacks))
                        result.errors.append(TagWriteText::tr("%1\n%2").arg(
                            path, error.isEmpty() ? TagWriteText::tr("Could not update metadata.") : error));
                    error.clear();
                    if (!recover(journal, callbacks, result, error)) {
                        result.errors.append(TagWriteText::tr("%1\n%2").arg(
                            path, error.isEmpty() ? TagWriteText::tr("Metadata recovery could not finish.") : error));
                        result.recoveryPending = true;
                        break;
                    }
                }
            }
            if (callbacks.progress)
                callbacks.progress(int(++completed), int(total));
        }
    }
    result.canceled = canceled(callbacks);
    return result;
}

TagWriteResult verifyEmbeddedTags(const QStringList &paths, const TagWriteCallbacks &callbacks)
{
    TagWriteResult result;
    result.inspection = true;
    int processed = 0;
    for (const auto &path : paths) {
        if (canceled(callbacks))
            break;
        const auto format = tagWriteFormat(path);
        QFile source(path);
        QString error;
        QList<TagPatch> patches;
        const auto validate = planner(format);
        if (validate && source.open(QIODevice::ReadOnly)
            && (format == TagFormat::Wave ? verifyWaveTags(source, error) : validate(source, {}, patches, error))) {
            ++result.verified;
        } else {
            if (error.isEmpty())
                error = TagWriteText::tr("Could not open or verify this audio header.");
            result.errors.append(TagWriteText::tr("%1\n%2").arg(path, error));
        }
        if (callbacks.progress)
            callbacks.progress(++processed, paths.size());
    }
    result.canceled = canceled(callbacks);
    return result;
}

} // namespace somium
