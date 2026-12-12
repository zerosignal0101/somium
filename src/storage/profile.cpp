#include "storage/profile.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace somium {
namespace {

constexpr qsizetype maxStoredRows = 256;
// The recent-folder menu is a shortlist, not a log.
constexpr qsizetype maxRecentFolders = 12;
// Dock and splitter state is a few hundred bytes; anything past this is a
// corrupt or hand-edited session rather than a richer layout.
constexpr qsizetype maxLayoutBytes = 64 * 1024;
constexpr qint64 maxDocumentBytes = 2 * 1024 * 1024;
constexpr int schemaVersion = 1;

QJsonObject readDocument(const QString &path)
{
    QFile file(path);
    if (!file.exists())
        return {};

    bool unreadable = !file.open(QIODevice::ReadOnly) || file.size() > maxDocumentBytes;
    QJsonParseError failure{};
    QJsonDocument document;
    if (!unreadable) {
        document = QJsonDocument::fromJson(file.read(maxDocumentBytes + 1), &failure);
        unreadable = failure.error != QJsonParseError::NoError || !document.isObject()
            || document.object().value(QStringLiteral("version")).toInt() != schemaVersion;
    }
    if (!unreadable)
        return document.object();

    // A damaged or foreign file must survive long enough to be inspected. The
    // next save replaces it in place, so keep the first copy seen beside it
    // instead of letting a silent default overwrite the only version.
    const auto backup = path + QStringLiteral(".bak");
    if (!QFileInfo::exists(backup))
        QFile::copy(path, backup);
    return {};
}

bool writeDocument(const QString &path, QJsonObject object)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return false;

