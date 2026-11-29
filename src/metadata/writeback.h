#pragma once

#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

#include <functional>

namespace somium {

enum class TagField {
    Description, Originator, OriginatorReference, OriginationDate, OriginationTime, TimeReference, Umid,
    Project, Scene, Take, Tape, Note,
    Title, Artist, Album, AlbumArtist, Genre, Date, TrackNumber, Comment, Copyright,
};

enum class TagFormat { Unsupported, Wave, Flac, Ogg, Mp3 };

using TagEdits = QMap<TagField, QString>;

struct TagFieldInfo
{
    TagField field;
    QString label;
};

TagFormat tagWriteFormat(const QString &path);
QList<TagFieldInfo> writeableTags(TagFormat format);
QString validateTagEdits(TagFormat format, const TagEdits &edits);

enum class TagWriteBoundary { StageCreated, Prepared, Replaced, RecoveryStarted, OriginalReleased };

struct TagWriteCallbacks
{
    std::function<bool()> canceled;
    std::function<void(int, int)> progress;
    std::function<void(TagWriteBoundary)> boundary;
};

struct TagWriteResult
{
    QStringList changed;
    QStringList errors;
    int unchanged = 0;
    int verified = 0;
    bool inspection = false;
    bool recoveryPending = false;
    bool canceled = false;
};

TagWriteResult writeTags(const QString &journal, const QStringList &paths, const TagEdits &edits,
                         bool backup, const TagWriteCallbacks &callbacks = {});
TagWriteResult recoverTagWrite(const QString &journal, const TagWriteCallbacks &callbacks = {});
TagWriteResult verifyEmbeddedTags(const QStringList &paths, const TagWriteCallbacks &callbacks = {});

} // namespace somium
