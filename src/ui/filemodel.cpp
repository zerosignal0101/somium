#include "ui/filemodel.h"

#include "metadata/filemetadata.h"

#include <QDateTime>
#include <QColor>
#include <QFont>
#include <QIcon>
#include <QLocale>

namespace somium {
namespace {

struct ExtraColumn
{
    FileModel::Column column;
    const char *key;
    const char *label;
    bool numeric;
};

constexpr ExtraColumn extraColumns[] = {
    {FileModel::Title, "title", QT_TRANSLATE_NOOP("FileModel", "Title"), false},
    {FileModel::Subtitle, "subtitle", QT_TRANSLATE_NOOP("FileModel", "Subtitle"), false},
    {FileModel::OriginalTitle, "original_title", QT_TRANSLATE_NOOP("FileModel", "Original Title"), false},
    {FileModel::Artist, "artist", QT_TRANSLATE_NOOP("FileModel", "Artist"), false},
    {FileModel::AlbumArtist, "album_artist", QT_TRANSLATE_NOOP("FileModel", "Album Artist"), false},
    {FileModel::Composer, "composer", QT_TRANSLATE_NOOP("FileModel", "Composer"), false},
    {FileModel::Lyricist, "lyricist", QT_TRANSLATE_NOOP("FileModel", "Lyricist"), false},
    {FileModel::Engineer, "engineer", QT_TRANSLATE_NOOP("FileModel", "Engineer"), false},
    {FileModel::Album, "album", QT_TRANSLATE_NOOP("FileModel", "Album"), false},
    {FileModel::OriginalAlbum, "original_album", QT_TRANSLATE_NOOP("FileModel", "Original Album"), false},
    {FileModel::Library, "library", QT_TRANSLATE_NOOP("FileModel", "Library"), false},
    {FileModel::Genre, "genre", QT_TRANSLATE_NOOP("FileModel", "Genre"), false},
    {FileModel::Category, "category", QT_TRANSLATE_NOOP("FileModel", "Category"), false},
    {FileModel::Subcategory, "subcategory", QT_TRANSLATE_NOOP("FileModel", "Subcategory"), false},
    {FileModel::Keywords, "keywords", QT_TRANSLATE_NOOP("FileModel", "Keywords"), false},
    {FileModel::Subject, "subject", QT_TRANSLATE_NOOP("FileModel", "Subject"), false},
    {FileModel::FxName, "fxname", QT_TRANSLATE_NOOP("FileModel", "Effect Name"), false},
    {FileModel::Source, "source", QT_TRANSLATE_NOOP("FileModel", "Source"), false},
    {FileModel::TrackNumber, "track", QT_TRANSLATE_NOOP("FileModel", "Track Number"), false},
    {FileModel::DiscNumber, "disc", QT_TRANSLATE_NOOP("FileModel", "Disc Number"), false},
    {FileModel::BeatCount, "beat_count", QT_TRANSLATE_NOOP("FileModel", "Beat Count"), true},
    {FileModel::Comment, "comment", QT_TRANSLATE_NOOP("FileModel", "Comment"), false},
    {FileModel::Software, "encoder", QT_TRANSLATE_NOOP("FileModel", "Software"), false},
    {FileModel::Codec, "codec", QT_TRANSLATE_NOOP("FileModel", "Codec"), false},
    {FileModel::BitDepth, "bits", QT_TRANSLATE_NOOP("FileModel", "Bit Depth"), true},
    {FileModel::ChannelLayout, "layout", QT_TRANSLATE_NOOP("FileModel", "Channel Layout"), false},
    {FileModel::Bitrate, "bitrate", QT_TRANSLATE_NOOP("FileModel", "Average Bitrate"), true},
    {FileModel::Lossless, "lossless", QT_TRANSLATE_NOOP("FileModel", "Lossless"), true},
    {FileModel::Bpm, "bpm", QT_TRANSLATE_NOOP("FileModel", "BPM"), true},
    {FileModel::MusicalKey, "key", QT_TRANSLATE_NOOP("FileModel", "Musical Key"), false},
    {FileModel::Scale, "scale", QT_TRANSLATE_NOOP("FileModel", "Scale"), false},
    {FileModel::RootNote, "root_note", QT_TRANSLATE_NOOP("FileModel", "Root Note"), false},
    {FileModel::TimeSignature, "time_signature", QT_TRANSLATE_NOOP("FileModel", "Time Signature"), false},
    {FileModel::LoopType, "loop_type", QT_TRANSLATE_NOOP("FileModel", "Loop Type"), false},
    {FileModel::Date, "date", QT_TRANSLATE_NOOP("FileModel", "Date"), false},
    {FileModel::Year, "year", QT_TRANSLATE_NOOP("FileModel", "Year"), false},
    {FileModel::Originator, "originator", QT_TRANSLATE_NOOP("FileModel", "Originator"), false},
    {FileModel::OriginatorReference, "originator_reference", QT_TRANSLATE_NOOP("FileModel", "Originator Reference"), false},
    {FileModel::OriginationDate, "origination_date", QT_TRANSLATE_NOOP("FileModel", "Origination Date"), false},
    {FileModel::OriginationTime, "origination_time", QT_TRANSLATE_NOOP("FileModel", "Origination Time"), false},
    {FileModel::TimeReference, "time_reference", QT_TRANSLATE_NOOP("FileModel", "Time Reference"), true},
    {FileModel::BwfVersion, "bwf_version", QT_TRANSLATE_NOOP("FileModel", "BWF Version"), true},
    {FileModel::Umid, "umid", QT_TRANSLATE_NOOP("FileModel", "UMID"), false},
    {FileModel::CodingHistory, "coding_history", QT_TRANSLATE_NOOP("FileModel", "Coding History"), false},
    {FileModel::Project, "project", QT_TRANSLATE_NOOP("FileModel", "Project"), false},
    {FileModel::Scene, "scene", QT_TRANSLATE_NOOP("FileModel", "Scene"), false},
    {FileModel::Take, "take", QT_TRANSLATE_NOOP("FileModel", "Take"), false},
    {FileModel::Tape, "tape", QT_TRANSLATE_NOOP("FileModel", "Tape"), false},
    {FileModel::IxmlNote, "note", QT_TRANSLATE_NOOP("FileModel", "iXML Note"), false},
    {FileModel::MasterSpeed, "master_speed", QT_TRANSLATE_NOOP("FileModel", "Master Speed"), true},
    {FileModel::TimecodeRate, "timecode_rate", QT_TRANSLATE_NOOP("FileModel", "Timecode Rate"), true},
    {FileModel::TimecodeFlag, "timecode_flag", QT_TRANSLATE_NOOP("FileModel", "Timecode Flag"), false},
    {FileModel::Microphone, "microphone", QT_TRANSLATE_NOOP("FileModel", "Microphone"), false},
    {FileModel::Publisher, "publisher", QT_TRANSLATE_NOOP("FileModel", "Publisher"), false},
    {FileModel::Copyright, "copyright", QT_TRANSLATE_NOOP("FileModel", "Copyright"), false},
    {FileModel::Manufacturer, "manufacturer", QT_TRANSLATE_NOOP("FileModel", "Manufacturer"), false},
    {FileModel::Designer, "designer", QT_TRANSLATE_NOOP("FileModel", "Designer"), false},
    {FileModel::ArchivalLocation, "archival_location", QT_TRANSLATE_NOOP("FileModel", "Archival Location"), false},
    {FileModel::Commissioned, "commissioned", QT_TRANSLATE_NOOP("FileModel", "Commissioned"), false},
    {FileModel::IntegratedLoudness, "integrated_loudness", QT_TRANSLATE_NOOP("FileModel", "Integrated Loudness"), true},
    {FileModel::LoudnessRange, "loudness_range", QT_TRANSLATE_NOOP("FileModel", "Loudness Range"), true},
    {FileModel::MaxTruePeak, "maximum_true_peak", QT_TRANSLATE_NOOP("FileModel", "Maximum True Peak"), true},
    {FileModel::MaxMomentaryLoudness, "maximum_momentary_loudness",
     QT_TRANSLATE_NOOP("FileModel", "Maximum Momentary Loudness"), true},
    {FileModel::MaxShortTermLoudness, "maximum_short_term_loudness",
     QT_TRANSLATE_NOOP("FileModel", "Maximum Short-Term Loudness"), true},
    {FileModel::Markers, "markers", QT_TRANSLATE_NOOP("FileModel", "Markers"), false},
    {FileModel::MidiFormat, "midi_format", QT_TRANSLATE_NOOP("FileModel", "MIDI Format"), false},
    {FileModel::MidiTracks, "midi_tracks", QT_TRANSLATE_NOOP("FileModel", "MIDI Tracks"), true},
    {FileModel::MidiTrackDetails, "midi_track_details", QT_TRANSLATE_NOOP("FileModel", "MIDI Track Details"), false},
    {FileModel::IxmlVersion, "ixml_version", QT_TRANSLATE_NOOP("FileModel", "iXML Version"), false},
    {FileModel::BwfUid, "bwf_uid", QT_TRANSLATE_NOOP("FileModel", "BWF UID"), false},
    {FileModel::FamilyUid, "family_uid", QT_TRANSLATE_NOOP("FileModel", "Family UID"), false},
    {FileModel::Ubits, "user_bits", QT_TRANSLATE_NOOP("FileModel", "User Bits"), false},
    {FileModel::LocationType, "location_type", QT_TRANSLATE_NOOP("FileModel", "Location Type"), false},
    {FileModel::LocationTime, "location_time", QT_TRANSLATE_NOOP("FileModel", "Location Time"), false},
    {FileModel::TakeType, "take_type", QT_TRANSLATE_NOOP("FileModel", "Take Type"), false},
    {FileModel::ReplayGainTrackGain, "replaygain_track_gain",
     QT_TRANSLATE_NOOP("FileModel", "ReplayGain Track Gain"), true},
    {FileModel::ReplayGainTrackPeak, "replaygain_track_peak",
     QT_TRANSLATE_NOOP("FileModel", "ReplayGain Track Peak"), true},
    {FileModel::ReplayGainAlbumGain, "replaygain_album_gain",
     QT_TRANSLATE_NOOP("FileModel", "ReplayGain Album Gain"), true},
    {FileModel::ReplayGainAlbumPeak, "replaygain_album_peak",
     QT_TRANSLATE_NOOP("FileModel", "ReplayGain Album Peak"), true},
    {FileModel::ReplayGainReferenceLoudness, "replaygain_reference_loudness",
     QT_TRANSLATE_NOOP("FileModel", "ReplayGain Reference"), true},
    {FileModel::R128TrackGain, "r128_track_gain", QT_TRANSLATE_NOOP("FileModel", "R128 Track Gain"), true},
    {FileModel::R128AlbumGain, "r128_album_gain", QT_TRANSLATE_NOOP("FileModel", "R128 Album Gain"), true},
};

const ExtraColumn *extraColumn(int column)
{
    for (const auto &entry : extraColumns) {
        if (static_cast<int>(entry.column) == column)
            return &entry;
    }
    return nullptr;
}

} // namespace

FileModel::FileModel(QObject *parent)
    : QAbstractTableModel(parent)
{
}

int FileModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(files_.size());
}

int FileModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

Qt::ItemFlags FileModel::flags(const QModelIndex &index) const
{
    const auto base = QAbstractTableModel::flags(index);
    return index.isValid() && index.row() < files_.size() && !files_.at(index.row()).offline
        ? base | Qt::ItemIsDragEnabled : base;
}

QVariant FileModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= files_.size())
        return {};

    const auto &file = files_.at(index.row());
    const auto *metadata = metadata_.size() == files_.size() ? &metadata_.at(index.row()) : nullptr;
    if (role == offlineRole)
        return file.offline;
    if (role == playingRole)
        return !playingPath_.isEmpty() && file.path == playingPath_;
    if (role == Qt::ToolTipRole && file.offline)
        return tr("Offline\n%1").arg(file.path);
    if (role == Qt::ToolTipRole) {
        // A cell can elide long values; the tooltip reveals the full text of
        // the hovered attribute rather than repeating the file path.
        const auto text = data(index, Qt::DisplayRole).toString();
        return text.isEmpty() ? file.path : text;
    }
    if (index.column() == Name && (role == categoryRole || role == topologyRole
        || role == formatCategoryRole || role == channelTopologyRole)) {
        const auto &search = searchRows_.at(index.row());
        const auto extension = QStringView(search.path).sliced(search.extensionStart);
        const auto isStems = [&] {
            if (file.path.contains(u".stem.", Qt::CaseInsensitive))
                return true;
            if (!metadata)
                return false;
            for (const auto &field : metadata->cachedFields) {
                if (field.key == u"layout") {
                    const auto text = field.value.toString();
                    if (text.contains(u"stem", Qt::CaseInsensitive) || text.contains(u"multi-stream", Qt::CaseInsensitive))
                        return true;
                }
            }
            return false;
        };
        if (role == topologyRole)
            return metadata ? metadata->channels : 0;
        if (role == channelTopologyRole) {
            if (isStems())
                return static_cast<int>(ChannelTopology::Stems);
            const int ch = metadata ? metadata->channels : 0;
            if (ch == 1)
                return static_cast<int>(ChannelTopology::Mono);
            if (ch == 2)
                return static_cast<int>(ChannelTopology::Stereo);
            if (ch > 2)
                return static_cast<int>(ChannelTopology::Multichannel);
            return static_cast<int>(ChannelTopology::Unknown);
        }
        auto category = FormatCategory::Unknown;
        if (extension == u"mid" || extension == u"midi" || extension == u"mod" || extension == u"xm"
            || extension == u"it" || extension == u"s3m")
            category = FormatCategory::Midi;
        else if (extension == u"mp4" || extension == u"mkv" || extension == u"webm")
            category = FormatCategory::Video;
        else if (extension == u"rex" || extension == u"rx2" || extension == u"dsf" || extension == u"dff")
            category = FormatCategory::Special;
        else if (metadata && metadata->lossless.has_value())
            category = *metadata->lossless ? FormatCategory::Lossless : FormatCategory::Lossy;
        else if (extension == u"mp3" || extension == u"opus" || extension == u"aac" || extension == u"ogg"
                 || extension == u"m4a" || extension == u"wma")
            category = FormatCategory::Lossy;
        else if (extension == u"wav" || extension == u"wave" || extension == u"bwf" || extension == u"rf64"
                 || extension == u"bw64" || extension == u"flac" || extension == u"wv" || extension == u"aiff"
                 || extension == u"aif" || extension == u"aifc" || extension == u"ape" || extension == u"tta")
            category = FormatCategory::Lossless;

        if (role == formatCategoryRole)
            return static_cast<int>(category);
        switch (category) {
        case FormatCategory::Lossless: return QColor(0x4D, 0xA3, 0xFF);
        case FormatCategory::Lossy: return QColor(0xEB, 0x90, 0x34);
        case FormatCategory::Midi: return QColor(0x42, 0xB8, 0x83);
        case FormatCategory::Video: return QColor(0xAB, 0x7D, 0xF6);
        case FormatCategory::Special: return QColor(0x6E, 0x7B, 0xF2);
        case FormatCategory::Unknown: return {};
        }
    }
    if (role == Qt::DecorationRole && index.column() == Name && file.offline)
        return QIcon::fromTheme(QIcon::ThemeIcon::NetworkOffline);
    if (role != Qt::DisplayRole && role != sortRole)
        return {};

    const auto nameOffset = file.path.lastIndexOf(u'/');
    switch (index.column()) {
    case Name:
        return file.path.sliced(nameOffset + 1);
    case Parent:
        return file.path.left(nameOffset).section(u'/', -1);
    case Size:
        if (role == sortRole)
            return file.size;
        return file.size >= 0 ? QLocale().formattedDataSize(file.size) : QString{};
    case Modified:
        if (role == sortRole)
            return file.modifiedMs;
        return file.modifiedMs != 0
            ? QLocale().toString(QDateTime::fromMSecsSinceEpoch(file.modifiedMs), QLocale::ShortFormat)
            : QString{};
    case Extension: {
        const auto dot = file.path.lastIndexOf(u'.');
        return dot > nameOffset + 1 ? file.path.sliced(dot + 1) : QString{};
    }
    case Path:
        return file.path;
    case Duration:
        if (role == sortRole)
            return metadata ? metadata->duration : -1;
        return metadata && metadata->duration >= 0
            ? QLocale().toString(metadata->duration / 1000.0, 'f', 3) : QString{};
    case SampleRate:
        if (role == sortRole)
            return metadata ? metadata->sampleRate : 0;
        return metadata && metadata->sampleRate ? QLocale().toString(metadata->sampleRate) : QString{};
    case Channels:
        if (role == sortRole)
            return metadata ? metadata->channels : 0;
        return metadata && metadata->channels ? QString::number(metadata->channels) : QString{};
    case Description:
        return metadata ? metadata->description : QString{};
    default:
        break;
    }

    const auto *extra = extraColumn(index.column());
    if (!extra || !metadata)
        return {};
    for (const auto &field : metadata->cachedFields) {
        if (field.key != QLatin1String(extra->key))
            continue;
        return role == sortRole ? field.value : metadataText(field, true);
    }
    return {};
}

