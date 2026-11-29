#pragma once

#include <QList>
#include <QString>

namespace somium {

struct LibraryVolume
{
    QString identity;
    QString mountPath;
    QString mountedDirectory;

    bool operator==(const LibraryVolume &) const = default;
};

struct VolumeLocation
{
    QString identity;
    QString relativePath;

    bool operator==(const VolumeLocation &) const = default;
};

using LibraryVolumes = QList<LibraryVolume>;

LibraryVolumes mountedLibraryVolumes();
VolumeLocation libraryVolumeForPath(const LibraryVolumes &volumes, const QString &path);
QString resolveLibraryVolume(const LibraryVolumes &volumes, const VolumeLocation &location, const QString &preferred);
bool validVolumeLocation(const VolumeLocation &location);

} // namespace somium