    object.insert(QStringLiteral("version"), schemaVersion);
    const auto bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (bytes.size() > maxDocumentBytes)
        return false;

    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

bool windowsAbsolute(QStringView path)
{
    static const QRegularExpression pattern(QStringLiteral(R"(^(?:[A-Za-z]:/|//[^/]+/[^/]+(?:/|$)))"));
    return pattern.matchView(path).hasMatch();
}

QString cleanPortablePath(const QString &path)
{
    auto cleaned = QDir::cleanPath(path);
    if (path.startsWith(u"//") && windowsAbsolute(path) && !cleaned.startsWith(u"//"))
        cleaned.prepend(u'/');
    if (path.size() == 3 && path.at(1) == u':' && path.endsWith(u'/') && cleaned.size() == 2)
        cleaned.append(u'/');
    return cleaned;
}

QString mappedPath(QString path, const QList<PathAlias> &aliases)
{
#ifndef Q_OS_WIN
    if (!aliases.isEmpty()) {
        auto normalized = path;
        normalized.replace(u'\\', u'/');
        if (windowsAbsolute(normalized))
            path = std::move(normalized);
    }
#else
    path = QDir::fromNativeSeparators(path);
#endif
    qsizetype longest = 0;
    QString replacement;
    const auto normalized = cleanPortablePath(path);
    for (const auto &alias : aliases) {
#ifdef Q_OS_WIN
        const auto &source = alias.ubuntuRoot;
        const auto &destination = alias.windowsRoot;
        constexpr auto sensitivity = Qt::CaseSensitive;
#else
        const auto &source = alias.windowsRoot;
        const auto &destination = alias.ubuntuRoot;
        constexpr auto sensitivity = Qt::CaseInsensitive;
#endif
        if (source.size() <= longest || !normalized.startsWith(source, sensitivity))
            continue;
        const bool root = normalized.size() == source.size();
        const bool trailingSlash = source.endsWith(u'/');
        if (root || trailingSlash || normalized.at(source.size()) == u'/') {
            longest = source.size();
            if (root) {
                replacement = destination;
            } else {
                const auto relative = normalized.mid(longest + (trailingSlash ? 0 : 1));
                replacement = QDir(destination).filePath(relative);
            }
        }
    }
    return longest ? cleanPortablePath(replacement) : normalized;
}

bool conflictingAlias(const PathAlias &alias, const PathAlias &saved)
{
    return alias.name.compare(saved.name, Qt::CaseInsensitive) == 0
        || alias.windowsRoot.compare(saved.windowsRoot, Qt::CaseInsensitive) == 0 || alias.ubuntuRoot == saved.ubuntuRoot;
}

QString absolutePath(const QJsonValue &value, const QList<PathAlias> &aliases = {}, const QString &fallback = {})
{
    const auto path = mappedPath(value.toString(), aliases);
    if (path.contains(QChar::Null))
        return fallback;
#ifdef Q_OS_WIN
    return windowsAbsolute(path) ? path : fallback;
#else
    return QDir::isAbsolutePath(path) && !windowsAbsolute(path) && !path.startsWith(u':') ? path : fallback;
#endif
}

constexpr std::array densityNames{"compact", "standard", "comfortable"};
constexpr std::array languageNames{"system", "zh-Hans", "zh-Hant", "ja", "ko"};
constexpr std::array encodingNames{"auto", "gbk", "shift-jis", "latin-1"};
constexpr std::array modeNames{"play_one", "sequential", "repeat_list", "shuffle"};
constexpr std::array visualizationNames{"waveform", "frequency_spectrum", "musical_spectrum"};
constexpr std::array waveformSnapNames{"off", "zero_crossing", "transient"};
constexpr std::array monitorDimNames{"-12", "-20"};
constexpr std::array recordingFormatNames{"wav", "flac"};
constexpr std::array folderScanNames{"detail", "cache", "bullet"};
constexpr std::array motionNames{"system", "reduced", "full"};
constexpr std::array audioBackendNames{"auto", "qt", "pipewire", "alsa", "jack", "wasapi_shared", "wasapi_exclusive", "directsound", "asio"};
constexpr std::array metadataFormatNames{"text", "tsv", "csv", "json", "markdown", "summary", "paths", "names", "template"};

template <typename Enum, std::size_t count>
Enum readChoice(const QJsonValue &value, const std::array<const char *, count> &names, Enum fallback)
{
    const auto name = value.toString();
    for (std::size_t index = 0; index < count; ++index) {
        if (name == QLatin1StringView(names[index]))
            return static_cast<Enum>(index);
    }
    return fallback;
}

template <typename Enum, std::size_t count>
QString writeChoice(Enum value, const std::array<const char *, count> &names)
{
    return QString::fromLatin1(names.at(static_cast<std::size_t>(value)));
}

std::optional<AudioBackend> readBackend(const QString &name)
{
    for (std::size_t index = 0; index < audioBackendNames.size(); ++index) {
        if (name == QLatin1StringView(audioBackendNames[index]))
            return static_cast<AudioBackend>(index);
    }
    return std::nullopt;
}

// Device names differ in kind between backends: an endpoint path, a node name,
// a PCM name, a port name, or a driver key. The profile only bounds the text.
constexpr qsizetype maxDeviceNameLength = 1024;

AudioOutputSettings readAudioOutput(const QJsonObject &object)
{
    AudioOutputSettings result;
    result.backend = readChoice(object.value(QStringLiteral("audio_backend")), audioBackendNames,
                                AudioBackend::Automatic);
    const auto devices = object.value(QStringLiteral("audio_devices")).toObject();
    for (auto entry = devices.begin(); entry != devices.end(); ++entry) {
        const auto backend = readBackend(entry.key());
        const auto name = entry.value().toString();
        if (!backend || *backend == AudioBackend::Automatic || name.size() > maxDeviceNameLength
            || name.contains(QChar::Null))
            continue;
        result.setDevice(*backend, name);
    }
    // Older profiles kept one name per backend. Fold those into the shared map
    // so an upgrade keeps the PCM or driver the reader had chosen.
    if (result.device(AudioBackend::Alsa).isEmpty()) {
        const auto pcm = object.value(QStringLiteral("alsa_pcm")).toString().trimmed();
        if (pcm.size() <= 512 && !pcm.contains(QChar::Null))
            result.setDevice(AudioBackend::Alsa, pcm);
    }
    if (result.device(AudioBackend::Asio).isEmpty()) {
        const auto driver = object.value(QStringLiteral("asio_driver")).toString();
        if (driver.size() <= 255 && !driver.contains(QChar::Null))
            result.setDevice(AudioBackend::Asio, driver);
    }
    return result;
}

QJsonObject writeAudioDevices(const AudioOutputSettings &settings)
{
    QJsonObject devices;
    for (auto entry = settings.devices.cbegin(); entry != settings.devices.cend(); ++entry) {
        if (!entry.value().isEmpty() && entry.key() != AudioBackend::Automatic)
            devices.insert(writeChoice(entry.key(), audioBackendNames), entry.value());
    }
    return devices;
}

} // namespace

