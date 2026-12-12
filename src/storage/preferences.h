#pragma once

#include "audio/framerange.h"
#include "audio/monitor.h"
#include "audio/outputsettings.h"
#include "audio/recording.h"
#include "platform/libraryvolumes.h"
#include "storage/batchtarget.h"

#include <QByteArray>
#include <QHash>
#include <QStringList>

namespace somium {

enum class CjkLanguage
{
    System,
    SimplifiedChinese,
    TraditionalChinese,
    Japanese,
    Korean,
};

enum class Density
{
    Compact,
    Standard,
    Comfortable,
};

enum class TagEncoding
{
    Automatic,
    Gbk,
    ShiftJis,
    Latin1,
};

enum class PlaybackMode
{
    PlayOne,
    Sequential,
    RepeatList,
    Shuffle,
};

enum class Visualization
{
    Waveform,
    FrequencySpectrum,
    MusicalSpectrum,
};

enum class FolderScanMode
{
    Detail,
    Cache,
    Bullet,
};

// Animations the desktop can ask us to skip: the level meter's decay, the
// progress-driven playhead repaint and the fade effects. System follows the
// desktop; the other two pin the answer for this profile.
enum class MotionSetting
{
    System,
    Reduced,
    Full,
};

enum class MetadataFormat { Text, Tsv, Csv, Json, Markdown, Summary, Paths, Names, Template };

struct MetadataExportPreset
{
    QString name;
    MetadataFormat format = MetadataFormat::Tsv;
    QStringList fields;
    QString pattern;
};

inline constexpr bool isBatchMetadataFormat(MetadataFormat format)
{
    return format >= MetadataFormat::Tsv && format <= MetadataFormat::Markdown;
}

struct TypographyPreferences
{
    QString family;
    QString numericFamily;
    QStringList fallbackFamilies;
    qreal pointSize = 0;
    int weight = 0;
    Density density = Density::Standard;
    CjkLanguage cjkLanguage = CjkLanguage::System;
};

struct SavedSearch
{
    QString name;
    QString query;
    QStringList facets;
    bool global = false;
    int sortColumn = -1;
    bool descending = false;
};

struct PathAlias
{
    QString name;
    QString windowsRoot;
    QString ubuntuRoot;

    bool operator==(const PathAlias &) const = default;
};

struct Preferences
{
    bool keepInTray = true;
    bool escapeHides = false;
    // The first close hides the window instead of quitting. Announce that once,
    // then stay quiet: repeating the bubble on every close would train the
    // reader to dismiss it without reading. It sits after the two lifecycle
    // switches so existing two-value aggregate initialisers keep their meaning.
    bool trayHintShown = false;
    TypographyPreferences typography;
    // "system" follows the desktop's light/dark direction (and its
    // high-contrast preference); any other value names a theme pack.
    QString themeId = QStringLiteral("system");
    bool borderlessWindow = false;
    QHash<QString, QString> shortcuts;
    QString recallShortcut;
    TagEncoding tagEncoding = TagEncoding::Automatic;
    QHash<QString, TagEncoding> folderEncodings;
    bool doubleClickAuditions = false;
    bool keepPlaybackPosition = false;
    QString midiSoundFont;
    AudioOutputSettings audioOutput;
    bool dimNonmatches = false;
    bool metadataExportHeaders = true;
    MetadataFormat metadataCopyFormat = MetadataFormat::Tsv;
    QString metadataCopyPreset;
    QList<MetadataExportPreset> metadataExportPresets;
    FolderScanMode folderScanMode = FolderScanMode::Detail;
    bool throttleScans = false;
    QByteArray fileColumns;
    QStringList indexRoots;
    QHash<QString, VolumeLocation> indexVolumeLocations;
    QStringList favoriteFolders;
    QList<PathAlias> pathAliases;
    bool indexAcoustics = false;
    QList<SavedSearch> savedSearches;
    bool separateWaveformChannels = true;
    // Workspace layout that the frame geometry and the session's dock state do
    // not carry: the folder sidebar and the two transport drawers.
    bool foldersSidebarVisible = true;
    bool loudnessPanelVisible = false;
    bool pitchPanelVisible = false;
    // Remembered height of one waveform lane, in logical pixels. The canvas
    // asks for one lane per channel, so a multichannel file grows the preview
    // instead of squeezing every channel into the old fixed strip.
    int waveformLaneHeight = 47;
    Visualization visualization = Visualization::Waveform;
    WaveformSnap waveformSnap = WaveformSnap::Off;
    ClipPreset clipPreset;
    QList<BatchTarget> batchTargets;
    bool loopPlayback = false;
    int volumeDb = 0;
    MonitorDim monitorDim = MonitorDim::Minus12;
    QString recordingDirectory;
    RecordingFormat recordingFormat = RecordingFormat::Wave;
    PlaybackMode playbackMode = PlaybackMode::PlayOne;
    MotionSetting motion = MotionSetting::System;
    // "system", "en" or a Qt locale name such as "zh_CN". Loading lives in
    // app/localization; the preference only names the choice.
    QString language = QStringLiteral("system");
};

bool validPathAlias(const PathAlias &alias);

} // namespace somium
