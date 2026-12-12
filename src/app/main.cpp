#include "app/localization.h"
#include "app/log.h"
#include "app/trace.h"
#include "platform/appearance.h"
#include "platform/clipdrops.h"
#include "platform/fileassociation.h"
#include "platform/instance.h"
#include "storage/profile.h"
#include "ui/icons.h"
#include "ui/mainwindow.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QDateTime>
#include <QDir>
#include <QString>
#include <QTemporaryDir>

#include <cstdio>
#include <cstdlib>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {

#ifdef Q_OS_WIN
// The GUI subsystem starts without a console, so `somium --help` from cmd
// printed nothing and a bad argument looked like a silent crash. Attaching to
// the launching console restores stdout and stderr for that case; when there is
// no parent console the call simply fails and nothing changes.
void attachParentConsole()
{
    if (!AttachConsole(ATTACH_PARENT_PROCESS))
        return;
#ifdef _MSC_VER
    FILE *stream = nullptr;
    freopen_s(&stream, "CONOUT$", "w", stdout);
    freopen_s(&stream, "CONOUT$", "w", stderr);
    freopen_s(&stream, "CONIN$", "r", stdin);
#else
    std::freopen("CONOUT$", "w", stdout);
    std::freopen("CONOUT$", "w", stderr);
    std::freopen("CONIN$", "r", stdin);
#endif
}

// Qt's Windows raster engine builds a ClearType subpixel glyph cache while the
// system has ClearType enabled, no matter how the desktop is scaled. At 125%
// and above those one-pixel colour fringes sit between physical pixels, so
// text reads as fringed and ragged, while Windows' own UI uses grayscale at
// the same scales. Qt's FreeType engine rasterises grayscale instead. The
// engine is chosen when the platform plugin starts, so switch before the
// QApplication exists.
//
// The process is still DPI-unaware at this point, so a raw DPI query is
// virtualised to 96. Query it under a temporary per-monitor awareness context
// and restore the previous one; QApplication installs its own later.
int systemDpi()
{
    const auto user32 = GetModuleHandleW(L"user32.dll");
    const auto setContext = reinterpret_cast<DPI_AWARENESS_CONTEXT (WINAPI *)(DPI_AWARENESS_CONTEXT)>(
        GetProcAddress(user32, "SetThreadDpiAwarenessContext"));
    const auto getDpi = reinterpret_cast<UINT (WINAPI *)()>(GetProcAddress(user32, "GetDpiForSystem"));
    if (!setContext || !getDpi)
        return 96;
    const auto previous = setContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const int dpi = int(getDpi());
    setContext(previous);
    return dpi;
}
#endif

} // namespace