QString mapPortablePath(const QString &path, const QList<PathAlias> &aliases)
{
    return mappedPath(path, aliases);
}

bool validPathAlias(const PathAlias &alias)
{
    const auto &ubuntu = alias.ubuntuRoot;
    const auto &windows = alias.windowsRoot;
    return !alias.name.isEmpty() && alias.name.size() <= 100 && ubuntu.size() <= 4096 && windows.size() <= 4096
        && ubuntu.startsWith(u'/') && !ubuntu.startsWith(u"//") && windowsAbsolute(windows)
        && !windows.contains(u'\\') && !windows.contains(QChar::Null) && !ubuntu.contains(QChar::Null)
        && QDir::cleanPath(ubuntu) == ubuntu && cleanPortablePath(windows) == windows;
}

Profile::Profile(const QString &directory)
    : usesSystemPaths_(directory.isEmpty())
{
    if (!directory.isEmpty()) {
        configDirectory_ = QDir(directory).absolutePath();
        cacheDirectory_ = QDir(configDirectory_).filePath(QStringLiteral("cache"));
        return;
    }

#ifdef Q_OS_WIN
    configDirectory_ = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    cacheDirectory_ = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
#else
    configDirectory_ = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
        + QStringLiteral("/somium");
    cacheDirectory_ = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation)
        + QStringLiteral("/somium");
#endif
}

Session Profile::loadSession(const QList<PathAlias> &aliases) const
{
    const auto object = readDocument(QDir(cacheDirectory_).filePath(QStringLiteral("session.json")));
    Session session;
    session.directory = absolutePath(object.value(QStringLiteral("directory")), aliases, QDir::homePath());
    session.selectedPath = absolutePath(object.value(QStringLiteral("selected")), aliases);
    session.playbackPath = absolutePath(object.value(QStringLiteral("playback_path")), aliases);
    session.playbackPosition = qMax<qint64>(0, object.value(QStringLiteral("playback_position_ms")).toInteger());
    session.waveformChannels = int(qBound<qint64>(0, object.value(QStringLiteral("waveform_channels")).toInteger(), qint64(64)));
    session.geometry = QByteArray::fromBase64(object.value(QStringLiteral("geometry")).toString().toLatin1());
    session.layout = QByteArray::fromBase64(object.value(QStringLiteral("layout")).toString().toLatin1());
    session.browserState = QByteArray::fromBase64(object.value(QStringLiteral("browser")).toString().toLatin1());
    if (session.layout.size() > maxLayoutBytes || session.browserState.size() > maxLayoutBytes) {
        session.layout.clear();
        session.browserState.clear();
    }
    session.recursive = object.value(QStringLiteral("recursive")).toBool();
    for (const auto &value : object.value(QStringLiteral("recent_folders")).toArray()) {
        if (session.recentFolders.size() == maxRecentFolders)
            break;
        const auto path = absolutePath(value.toString(), aliases);
        if (!path.isEmpty() && !session.recentFolders.contains(path))
            session.recentFolders.append(path);
    }
    const auto rows = object.value(QStringLiteral("rows")).toArray();
    for (const auto &value : rows) {
        if (session.cachedRows.size() == maxStoredRows)
            break;
        const auto row = value.toObject();
        const auto path = absolutePath(row.value(QStringLiteral("path")), aliases);
        if (!path.isEmpty()) {
            session.cachedRows.append({
                path,
                row.value(QStringLiteral("size")).toInteger(),
                row.value(QStringLiteral("modified_ms")).toInteger(),
            });
        }
    }
    return session;
}

