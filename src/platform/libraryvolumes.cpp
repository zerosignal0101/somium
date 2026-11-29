#include "platform/libraryvolumes.h"

#include <QDir>
#include <QCryptographicHash>
#include <QFileInfo>

#include <algorithm>

#ifdef Q_OS_WIN
#include <qt_windows.h>

#include <array>
#include <vector>
#elif defined(Q_OS_LINUX)
#include <QFile>
#include <QHash>

#include <sys/stat.h>
#include <sys/sysmacros.h>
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
#endif

} // namespace

LibraryVolumes mountedLibraryVolumes()
{
    LibraryVolumes volumes;
#ifdef Q_OS_WIN
    std::array<wchar_t, 64> name{};
    const auto iterator = FindFirstVolumeW(name.data(), DWORD(name.size()));
    if (iterator == INVALID_HANDLE_VALUE)
        return volumes;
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
            volumes.append({identity, QDir::cleanPath(QDir::fromNativeSeparators(native)), QStringLiteral("/")});
            path += native.size() + 1;
        }
    } while (FindNextVolumeW(iterator, name.data(), DWORD(name.size())));
    FindVolumeClose(iterator);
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
    for (auto line = mounts.readLine(); !line.isEmpty(); line = mounts.readLine()) {
        const auto fields = line.split(' ');
        const auto separator = fields.indexOf("-");
        if (fields.size() < 8 || separator < 6 || separator + 2 >= fields.size())
            continue;
        const auto path = mountField(fields.at(4));
        auto identity = identities.value(fields.at(2));
        if (identity.isEmpty() && fields.at(separator + 1) == "btrfs") {
            struct stat source{};
            if (::stat(QFile::encodeName(mountField(fields.at(separator + 2))).constData(), &source) == 0
                && S_ISBLK(source.st_mode))
                identity = identities.value(deviceNumber(source.st_rdev));
        }
        if (identity.isEmpty()) {
            const auto filesystem = fields.at(separator + 1);
            const auto source = mountField(fields.at(separator + 2));
            if (filesystem == "nfs" || filesystem == "nfs4" || filesystem == "cifs" || filesystem == "smb3"
                || filesystem == "fuse.sshfs") {
                const auto family = filesystem == "nfs4" ? QByteArray("nfs")
                    : filesystem == "smb3" ? QByteArray("cifs") : filesystem;
                const auto hash = QCryptographicHash::hash(source.toUtf8(), QCryptographicHash::Sha256).toHex();
                identity = QStringLiteral("linux:remote:%1:%2").arg(QString::fromLatin1(family), QString::fromLatin1(hash));
            }
        }
        const auto duplicate = std::find_if(volumes.begin(), volumes.end(),
            [&path](const LibraryVolume &volume) { return volume.mountPath == path; });
        if (duplicate == volumes.end()) {
            volumes.append({std::move(identity), path, mountField(fields.at(3))});
        } else {
            struct stat mounted{};
            if (::stat(QFile::encodeName(path).constData(), &mounted) == 0 && deviceNumber(mounted.st_dev) == fields.at(2))
                *duplicate = {std::move(identity), path, mountField(fields.at(3))};
        }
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