QVariant FileModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};

    switch (section) {
    case Name:
        return tr("File name");
    case Parent:
        return tr("Parent");
    case Size:
        return tr("Size");
    case Modified:
        return tr("Modified");
    case Extension:
        return tr("Extension");
    case Path:
        return tr("Full Path");
    case Duration:
        return tr("Duration (s)");
    case SampleRate:
        return tr("Sample Rate (Hz)");
    case Channels:
        return tr("Channels");
    case Description:
        return tr("Description");
    default:
        break;
    }
    const auto *extra = extraColumn(section);
    return extra ? tr(extra->label) : QString{};
}

QString FileModel::columnKey(int column)
{
    switch (column) {
    case Name: return QStringLiteral("file_name");
    case Parent: return QStringLiteral("parent");
    case Size: return QStringLiteral("size");
    case Modified: return QStringLiteral("modified");
    case Extension: return QStringLiteral("extension");
    case Path: return QStringLiteral("full_path");
    case Duration: return QStringLiteral("duration");
    case SampleRate: return QStringLiteral("hz");
    case Channels: return QStringLiteral("ch");
    case Description: return QStringLiteral("description");
    default: break;
    }
    const auto *extra = extraColumn(column);
    return extra ? QString::fromLatin1(extra->key) : QString{};
}