bool Profile::saveSession(const Session &session) const
{
    QJsonArray rows;
    const auto addRow = [&rows](const AudioFile &file) {
        rows.append(QJsonObject{
            {QStringLiteral("path"), file.path},
            {QStringLiteral("size"), file.size},
            {QStringLiteral("modified_ms"), file.modifiedMs},
        });
    };
    bool selectionStored = session.selectedPath.isEmpty();
    for (qsizetype index = 0; index < qMin(maxStoredRows, session.cachedRows.size()); ++index) {
        const auto &file = session.cachedRows.at(index);
        addRow(file);
        selectionStored = selectionStored || file.path == session.selectedPath;
    }
    if (!selectionStored) {
        for (auto index = maxStoredRows; index < session.cachedRows.size(); ++index) {
            const auto &file = session.cachedRows.at(index);
            if (file.path == session.selectedPath) {
                rows.removeLast();
                addRow(file);
                break;
            }
        }
    }

    return writeDocument(QDir(cacheDirectory_).filePath(QStringLiteral("session.json")), {
        {QStringLiteral("directory"), session.directory},
        {QStringLiteral("selected"), session.selectedPath},
        {QStringLiteral("playback_path"), session.playbackPath},
        {QStringLiteral("playback_position_ms"), session.playbackPosition},
        {QStringLiteral("waveform_channels"), session.waveformChannels},
        {QStringLiteral("geometry"), QString::fromLatin1(session.geometry.toBase64())},
        {QStringLiteral("layout"), QString::fromLatin1(session.layout.toBase64())},
        {QStringLiteral("browser"), QString::fromLatin1(session.browserState.toBase64())},
        {QStringLiteral("recursive"), session.recursive},
        {QStringLiteral("recent_folders"),
         QJsonArray::fromStringList(session.recentFolders.mid(0, maxRecentFolders))},
        {QStringLiteral("rows"), rows},
    });
}

