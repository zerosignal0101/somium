#include "platform/libraryvolumes.h"

#include <QDir>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <winnetwk.h>

#include <array>
#include <vector>
#elif defined(Q_OS_LINUX)
#include <QFile>
#include <QHash>

#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <dirent.h>
#include <unistd.h>
#endif

namespace somium {
namespace {

#ifdef Q_OS_WIN
constexpr auto pathCase = Qt::CaseInsensitive;
#else
constexpr auto pathCase = Qt::CaseSensitive;
#endif

QString relativeTo(const QString &root, const QString &path)
{
    if (path.compare(root, pathCase) == 0)
        return QStringLiteral(".");
    const auto prefix = root.endsWith(u'/') ? root : root + u'/';
    return path.startsWith(prefix, pathCase) ? path.mid(prefix.size()) : QString{};
}

QString joined(const QString &root, const QString &relative)
{
    return relative == u"." ? root : QDir::cleanPath(QDir(root).filePath(relative));
}

#ifdef Q_OS_WIN
LibraryVolume uncVolume(const QString &path)
{
    if (!path.startsWith(u"//"))
        return {};
    const auto host = path.indexOf(u'/', 2);
    if (host <= 2)
        return {};
    const auto slash = path.indexOf(u'/', host + 1);
    const auto root = slash < 0 ? path : path.left(slash);
    if (root.size() <= host + 1 || path.startsWith(u"//?/") || path.startsWith(u"//./"))
        return {};
    const auto hash = QCryptographicHash::hash(root.toCaseFolded().toUtf8(), QCryptographicHash::Sha256).toHex();
    return {QStringLiteral("win:remote:") + QString::fromLatin1(hash), root, QStringLiteral("/")};
}

QString remoteIdentity(const QString &share)
{
    const auto hash = QCryptographicHash::hash(share.toCaseFolded().toUtf8(), QCryptographicHash::Sha256).toHex();
    return QStringLiteral("win:remote:") + QString::fromLatin1(hash);
}

// A Windows network name is written with backslashes and may keep a trailing
// separator; the rest of the program compares '/'-separated paths. The leading
// double slash is the share marker, so it has to survive untouched.
QString remoteRoot(const QString &native)
{
    auto path = QDir::fromNativeSeparators(native);
    while (path.size() > 2 && path.endsWith(u'/'))
        path.chop(1);
    return path;
}
#endif

#ifdef Q_OS_LINUX
QString mountField(QByteArray field)
{
    field.replace("\\040", " ");
    field.replace("\\011", "\t");
    field.replace("\\012", "\n");
    field.replace("\\134", "\\");
    return QFile::decodeName(field);
}

QByteArray deviceNumber(dev_t device)
{
    return QByteArray::number(major(device)) + ':' + QByteArray::number(minor(device));
}

QString identityFor(const QString &family, const QString &source)
{
    const auto hash = QCryptographicHash::hash(source.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QStringLiteral("linux:remote:%1:%2").arg(family, QString::fromLatin1(hash));
}

// Remote filesystems name the server in the mount source, which survives a
// remount at a different path. kio-fuse is the exception: it creates a mount
// directory with a per-session suffix, so the share path below it is the part
// that stays the same.
QString remoteIdentity(const QString &filesystem, const QString &source, const QString &mountPath)
{
    static const QSet<QString> remoteFilesystems{
        QStringLiteral("nfs"), QStringLiteral("nfs4"), QStringLiteral("cifs"), QStringLiteral("smb3"),
        QStringLiteral("ceph"), QStringLiteral("glusterfs"), QStringLiteral("fuse.sshfs"),
        QStringLiteral("fuse.rclone"), QStringLiteral("fuse.davfs2"), QStringLiteral("fuse.smbnetfs"),
        QStringLiteral("fuse.kio-fuse"),
    };
    if (!remoteFilesystems.contains(filesystem))
        return {};
    if (filesystem == u"fuse.kio-fuse") {
        static const QRegularExpression kioMount(QStringLiteral("^/run/user/[0-9]+/kio-fuse-[^/]+/(.+)$"));
        const auto match = kioMount.match(mountPath);
        if (match.hasMatch())
            return identityFor(QStringLiteral("kio"), match.captured(1));
    }
    const auto family = filesystem == u"nfs4" ? QStringLiteral("nfs")
        : filesystem == u"smb3" ? QStringLiteral("cifs")
        : filesystem.startsWith(u"fuse.") ? QStringLiteral("fuse") : filesystem;
    return identityFor(family, source);
}

QString runtimeDirectory()
{
    const auto configured = qEnvironmentVariable("XDG_RUNTIME_DIR");
    return configured.isEmpty() ? QStringLiteral("/run/user/%1").arg(::getuid()) : configured;
}

// Names only. Asking QDir for directories would stat every entry, and each gvfs
// entry is a mount point whose stat can wait on a server that no longer answers.
QStringList childNames(const QString &root)
{
    QStringList names;
    DIR *directory = ::opendir(QFile::encodeName(root).constData());
    if (!directory)
        return names;
    while (const auto *entry = ::readdir(directory)) {
        const auto name = QFile::decodeName(entry->d_name);
        if (name == u"." || name == u"..")
            continue;
        names.append(name);
    }
    ::closedir(directory);
    std::sort(names.begin(), names.end());
    return names;
}
#endif

} // namespace

LibraryVolumes mountedLibraryVolumes()
{
    LibraryVolumes volumes;
#ifdef Q_OS_WIN
    const auto addVolume = [&volumes](const QString &identity, const QString &mountPath) {
        const auto duplicate = std::find_if(volumes.cbegin(), volumes.cend(), [&mountPath](const LibraryVolume &volume) {
            return volume.mountPath == mountPath;
        });
        if (duplicate == volumes.cend())
            volumes.append({identity, mountPath, QStringLiteral("/")});
    };
    std::array<wchar_t, 64> name{};
    const auto iterator = FindFirstVolumeW(name.data(), DWORD(name.size()));
    if (iterator != INVALID_HANDLE_VALUE) {
        do {
            DWORD required = 0;
            std::vector<wchar_t> paths(1024);
            if (!GetVolumePathNamesForVolumeNameW(name.data(), paths.data(), DWORD(paths.size()), &required)) {
                if (GetLastError() != ERROR_MORE_DATA || required <= paths.size() || required > 65536)
                    continue;
                paths.resize(required);
                if (!GetVolumePathNamesForVolumeNameW(name.data(), paths.data(), DWORD(paths.size()), &required))
                    continue;
            }
            const auto identity = QStringLiteral("win:") + QString::fromWCharArray(name.data()).toCaseFolded();
            for (const auto *path = paths.data(); *path; ) {
                const auto native = QString::fromWCharArray(path);
                addVolume(identity, QDir::cleanPath(QDir::fromNativeSeparators(native)));
                path += native.size() + 1;
            }
        } while (FindNextVolumeW(iterator, name.data(), DWORD(name.size())));
        FindVolumeClose(iterator);
    }
    // A mapped share carries no volume GUID, so FindFirstVolume never lists it.
    // GetDriveType answers from the cached drive table, and the UNC name below
    // the drive letter is the identity that survives a change of letter.
    const auto drives = GetLogicalDrives();
    for (int letter = 0; letter < 26; ++letter) {
        if ((drives & (1 << letter)) == 0)
            continue;
        wchar_t root[4] = {wchar_t(u'A' + letter), L':', L'\\', L'\0'};
        if (GetDriveTypeW(root) != DRIVE_REMOTE)
            continue;
        wchar_t local[3] = {wchar_t(u'A' + letter), L':', L'\0'};
        std::array<wchar_t, 1024> target{};
        DWORD size = DWORD(target.size());
        if (WNetGetConnectionW(local, target.data(), &size) != NO_ERROR)
            continue;
        const auto share = remoteRoot(QString::fromWCharArray(target.data()));
        if (share.startsWith(u"//"))
            addVolume(remoteIdentity(share), QString::fromWCharArray(root, 3));
    }
    // Connections without a drive letter only exist in the network provider's
    // list. A single enumeration covers them without touching each server.
    HANDLE connections = nullptr;
    if (WNetOpenEnumW(RESOURCE_CONNECTED, RESOURCETYPE_DISK, 0, nullptr, &connections) == NO_ERROR) {
        std::vector<wchar_t> buffer(16 * 1024);
        for (;;) {
            DWORD count = DWORD(-1);
            DWORD size = DWORD(buffer.size() * sizeof(wchar_t));
            const auto status = WNetEnumResourceW(connections, &count, buffer.data(), &size);
            if (status == ERROR_MORE_DATA) {
                if (size <= buffer.size() * sizeof(wchar_t))
                    break;
                buffer.resize(size / sizeof(wchar_t) + 1);
                continue;
            }
            if (status != NO_ERROR || count == 0)
                break;
            for (DWORD index = 0; index < count; ++index) {
                const auto *entry = reinterpret_cast<const NETRESOURCEW *>(buffer.data()) + index;
                if (!entry->lpRemoteName)
                    continue;
                const auto share = remoteRoot(QString::fromWCharArray(entry->lpRemoteName));
                if (share.startsWith(u"//"))
                    addVolume(remoteIdentity(share), share);
            }
        }
        WNetCloseEnum(connections);
    }
#elif defined(Q_OS_LINUX)
    const QDir uuidDirectory(QStringLiteral("/dev/disk/by-uuid"));
    QHash<QByteArray, QString> identities;
    for (const auto &entry : uuidDirectory.entryInfoList(QDir::System | QDir::NoDotAndDotDot)) {
        struct stat device{};
        if (::stat(QFile::encodeName(entry.filePath()).constData(), &device) == 0 && S_ISBLK(device.st_mode)) {
            const auto number = deviceNumber(device.st_rdev);
            const auto id = QStringLiteral("linux:") + entry.fileName();
            if (!identities.contains(number) || id < identities.value(number))
                identities.insert(number, id);
        }
    }
    QFile mounts(QStringLiteral("/proc/self/mountinfo"));
    if (!mounts.open(QIODevice::ReadOnly))
        return volumes;
    // Keyed by mount point, because one path can carry several layers and the
    // visible one is the newest. The mount table already records that order;
    // asking the kernel to stat the path instead would block on a dead share.
    QHash<QString, qsizetype> mountSlots;
    QHash<QString, qulonglong> ranks;
    for (auto line = mounts.readLine(); !line.isEmpty(); line = mounts.readLine()) {
        const auto fields = line.split(' ');
        const auto separator = fields.indexOf("-");
        if (fields.size() < 8 || separator < 6 || separator + 2 >= fields.size())
            continue;
        const auto path = mountField(fields.at(4));
        const auto filesystem = mountField(fields.at(separator + 1));
        auto identity = identities.value(fields.at(2));
        if (identity.isEmpty() && filesystem == u"btrfs") {
            struct stat source{};
            if (::stat(QFile::encodeName(mountField(fields.at(separator + 2))).constData(), &source) == 0
                && S_ISBLK(source.st_mode))
                identity = identities.value(deviceNumber(source.st_rdev));
        }
        if (identity.isEmpty())
            identity = remoteIdentity(filesystem, mountField(fields.at(separator + 2)), path);
        const auto rank = fields.at(0).toULongLong();
        const auto slot = mountSlots.constFind(path);
        if (slot == mountSlots.cend()) {
            mountSlots.insert(path, volumes.size());
            ranks.insert(path, rank);
            volumes.append({std::move(identity), path, mountField(fields.at(3))});
        } else if (rank > ranks.value(path)) {
            ranks.insert(path, rank);
            volumes[slot.value()] = {std::move(identity), path, mountField(fields.at(3))};
        }
    }
    // GVFS keeps each remote share as a directory inside its own FUSE mount, so
    // the shares never reach the mount table and have to be listed separately.
    const auto gvfs = runtimeDirectory() + QStringLiteral("/gvfs");
    for (const auto &name : childNames(gvfs)) {
        const auto path = gvfs + u'/' + name;
        if (mountSlots.contains(path))
            continue;
        volumes.append({identityFor(QStringLiteral("gvfs"), name), path, QStringLiteral("/")});
    }
#endif
    std::stable_sort(volumes.begin(), volumes.end(), [](const LibraryVolume &left, const LibraryVolume &right) {
        return left.mountPath < right.mountPath;
    });
    return volumes;
}

bool validVolumeLocation(const VolumeLocation &location)
{
    const auto &relative = location.relativePath;
    return (location.identity.startsWith(u"win:") || location.identity.startsWith(u"linux:"))
        && location.identity.size() <= 128 && !location.identity.contains(QChar::Null)
        && !relative.isEmpty() && relative.size() <= 4096 && !relative.contains(QChar::Null)
        && !QDir::isAbsolutePath(relative) && !relative.startsWith(u"../") && relative != u".."
        && QDir::cleanPath(relative) == relative
#ifdef Q_OS_WIN
        && !relative.contains(u'\\') && !relative.contains(u':')
#endif
        ;
}

VolumeLocation libraryVolumeForPath(const LibraryVolumes &volumes, const QString &path)
{
    const LibraryVolume *best = nullptr;
    QString relative;
    for (const auto &volume : volumes) {
        if (best && best->mountPath.size() > volume.mountPath.size())
            continue;
        auto match = relativeTo(volume.mountPath, path);
        if (!match.isEmpty()) {
            best = &volume;
            relative = std::move(match);
        }
    }
    if (!best) {
#ifdef Q_OS_WIN
        const auto network = uncVolume(path);
        if (!network.identity.isEmpty())
            return {network.identity, relativeTo(network.mountPath, path)};
#endif
        return {};
    }
    if (best->identity.isEmpty())
        return {};
    return {best->identity, relativeTo(QStringLiteral("/"), joined(best->mountedDirectory, relative))};
}

QString resolveLibraryVolume(const LibraryVolumes &volumes, const VolumeLocation &location, const QString &preferred)
{
    if (!validVolumeLocation(location))
        return {};
    const auto underlying = joined(QStringLiteral("/"), location.relativePath);
    QString best;
    for (const auto &volume : volumes) {
        if (volume.identity != location.identity)
            continue;
        const auto relative = relativeTo(volume.mountedDirectory, underlying);
        if (relative.isEmpty())
            continue;
        const auto candidate = joined(volume.mountPath, relative);
        const auto actual = libraryVolumeForPath(volumes, candidate);
        if (actual.identity != location.identity || actual.relativePath.compare(location.relativePath, pathCase) != 0
            || !QFileInfo(candidate).isDir())
            continue;
        if (candidate.compare(preferred, pathCase) == 0)
            return preferred;
        if (best.isEmpty() || candidate.size() < best.size() || (candidate.size() == best.size() && candidate < best))
            best = candidate;
    }
    return best;
}

} // namespace somium
