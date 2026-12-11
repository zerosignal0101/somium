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
// The metadata keys a reader may use for this field, most specific first. The
// editor uses them to show the value a file already carries in the field the
// user is about to overwrite.
QStringList tagFieldKeys(TagField field);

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
// One editing pass over a selection that may mix container formats. Each group
// carries the fields that format accepts; unsupported or empty groups are
// skipped. The journal lock and recovery run once for the whole pass, and the
// progress callback counts every file across all groups.
struct TagWriteGroup
{
    TagFormat format = TagFormat::Unsupported;
    QStringList paths;
    TagEdits edits;
};

TagWriteResult writeTagGroups(const QString &journal, const QList<TagWriteGroup> &groups, bool backup,
                              const TagWriteCallbacks &callbacks = {});
TagWriteResult recoverTagWrite(const QString &journal, const TagWriteCallbacks &callbacks = {});
TagWriteResult verifyEmbeddedTags(const QStringList &paths, const TagWriteCallbacks &callbacks = {});

} // namespace somium