Preferences Profile::loadPreferences() const
{
    const auto object = readDocument(QDir(configDirectory_).filePath(QStringLiteral("preferences.json")));
    Preferences preferences;
    for (const auto &item : object.value(QStringLiteral("path_aliases")).toArray()) {
        const auto record = item.toObject();
        const PathAlias alias{record.value(QStringLiteral("name")).toString(),
            record.value(QStringLiteral("windows")).toString(), record.value(QStringLiteral("ubuntu")).toString()};
        if (preferences.pathAliases.size() == 128)
            break;
        if (validPathAlias(alias) && std::none_of(preferences.pathAliases.cbegin(), preferences.pathAliases.cend(),
                [&alias](const PathAlias &saved) { return conflictingAlias(alias, saved); }))
            preferences.pathAliases.append(alias);
    }
    const auto &aliases = preferences.pathAliases;
    preferences.keepInTray = object.value(QStringLiteral("keep_in_tray")).toBool(true);
    preferences.trayHintShown = object.value(QStringLiteral("tray_hint_shown")).toBool(false);
    preferences.escapeHides = object.value(QStringLiteral("escape_hides")).toBool(false);
    preferences.themeId = object.value(QStringLiteral("theme")).toString(QStringLiteral("system"));
    preferences.borderlessWindow = object.value(QStringLiteral("borderless_window")).toBool();
    const auto shortcuts = object.value(QStringLiteral("shortcuts")).toObject();
    for (auto entry = shortcuts.begin(); entry != shortcuts.end(); ++entry) {
        if (entry.key().size() <= 64 && entry.value().isString() && entry.value().toString().size() <= 64)
            preferences.shortcuts.insert(entry.key(), entry.value().toString());
    }
    const auto recallShortcut = object.value(QStringLiteral("recall_shortcut")).toString();
    if (recallShortcut.size() <= 64)
        preferences.recallShortcut = recallShortcut;
    preferences.doubleClickAuditions = object.value(QStringLiteral("double_click_auditions")).toBool();
    preferences.keepPlaybackPosition = object.value(QStringLiteral("keep_playback_position")).toBool();
    preferences.midiSoundFont = absolutePath(object.value(QStringLiteral("midi_soundfont")), aliases);
    preferences.audioOutput = readAudioOutput(object);
    preferences.separateWaveformChannels = object.value(QStringLiteral("separate_waveform_channels")).toBool(true);
    preferences.foldersSidebarVisible = object.value(QStringLiteral("folders_sidebar_visible")).toBool(true);
    preferences.loudnessPanelVisible = object.value(QStringLiteral("loudness_panel_visible")).toBool(false);
    preferences.pitchPanelVisible = object.value(QStringLiteral("pitch_panel_visible")).toBool(false);
    preferences.waveformLaneHeight =
        qBound(28, object.value(QStringLiteral("waveform_lane_height")).toInt(47), 160);
    preferences.visualization = readChoice(object.value(QStringLiteral("visualization")), visualizationNames,
                                            Visualization::Waveform);
    preferences.waveformSnap = readChoice(object.value(QStringLiteral("waveform_snap")), waveformSnapNames,
                                          WaveformSnap::Off);
    preferences.clipPreset = readClipPreset(object.value(QStringLiteral("clip_preset")).toObject());
    for (const auto &item : object.value(QStringLiteral("batch_targets")).toArray()) {
        auto record = item.toObject();
        const auto directoryKey = QStringLiteral("directory");
        record.insert(directoryKey, absolutePath(record.value(directoryKey), aliases));
        auto target = readBatchTarget(record);
        if (!target.name.isEmpty() && !target.directory.isEmpty())
            preferences.batchTargets.append(std::move(target));
    }
    preferences.loopPlayback = object.value(QStringLiteral("loop_playback")).toBool();
    preferences.volumeDb = qBound(-60, object.value(QStringLiteral("volume_db")).toInt(), 12);
    preferences.monitorDim = readChoice(object.value(QStringLiteral("monitor_dim_db")), monitorDimNames,
                                        MonitorDim::Minus12);
    preferences.recordingDirectory = absolutePath(object.value(QStringLiteral("recording_folder")), aliases);
    preferences.recordingFormat = readChoice(object.value(QStringLiteral("recording_format")), recordingFormatNames,
                                              RecordingFormat::Wave);
    preferences.playbackMode = readChoice(object.value(QStringLiteral("playback_mode")), modeNames, PlaybackMode::PlayOne);
    preferences.motion = readChoice(object.value(QStringLiteral("motion")), motionNames, MotionSetting::System);
    const auto language = object.value(QStringLiteral("language")).toString(QStringLiteral("system"));
    // Every name other than "system" and "en" matches a translations/somium_<name>.ts
    // that ships with the build; "zh_TW" is still accepted so older profiles keep it.
    if (language == u"system" || language == u"en" || language == u"zh_CN" || language == u"zh_TW" || language == u"ja"
        || language == u"de" || language == u"es" || language == u"fr" || language == u"ru")
        preferences.language = language;
    preferences.dimNonmatches = object.value(QStringLiteral("dim_nonmatches")).toBool(false);
    preferences.metadataExportHeaders = object.value(QStringLiteral("metadata_export_headers")).toBool(true);
    const auto copyFormat = readChoice(object.value(QStringLiteral("metadata_copy_format")), metadataFormatNames,
                                      MetadataFormat::Tsv);
    if (isBatchMetadataFormat(copyFormat))
        preferences.metadataCopyFormat = copyFormat;
    QSet<QString> presetNames;
    for (const auto &item : object.value(QStringLiteral("metadata_export_presets")).toArray()) {
        if (preferences.metadataExportPresets.size() >= 100)
            break;
        const auto record = item.toObject();
        MetadataExportPreset preset;
        preset.name = record.value(QStringLiteral("name")).toString().trimmed();
        if (preset.name.isEmpty() || preset.name.size() > 100 || presetNames.contains(preset.name.toCaseFolded()))
            continue;
        preset.format = readChoice(record.value(QStringLiteral("format")), metadataFormatNames, MetadataFormat::Text);
        if (preset.format == MetadataFormat::Template) {
            preset.pattern = record.value(QStringLiteral("pattern")).toString();
            if (preset.pattern.trimmed().isEmpty() || preset.pattern.size() > 8192)
                continue;
        } else if (isBatchMetadataFormat(preset.format)) {
            const auto fields = record.value(QStringLiteral("fields")).toArray();
            if (fields.size() > 64)
                continue;
            for (const auto &field : fields) {
                const auto key = field.toString().trimmed();
                if (!key.isEmpty() && key.size() <= 100 && !preset.fields.contains(key))
                    preset.fields.append(key);
            }
        } else {
            continue;
        }
        presetNames.insert(preset.name.toCaseFolded());
        if (preset.name == object.value(QStringLiteral("metadata_copy_preset")).toString())
            preferences.metadataCopyPreset = preset.name;
        preferences.metadataExportPresets.append(std::move(preset));
    }
    preferences.folderScanMode = readChoice(object.value(QStringLiteral("folder_scan_mode")), folderScanNames,
                                            FolderScanMode::Detail);
    preferences.throttleScans = object.value(QStringLiteral("throttle_scans")).toBool();
    preferences.indexAcoustics = object.value(QStringLiteral("index_acoustics")).toBool();
    const auto columns = object.value(QStringLiteral("file_columns")).toString().toLatin1();
    if (columns.size() <= 16384)
        preferences.fileColumns = QByteArray::fromBase64(columns);
    for (const auto &item : object.value(QStringLiteral("index_roots")).toArray()) {
        const auto root = absolutePath(item, aliases);
        if (!root.isEmpty() && !preferences.indexRoots.contains(root))
            preferences.indexRoots.append(root);
    }
    const auto locations = object.value(QStringLiteral("index_volume_locations")).toObject();
    for (auto entry = locations.constBegin(); entry != locations.constEnd(); ++entry) {
        const auto root = absolutePath(entry.key(), aliases);
        const auto record = entry.value().toObject();
        const VolumeLocation location{record.value(QStringLiteral("volume")).toString(),
                                      record.value(QStringLiteral("relative")).toString()};
#ifdef Q_OS_WIN
        const bool local = location.identity.startsWith(u"win:");
#else
        const bool local = location.identity.startsWith(u"linux:");
#endif
        if (local && root == absolutePath(entry.key()) && validVolumeLocation(location) && preferences.indexRoots.contains(root))
            preferences.indexVolumeLocations.insert(root, location);
    }
    for (const auto &item : object.value(QStringLiteral("favorite_folders")).toArray()) {
        const auto path = absolutePath(item, aliases);
        if (!path.isEmpty() && !preferences.favoriteFolders.contains(path))
            preferences.favoriteFolders.append(path);
    }
    for (const auto &item : object.value(QStringLiteral("saved_searches")).toArray()) {
        const auto record = item.toObject();
        const auto name = record.value(QStringLiteral("name")).toString();
        const auto query = record.value(QStringLiteral("query")).toString();
        if (name.isEmpty() || name.size() > 200 || query.size() > 8192 || preferences.savedSearches.size() >= 500)
            continue;
        SavedSearch search{name, query, {}, record.value(QStringLiteral("global")).toBool(),
            record.value(QStringLiteral("sort_column")).toInt(-1), record.value(QStringLiteral("descending")).toBool()};
        for (const auto &facet : record.value(QStringLiteral("facets")).toArray()) {
            if (facet.isString() && facet.toString().size() < 200 && search.facets.size() < 16)
                search.facets.append(facet.toString());
        }
        preferences.savedSearches.append(std::move(search));
    }
    preferences.tagEncoding = readChoice(object.value(QStringLiteral("tag_encoding")), encodingNames,
                                         TagEncoding::Automatic);

    const auto fonts = object.value(QStringLiteral("typography")).toObject();
    auto &typography = preferences.typography;
    typography.family = fonts.value(QStringLiteral("family")).toString().trimmed();
    typography.numericFamily = fonts.value(QStringLiteral("numeric_family")).toString().trimmed();
    for (const auto &entry : fonts.value(QStringLiteral("fallback")).toArray()) {
        const auto family = entry.toString().trimmed();
        if (!family.isEmpty() && !typography.fallbackFamilies.contains(family, Qt::CaseInsensitive))
            typography.fallbackFamilies.append(family);
    }
    const auto size = fonts.value(QStringLiteral("size_pt")).toDouble();
    if (size >= 6 && size <= 64)
        typography.pointSize = std::round(size * 2) / 2;
    const auto weight = fonts.value(QStringLiteral("weight")).toInt();
    if (weight >= 100 && weight <= 900)
        typography.weight = weight;
    typography.density = readChoice(fonts.value(QStringLiteral("density")), densityNames, Density::Standard);
    typography.cjkLanguage = readChoice(fonts.value(QStringLiteral("cjk_language")), languageNames,
                                        CjkLanguage::System);

    const auto directories = object.value(QStringLiteral("folder_encodings")).toObject();
    for (auto entry = directories.begin(); entry != directories.end(); ++entry) {
        const auto path = absolutePath(entry.key(), aliases);
        if (!path.isEmpty()) {
            const auto encoding = readChoice(entry.value(), encodingNames, TagEncoding::Automatic);
            preferences.folderEncodings.insert(path, encoding);
        }
    }
    return preferences;
}