bool FileModel::isNumericColumn(int column)
{
    if (column == Size || column == Modified || column == Duration || column == SampleRate || column == Channels)
        return true;
    const auto *extra = extraColumn(column);
    return extra && extra->numeric;
}

void FileModel::setFiles(QList<AudioFile> files, QList<SearchFile> searchRows)
{
    if (searchRows.size() != files.size()) {
        searchRows.clear();
        searchRows.reserve(files.size());
        for (const auto &file : std::as_const(files))
            searchRows.append(searchFile(file));
    }
    beginResetModel();
    files_ = std::move(files);
    searchRows_ = std::move(searchRows);
    metadata_.clear();
    endResetModel();
}

void FileModel::setMetadata(QList<SearchMetadata> metadata)
{
    metadata_ = std::move(metadata);
    if (rowCount() > 0)
        emit dataChanged(index(0, 0), index(rowCount() - 1, ColumnCount - 1),
                         {Qt::DisplayRole, sortRole, categoryRole, topologyRole, formatCategoryRole, channelTopologyRole});
}

const QList<AudioFile> &FileModel::files() const
{
    return files_;
}

QModelIndex FileModel::indexForPath(const QString &path) const
{
    if (path.isEmpty())
        return {};

    for (int row = 0; row < files_.size(); ++row) {
        if (files_.at(row).path == path)
            return index(row, 0);
    }
    return {};
}

void FileModel::setPlayingPath(QString path)
{
    if (playingPath_ == path)
        return;
    const auto previous = indexForPath(playingPath_);
    playingPath_ = std::move(path);
    const auto current = indexForPath(playingPath_);
    for (const auto &item : {previous, current}) {
        if (item.isValid())
            emit dataChanged(item, index(item.row(), columnCount() - 1), {playingRole, Qt::DisplayRole});
    }
}

} // namespace somium
