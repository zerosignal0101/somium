#pragma once

#include "search/query.h"

#include <QAbstractTableModel>
#include <QCoreApplication>

namespace somium {

enum class FormatCategory
{
    Unknown,
    Lossless,
    Lossy,
    Midi,
    Video,
    Special,
};

enum class ChannelTopology
{
    Unknown,
    Mono,
    Stereo,
    Multichannel,
    Stems,
};

class FileModel final : public QAbstractTableModel
{
    // The column labels are marked with QT_TRANSLATE_NOOP in the FileModel
    // context, so the model declares that context for its own tr() calls too.
    Q_DECLARE_TR_FUNCTIONS(FileModel)

public:
    enum Column {
        Name, Parent, Size, Modified, Extension, Path, Duration, SampleRate, Channels, Description,
        Title, Subtitle, OriginalTitle,
        Artist, AlbumArtist, Composer, Lyricist, Engineer,
        Album, OriginalAlbum, Library,
        Genre, Category, Subcategory, Keywords, Subject, FxName, Source,
        TrackNumber, DiscNumber, BeatCount,
        Comment, Software,
        Codec, BitDepth, ChannelLayout, Bitrate, Lossless,
        Bpm, MusicalKey, Scale, RootNote, TimeSignature, LoopType,
        Date, Year,
        Originator, OriginatorReference, OriginationDate, OriginationTime, TimeReference, BwfVersion,
        Umid, CodingHistory, Project, Scene, Take, Tape, IxmlNote, MasterSpeed, TimecodeRate, TimecodeFlag,
        Microphone,
        Publisher, Copyright, Manufacturer, Designer, ArchivalLocation, Commissioned,
        IntegratedLoudness, LoudnessRange, MaxTruePeak, MaxMomentaryLoudness, MaxShortTermLoudness,
        Markers, MidiFormat, MidiTracks, MidiTrackDetails,
        IxmlVersion, BwfUid, FamilyUid, Ubits, LocationType, LocationTime, TakeType,
        ReplayGainTrackGain, ReplayGainTrackPeak, ReplayGainAlbumGain, ReplayGainAlbumPeak,
        ReplayGainReferenceLoudness, R128TrackGain, R128AlbumGain,
        ColumnCount
    };
    enum { sortRole = Qt::UserRole + 3, categoryRole, topologyRole, offlineRole,
           playingRole, formatCategoryRole, channelTopologyRole };

    explicit FileModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    static QString columnKey(int column);
    static bool isNumericColumn(int column);

    void setFiles(QList<AudioFile> files, QList<SearchFile> searchRows = {});
    void setMetadata(QList<SearchMetadata> metadata);
    const QList<AudioFile> &files() const;
    const QList<SearchFile> &searchRows() const { return searchRows_; }
    const QList<SearchMetadata> &metadata() const { return metadata_; }
    QModelIndex indexForPath(const QString &path) const;
    void setPlayingPath(QString path);

private:
    QList<AudioFile> files_;
    QList<SearchFile> searchRows_;
    QList<SearchMetadata> metadata_;
    QString playingPath_;
};

} // namespace somium
