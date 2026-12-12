#include "storage/profile.h"
#include "ui/typography.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QTemporaryDir>
#include <QTextLayout>

#include <algorithm>
#include <cmath>

namespace {

bool exerciseProfile(const QString &fixtureFamily)
{
    using namespace somium;
    const QTemporaryDir root;
    if (!root.isValid())
        return false;
    const Profile profile(root.path());
    Preferences settings;
    settings.keepInTray = false;
    settings.escapeHides = true;
    settings.shortcuts = {{QStringLiteral("rename"), QStringLiteral("Ctrl+R")}, {QStringLiteral("refresh"), QString{}}};
    settings.recallShortcut = QStringLiteral("Ctrl+Alt+K");
    settings.indexRoots = {QDir::cleanPath(root.path())};
#ifdef Q_OS_WIN
    settings.indexVolumeLocations.insert(settings.indexRoots.first(), {QStringLiteral("win:fixture"), QStringLiteral("Sounds")});
#else
    settings.indexVolumeLocations.insert(settings.indexRoots.first(), {QStringLiteral("linux:fixture"), QStringLiteral("Sounds")});
#endif
    auto &fonts = settings.typography;
    fonts.family = fixtureFamily;
    fonts.numericFamily = QStringLiteral("Example Mono");
    fonts.weight = 600;
    fonts.pointSize = 11.5;
    fonts.density = Density::Compact;
    fonts.cjkLanguage = CjkLanguage::TraditionalChinese;
    fonts.fallbackFamilies = {QStringLiteral("First"), QStringLiteral("Second")};
    settings.tagEncoding = TagEncoding::Latin1;
    settings.folderEncodings.insert(root.path(), TagEncoding::ShiftJis);
    settings.clipPreset = {ClipEncoding::Float32, 96000, ClipChannels::Mono, true};
    if (!profile.savePreferences(settings))
        return false;

    const auto saved = profile.loadPreferences();
    const auto &savedFonts = saved.typography;
    return !saved.keepInTray && saved.escapeHides && fonts.family == savedFonts.family
        && saved.shortcuts == settings.shortcuts && saved.recallShortcut == settings.recallShortcut
        && saved.indexVolumeLocations == settings.indexVolumeLocations
        && fonts.numericFamily == savedFonts.numericFamily && fonts.weight == savedFonts.weight
        && fonts.pointSize == savedFonts.pointSize && fonts.density == savedFonts.density
        && fonts.cjkLanguage == savedFonts.cjkLanguage && fonts.fallbackFamilies == savedFonts.fallbackFamilies
        && settings.tagEncoding == saved.tagEncoding && settings.folderEncodings == saved.folderEncodings
        && saved.clipPreset == settings.clipPreset;
}

bool exercisePathAliases()
{
    using namespace somium;
    const QTemporaryDir root;
    if (!root.isValid())
        return false;
    const Profile profile(root.path());
    const QList<PathAlias> aliases{
        {QStringLiteral("Library"), QStringLiteral("D:/Sounds"), QStringLiteral("/media/Sounds")},
        {QStringLiteral("Foley"), QStringLiteral("D:/Sounds/Foley"), QStringLiteral("/media/Sounds/Foley")},
        {QStringLiteral("Recordings"), QStringLiteral("//nas/sounds"), QStringLiteral("/media/Shared")},
    };
    if (!validPathAlias({QStringLiteral("Drive"), QStringLiteral("D:/"), QStringLiteral("/")})
        || !std::all_of(aliases.cbegin(), aliases.cend(), validPathAlias))
        return false;
#ifdef Q_OS_WIN
    const QStringList source{QStringLiteral("/media/Sounds"), QStringLiteral("/media/Sounds/Foley/金属.wav"),
        QStringLiteral("/media/SoundsExtra"), QStringLiteral("/media/Shared/Recordings"), QStringLiteral("/media/Sounds/drums")};
    const QStringList local{QStringLiteral("D:/Sounds"), QStringLiteral("D:/Sounds/Foley/金属.wav"),
        QStringLiteral("//nas/sounds/Recordings"), QStringLiteral("D:/Sounds/drums")};
#else
    const QStringList source{QStringLiteral("d:\\Sounds"), QStringLiteral("D:/Sounds/Foley/金属.wav"),
        QStringLiteral("D:/SoundsExtra"), QStringLiteral("//nas/sounds/Recordings"), QStringLiteral("D:/Sounds/drums")};
    const QStringList local{QStringLiteral("/media/Sounds"), QStringLiteral("/media/Sounds/Foley/金属.wav"),
        QStringLiteral("/media/Shared/Recordings"), QStringLiteral("/media/Sounds/drums")};
#endif
    Preferences preferences;
    preferences.pathAliases = aliases;
    preferences.indexRoots = {source.at(0), source.at(2), source.at(3)};
    preferences.favoriteFolders = {source.at(4)};
    preferences.folderEncodings.insert(source.at(4), TagEncoding::Gbk);
    preferences.recordingDirectory = source.at(3);
    preferences.batchTargets.append({QStringLiteral("Copy"), source.at(3)});
    preferences.foldersSidebarVisible = false;
    preferences.loudnessPanelVisible = true;
    preferences.pitchPanelVisible = true;
    if (!profile.savePreferences(preferences))
        return false;
    const auto saved = profile.loadPreferences();
    if (saved.pathAliases != aliases || saved.indexRoots != QStringList{local.at(0), local.at(2)}
        || saved.favoriteFolders != QStringList{local.at(3)} || saved.folderEncodings.value(local.at(3)) != TagEncoding::Gbk
        || saved.recordingDirectory != local.at(2) || saved.batchTargets.size() != 1
        || saved.batchTargets.first().directory != local.at(2) || saved.foldersSidebarVisible
        || !saved.loudnessPanelVisible || !saved.pitchPanelVisible)
        return false;

    Session session;
    session.directory = source.at(0);
    session.selectedPath = source.at(1);
    session.playbackPath = source.at(1);
    session.layout = QByteArrayLiteral("dock-layout-state");
    session.browserState = QByteArrayLiteral("splitter-state");
    session.cachedRows.append({source.at(1), 100, 10});
    if (!profile.saveSession(session))
        return false;
    const auto savedSession = profile.loadSession(aliases);
    return savedSession.directory == local.at(0) && savedSession.selectedPath == local.at(1)
        && savedSession.playbackPath == local.at(1) && savedSession.cachedRows.size() == 1
        && savedSession.cachedRows.first().path == local.at(1)
        && savedSession.layout == session.layout && savedSession.browserState == session.browserState;
}

bool exerciseDamagedProfile()
{
    using namespace somium;
    const QTemporaryDir root;
    if (!root.isValid())
        return false;
    const Profile profile(root.path());
    const auto path = QDir(root.path()).filePath(QStringLiteral("preferences.json"));
    const auto backup = path + QStringLiteral(".bak");
    const QByteArray damaged("{\"theme\": \"light\", ");
    {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(damaged) != damaged.size())
            return false;
    }
    // A truncated document falls back to the defaults, but the text it held
    // must survive beside the file the next save is about to replace.
    const auto defaults = Preferences{};
    if (profile.loadPreferences().themeId != defaults.themeId || !QFileInfo::exists(backup))
        return false;
    QFile preserved(backup);
    if (!preserved.open(QIODevice::ReadOnly) || preserved.readAll() != damaged)
        return false;
    preserved.close();
    if (!profile.savePreferences(profile.loadPreferences()))
        return false;