bool Profile::savePreferences(const Preferences &preferences) const
{
    const auto &typography = preferences.typography;
    QJsonObject directories;
    for (auto entry = preferences.folderEncodings.cbegin(); entry != preferences.folderEncodings.cend(); ++entry)
        directories.insert(entry.key(), writeChoice(entry.value(), encodingNames));
    QJsonArray searches;
    for (const auto &search : preferences.savedSearches) {
        searches.append(QJsonObject{
            {QStringLiteral("name"), search.name},
            {QStringLiteral("query"), search.query},
            {QStringLiteral("facets"), QJsonArray::fromStringList(search.facets)},
            {QStringLiteral("global"), search.global},
            {QStringLiteral("sort_column"), search.sortColumn},
            {QStringLiteral("descending"), search.descending},
        });
    }

    QJsonArray batchTargets;
    for (const auto &target : preferences.batchTargets)
        batchTargets.append(writeBatchTarget(target));
    QJsonArray metadataPresets;
    for (const auto &preset : preferences.metadataExportPresets) {
        metadataPresets.append(QJsonObject{
            {QStringLiteral("name"), preset.name},
            {QStringLiteral("format"), writeChoice(preset.format, metadataFormatNames)},
            {QStringLiteral("fields"), QJsonArray::fromStringList(preset.fields)},
            {QStringLiteral("pattern"), preset.pattern},
        });
    }
    QJsonObject shortcuts;
    for (auto entry = preferences.shortcuts.cbegin(); entry != preferences.shortcuts.cend(); ++entry)
        shortcuts.insert(entry.key(), entry.value());
    QJsonArray aliases;
    for (const auto &alias : preferences.pathAliases) {
        aliases.append(QJsonObject{
            {QStringLiteral("name"), alias.name},
            {QStringLiteral("windows"), alias.windowsRoot},
            {QStringLiteral("ubuntu"), alias.ubuntuRoot},
        });
    }
    QJsonObject volumeLocations;
    for (auto entry = preferences.indexVolumeLocations.cbegin(); entry != preferences.indexVolumeLocations.cend(); ++entry) {
        volumeLocations.insert(entry.key(), QJsonObject{{QStringLiteral("volume"), entry->identity},
                                                       {QStringLiteral("relative"), entry->relativePath}});
    }
    return writeDocument(QDir(configDirectory_).filePath(QStringLiteral("preferences.json")), {
        {QStringLiteral("keep_in_tray"), preferences.keepInTray},
        {QStringLiteral("tray_hint_shown"), preferences.trayHintShown},
        {QStringLiteral("escape_hides"), preferences.escapeHides},
        {QStringLiteral("theme"), preferences.themeId},
        {QStringLiteral("borderless_window"), preferences.borderlessWindow},
        {QStringLiteral("shortcuts"), shortcuts},
        {QStringLiteral("recall_shortcut"), preferences.recallShortcut},
        {QStringLiteral("double_click_auditions"), preferences.doubleClickAuditions},
        {QStringLiteral("keep_playback_position"), preferences.keepPlaybackPosition},
        {QStringLiteral("midi_soundfont"), preferences.midiSoundFont},
        {QStringLiteral("audio_backend"), writeChoice(preferences.audioOutput.backend, audioBackendNames)},
        {QStringLiteral("audio_devices"), writeAudioDevices(preferences.audioOutput)},
        {QStringLiteral("dim_nonmatches"), preferences.dimNonmatches},
        {QStringLiteral("metadata_export_headers"), preferences.metadataExportHeaders},
        {QStringLiteral("metadata_copy_format"), writeChoice(preferences.metadataCopyFormat, metadataFormatNames)},
        {QStringLiteral("metadata_copy_preset"), preferences.metadataCopyPreset},
        {QStringLiteral("metadata_export_presets"), metadataPresets},
        {QStringLiteral("folder_scan_mode"), writeChoice(preferences.folderScanMode, folderScanNames)},
        {QStringLiteral("throttle_scans"), preferences.throttleScans},
        {QStringLiteral("file_columns"), QString::fromLatin1(preferences.fileColumns.toBase64())},
        {QStringLiteral("index_roots"), QJsonArray::fromStringList(preferences.indexRoots)},
        {QStringLiteral("index_volume_locations"), volumeLocations},
        {QStringLiteral("favorite_folders"), QJsonArray::fromStringList(preferences.favoriteFolders)},
        {QStringLiteral("path_aliases"), aliases},
        {QStringLiteral("index_acoustics"), preferences.indexAcoustics},
        {QStringLiteral("saved_searches"), searches},
        {QStringLiteral("separate_waveform_channels"), preferences.separateWaveformChannels},
        {QStringLiteral("folders_sidebar_visible"), preferences.foldersSidebarVisible},
        {QStringLiteral("loudness_panel_visible"), preferences.loudnessPanelVisible},
        {QStringLiteral("pitch_panel_visible"), preferences.pitchPanelVisible},
        {QStringLiteral("waveform_lane_height"), preferences.waveformLaneHeight},
        {QStringLiteral("visualization"), writeChoice(preferences.visualization, visualizationNames)},
        {QStringLiteral("waveform_snap"), writeChoice(preferences.waveformSnap, waveformSnapNames)},
        {QStringLiteral("clip_preset"), writeClipPreset(preferences.clipPreset)},
        {QStringLiteral("batch_targets"), batchTargets},
        {QStringLiteral("loop_playback"), preferences.loopPlayback},
        {QStringLiteral("volume_db"), preferences.volumeDb},
        {QStringLiteral("monitor_dim_db"), writeChoice(preferences.monitorDim, monitorDimNames)},
        {QStringLiteral("recording_folder"), preferences.recordingDirectory},
        {QStringLiteral("recording_format"), writeChoice(preferences.recordingFormat, recordingFormatNames)},
        {QStringLiteral("playback_mode"), writeChoice(preferences.playbackMode, modeNames)},
        {QStringLiteral("motion"), writeChoice(preferences.motion, motionNames)},
        {QStringLiteral("language"), preferences.language},
        {QStringLiteral("tag_encoding"), writeChoice(preferences.tagEncoding, encodingNames)},
        {QStringLiteral("folder_encodings"), directories},
        {QStringLiteral("typography"), QJsonObject{
             {QStringLiteral("family"), typography.family},
             {QStringLiteral("numeric_family"), typography.numericFamily},
             {QStringLiteral("fallback"), QJsonArray::fromStringList(typography.fallbackFamilies)},
             {QStringLiteral("size_pt"), typography.pointSize},
             {QStringLiteral("weight"), typography.weight},
             {QStringLiteral("density"), writeChoice(typography.density, densityNames)},
             {QStringLiteral("cjk_language"), writeChoice(typography.cjkLanguage, languageNames)},
         }},
    });
}

QString Profile::identity() const
{
    return configDirectory_;
}

QString Profile::cacheDirectory() const
{
    return cacheDirectory_;
}

QString Profile::waveformCache() const
{
    return QDir(cacheDirectory_).filePath(QStringLiteral("waveforms"));
}

QString Profile::libraryIndex() const
{
    return QDir(cacheDirectory_).filePath(QStringLiteral("library-v1.sqlite"));
}

QString Profile::folderCache() const
{
    return QDir(cacheDirectory_).filePath(QStringLiteral("folders-v1.sqlite"));
}

QString Profile::batchJournal() const
{
    return QDir(configDirectory_).filePath(QStringLiteral("batch-jobs"));
}

QString Profile::metadataJournal() const
{
    return QDir(configDirectory_).filePath(QStringLiteral("metadata-write.json"));
}

QString Profile::userTagDatabase() const
{
    return QDir(configDirectory_).filePath(QStringLiteral("user-tags.sqlite"));
}

QString Profile::themeDirectory() const
{
    return QDir(configDirectory_).filePath(QStringLiteral("themes"));
}

bool Profile::usesSystemPaths() const
{
    return usesSystemPaths_;
}

} // namespace somium
