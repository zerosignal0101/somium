#pragma once

#include "storage/preferences.h"

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QString>

namespace somium {

struct AudioFile
{
    QString path;
    qint64 size = 0;
    qint64 modifiedMs = 0;
    bool offline = false;
};

struct Session
{
    QString directory;
    QString selectedPath;
    QByteArray geometry;
    // Everything the frame geometry does not carry: dock area, tabification
    // and floating placement, plus the folder sidebar/table split.
    QByteArray layout;
    QByteArray browserState;
    bool recursive = false;
    QList<AudioFile> cachedRows;
    // Folders opened during previous runs, most recent first, so the path strip
    // can offer them again after a relaunch.
    QStringList recentFolders;
    QString playbackPath;
    qint64 playbackPosition = 0;
    // Channels of the file that was open on exit, so the canvas can restore the
    // lane height before the remembered file's peaks have been re-extracted.
    int waveformChannels = 0;
};

// Maps a stored path through the profile's Path Aliases exactly as the session
// and preferences readers do, so other stores that key by path - the user tag
// database, for one - can follow the same move between platforms.
QString mapPortablePath(const QString &path, const QList<PathAlias> &aliases);

class Profile
{
public:
    explicit Profile(const QString &directory = {});

    Session loadSession(const QList<PathAlias> &aliases = {}) const;
    bool saveSession(const Session &session) const;
    Preferences loadPreferences() const;
    bool savePreferences(const Preferences &preferences) const;
    QString identity() const;
    // The folder every cache and index lives under, so a report or the About
    // window can point at the whole of it instead of one database at a time.
    QString cacheDirectory() const;
    QString waveformCache() const;
    QString libraryIndex() const;
    QString folderCache() const;
    QString batchJournal() const;
    QString metadataJournal() const;
    QString userTagDatabase() const;
    QString themeDirectory() const;
    bool usesSystemPaths() const;

private:
    QString configDirectory_;
    QString cacheDirectory_;
    bool usesSystemPaths_;
};

} // namespace somium