    // A document from a newer schema is treated the same way, and an existing
    // backup is kept rather than replaced with the newer one.
    QFile::remove(backup);
    const QByteArray future("{\"version\": 9, \"theme\": \"light\"}");
    {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(future) != future.size())
            return false;
    }
    if (profile.loadPreferences().themeId != defaults.themeId || !QFileInfo::exists(path + QStringLiteral(".bak")))
        return false;
    QFile newer(path + QStringLiteral(".bak"));
    return newer.open(QIODevice::ReadOnly) && newer.readAll() == future;
}

bool exerciseGlyphs(const QString &fixtureFamily)
{
    using namespace somium;
    Typography typography(QApplication::font());
    TypographyPreferences settings;
    settings.family = fixtureFamily;
    settings.pointSize = 12.5;
    settings.fallbackFamilies = {QStringLiteral("First"), QStringLiteral("Second")};
    const QString text = QStringLiteral("A 骨直关刃 カ 한");
    for (int variation = 1; variation <= 4; ++variation) {
        settings.cjkLanguage = static_cast<CjkLanguage>(variation);
        typography.apply(settings);
        const auto fallback = QFontDatabase::applicationFallbackFontFamilies(QChar::Script_Han);
        if (fallback.size() < 2 || fallback.first(2) != settings.fallbackFamilies)
            return false;
        QTextLayout layout(text, typography.uiFont());
        layout.beginLayout();
        layout.createLine();
        layout.endLayout();

        int localized = 0;
        for (const auto &run : typography.glyphRuns(layout)) {
            if (run.rawFont().familyName() != fixtureFamily)
                continue;
            const auto clusters = run.stringIndexes();
            const auto glyphs = run.glyphIndexes();
            for (qsizetype index = 0; index < clusters.size(); ++index) {
                const auto cluster = clusters.at(index);
                if (cluster >= 2 && cluster < 6) {
                    const auto expected = static_cast<quint32>(3 + 5 * (cluster - 2) + variation);
                    if (glyphs.at(index) != expected) {
                        qCritical("Wrong glyph for %s at index %lld: %u instead of %u.",
                                  qPrintable(typography.languageTag()), static_cast<long long>(cluster),
                                  glyphs.at(index), expected);
                        return false;
                    }
                    ++localized;
                }
            }
        }
        if (localized != 4)
            return false;
    }

    const auto &numeric = typography.numericFont();
    QTextLayout digits(QStringLiteral("0123456789"), numeric);
    digits.beginLayout();
    const auto digitLine = digits.createLine();
    digits.endLayout();
    if (!digitLine.isValid())
        return false;

    const auto advance = digitLine.cursorToX(1) - digitLine.cursorToX(0);
    for (int index = 1; index < 10; ++index) {
        if (std::abs(digitLine.cursorToX(index + 1) - digitLine.cursorToX(index) - advance) > 0.02)
            return false;
    }
    if (typography.uiFont().pointSizeF() != settings.pointSize || numeric.featureValue("tnum") != 1
        || numeric.featureValue("zero") != 1 || advance <= 0)
        return false;
    QFont smallFont = typography.uiFont();
    smallFont.setPointSizeF(9.0);
    settings.density = Density::Compact;
    typography.apply(settings);
    if (typography.cellPadding() != 8 || typography.rowHeight(smallFont) < 24)
        return false;
    settings.density = Density::Standard;
    typography.apply(settings);
    if (typography.cellPadding() != 10 || typography.rowHeight(smallFont) < 28)
        return false;
    settings.density = Density::Comfortable;
    typography.apply(settings);
    return typography.cellPadding() == 12 && typography.rowHeight(smallFont) >= 34;
}

} // namespace

int main(int argc, char *argv[])
{
    QApplication application(argc, argv);
    if (application.arguments().size() != 2)
        return 1;
    QFile fixture(application.arguments().at(1));
    if (!fixture.open(QIODevice::ReadOnly))
        return 1;
    const auto fontId = QFontDatabase::addApplicationFontFromData(QByteArray::fromBase64(fixture.readAll()));
    if (fontId < 0)
        return 1;
    const auto family = QFontDatabase::applicationFontFamilies(fontId).value(0);
    if (!exerciseProfile(family)) {
        qCritical("Typography and encoding preferences did not survive a profile round trip.");
        return 1;
    }
    if (!exercisePathAliases()) {
        qCritical("Portable path aliases did not map the saved profile and session.");
        return 1;
    }
    if (!exerciseDamagedProfile()) {
        qCritical("A damaged or newer profile document was replaced without a backup.");
        return 1;
    }
    if (!exerciseGlyphs(family)) {
        qCritical("The CJK locale fixture did not produce four localized glyphs.");
        return 1;
    }
    return 0;
}