int main(int argc, char *argv[])
{
    using namespace somium;

    // Capture before QApplication so startup warnings reach the Diagnostics
    // window even when the process was launched without a terminal.
    installLogCapture();

#ifdef Q_OS_WIN
    attachParentConsole();
#endif
    // Set the taskbar identity before any window exists so shortcuts, pinned
    // buttons and the running window agree on one icon and one grouping key.
    setAppUserModelId();

#ifdef Q_OS_WIN
    // Keep a platform the user or the test harness selected on purpose, and
    // only change rasterisation once the desktop is scaled.
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM") && systemDpi() > 96)
        qputenv("QT_QPA_PLATFORM", "windows:fontengine=freetype");
#endif

    QApplication application(argc, argv);
    // Read the desktop's scheme, contrast and animation wishes while the
    // palette still belongs to the platform, not to a Somium theme.
    captureSystemAppearance(application.palette());
    application.setApplicationName(QStringLiteral("Somium"));
#ifdef SOMIUM_VERSION
    application.setApplicationVersion(QStringLiteral(SOMIUM_VERSION));
#endif
#ifdef Q_OS_LINUX
    // Matches assets/somium.desktop, so Wayland finds the icon, the MIME
    // associations and the GlobalShortcuts portal identity for our windows.
    QGuiApplication::setDesktopFileName(QStringLiteral("somium"));
#endif
    application.setWindowIcon(appIcon());
    // Zero-friction motion budget: disable sluggish desktop menu/combo/tooltip fade animations.
    QApplication::setEffectEnabled(Qt::UI_AnimateMenu, false);
    QApplication::setEffectEnabled(Qt::UI_FadeMenu, false);
    QApplication::setEffectEnabled(Qt::UI_AnimateCombo, false);
    QApplication::setEffectEnabled(Qt::UI_AnimateTooltip, false);
    QApplication::setEffectEnabled(Qt::UI_FadeTooltip, false);

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addVersionOption();
    // Harness switches: they exist for CTest, not for people, so --help keeps
    // them out of the list while they still parse.
    QCommandLineOption smokeTest(QStringLiteral("smoke-test"), QStringLiteral("Verify a seeded cached view and exit."));
    smokeTest.setFlags(QCommandLineOption::HiddenFromHelp);
    const QCommandLineOption toggle(QStringLiteral("toggle"), QStringLiteral("Toggle the running window."));
    const QCommandLineOption startInTray(QStringLiteral("start-in-tray"), QStringLiteral("Start minimized to the tray when available."));
    const QCommandLineOption profileDir(QStringLiteral("profile-dir"), QStringLiteral("Use an isolated profile directory."), QStringLiteral("directory"));
    const QCommandLineOption portable(QStringLiteral("portable"), QStringLiteral("Use the SomiumData directory beside the executable."));
    QCommandLineOption timingFile(QStringLiteral("timing-file"), QStringLiteral("Append JSON timing events to a file."), QStringLiteral("file"));
    timingFile.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption exitAfterStartup(QStringLiteral("exit-after-startup"), QStringLiteral("Exit after showing the initial cached view in an isolated profile."));
    exitAfterStartup.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOptions({smokeTest, toggle, startInTray, profileDir, portable, timingFile, exitAfterStartup});
    parser.addPositionalArgument(QStringLiteral("files"), QStringLiteral("Audio files to open."), QStringLiteral("[files…]"));
    parser.process(application);

    if (parser.isSet(exitAfterStartup)
        && (parser.value(profileDir).isEmpty() || parser.isSet(startInTray))) {
        qCritical("--exit-after-startup requires --profile-dir and a visible startup.");
        return EXIT_FAILURE;
    }

    enableTrace(parser.value(timingFile));
    trace(QStringLiteral("startup.gui_created"));

    if (parser.isSet(smokeTest)) {
        QTemporaryDir temporary(QDir::temp().filePath(QStringLiteral("somium-test-XXXXXX")));
        if (!temporary.isValid())
            return EXIT_FAILURE;
        const Profile smokeProfile(temporary.path());
        Session seeded;
        seeded.directory = temporary.path();
        seeded.selectedPath = QDir(seeded.directory).filePath(QStringLiteral("Somium fixture.wav"));
        seeded.cachedRows.append({seeded.selectedPath, 256, 0});
        if (!smokeProfile.saveSession(seeded))
            return EXIT_FAILURE;

        MainWindow window(smokeProfile, smokeProfile.loadSession(), {false, false});
        QObject::connect(&window, &MainWindow::cachedViewReady, &application, [&application, &window] {
            application.exit(window.cachedViewUsable() ? EXIT_SUCCESS : EXIT_FAILURE);
        });
        window.start(false);
        return application.exec();
    }
    if (parser.isSet(portable) && parser.isSet(profileDir)) {
        qCritical("Choose either --portable or --profile-dir.");
        return EXIT_FAILURE;
    }
    auto directory = parser.value(profileDir);
    if (parser.isSet(portable))
        directory = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("SomiumData"));
    if (!directory.isEmpty() && !QDir().mkpath(directory)) {
        qCritical().noquote() << "Could not create the Somium profile directory." << QDir::toNativeSeparators(directory);
        return EXIT_FAILURE;
    }
    const Profile profile(directory);
    LaunchRequest launch;
    for (const auto &path : parser.positionalArguments())
        launch.paths.append(QDir::cleanPath(QDir::current().absoluteFilePath(path)));
    if (!launch.paths.isEmpty())
        launch.action = LaunchAction::Open;
    else if (parser.isSet(toggle))
        launch.action = LaunchAction::Toggle;
    else if (parser.isSet(startInTray))
        launch.action = LaunchAction::EnsureRunning;

    Instance instance(profile.identity());
    const auto role = instance.start(launch);
    if (role == Instance::Result::Forwarded)
        return EXIT_SUCCESS;
    if (role == Instance::Result::Failed) {
        qCritical("Somium could not establish or contact the primary instance.");
        return EXIT_FAILURE;
    }

    // Clips dragged out of the waveform stay in their temporary folder after a
    // successful drop so the receiving application can finish copying them.
    // A day is long enough for that copy, and only the primary instance sweeps,
    // so a folder another profile is still using is left alone.
    pruneClipDropFolders(QDateTime::currentDateTime().addDays(-1));

    // Per-type file icons and the Default Apps entry live in HKEY_CURRENT_USER,
    // so isolated profiles (tests, portable runs) leave the user's shell alone.
    if (!parser.isSet(profileDir) && !parser.isSet(portable)) {
        QString error;
        if (!registerFileTypes(&error))
            qWarning("%s", qUtf8Printable(error));
    }

    auto preferences = profile.loadPreferences();
    // The catalogue has to be in place before the window builds its menus.
    installTranslator(application, preferences.language);
    auto session = profile.loadSession(preferences.pathAliases);
    MainWindow window(profile, std::move(session), std::move(preferences));
    instance.onRequest([&window](const LaunchRequest &request) {
        switch (request.action) {
        case LaunchAction::Show: window.showForRecall(); break;
        case LaunchAction::Toggle: window.toggleVisibility(); break;
        case LaunchAction::Open: window.openFiles(request.paths); break;
        case LaunchAction::EnsureRunning: break;
        }
    });
    if (parser.isSet(exitAfterStartup))
        QObject::connect(&window, &MainWindow::cachedViewReady, &application, &QCoreApplication::quit);
    else
        QObject::connect(&window, &MainWindow::cachedViewReady, &window, &MainWindow::refreshAfterStartup);
    window.start(launch.action == LaunchAction::EnsureRunning);
    if (launch.action == LaunchAction::Open)
        window.openFiles(launch.paths);

    return application.exec();
}
