#include "storage/profile.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>

#include <functional>

namespace {

bool writeFixture(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write("fixture") == 7;
}

bool waitUntil(const std::function<bool()> &condition)
{
    QElapsedTimer timer;
    timer.start();
    do {
        if (condition())
            return true;
        QThread::msleep(10);
    } while (timer.elapsed() < 5000);
    return false;
}

bool logged(const QString &path, const QString &event, qint64 value = -1)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;

    while (!file.atEnd()) {
        const auto record = QJsonDocument::fromJson(file.readLine()).object();
        if (record.value(QStringLiteral("event")).toString() == event
            && (value < 0 || record.value(QStringLiteral("value")).toInteger() == value))
            return true;
    }
    return false;
}

void start(QProcess &process, const QString &executable, const QString &profileDir,
           const QString &traceFile, const QStringList &extra = {})
{
    process.setWorkingDirectory(QFileInfo(profileDir).absolutePath());
    process.setProgram(executable);
    process.setArguments(QStringList{
        QStringLiteral("--profile-dir"), profileDir, QStringLiteral("--timing-file"), traceFile
    } + extra);
    process.start();
}

bool succeeded(QProcess &process)
{
    return process.waitForFinished(5000) && process.exitStatus() == QProcess::NormalExit
        && process.exitCode() == 0;
}

bool exerciseLifecycle(const QString &executable)
{
    using namespace somium;
    QTemporaryDir workspace;
    if (!workspace.isValid())
        return false;

    const QDir root(workspace.path());
    const auto profileDir = root.filePath(QStringLiteral("profile"));
    const auto sourceDir = root.filePath(QStringLiteral("source"));
    const auto cachedOnly = root.filePath(QStringLiteral("source/cached-only.wav"));
    const auto tape = root.filePath(QStringLiteral("source/金属.WAV"));
    const auto recursive = root.filePath(QStringLiteral("source/nested/loop.FLAC"));
    const auto unrelated = root.filePath(QStringLiteral("source/notes.txt"));
    if (!root.mkpath(QStringLiteral("source/nested")) || !writeFixture(tape)
        || !writeFixture(recursive) || !writeFixture(unrelated))
        return false;

    // A profile from before devices were selectable keeps one name per backend.
    // Reading it must fold those names into the per-backend device map.
    const auto legacyDir = root.filePath(QStringLiteral("legacy"));
    if (!root.mkpath(QStringLiteral("legacy")))
        return false;
    QFile legacy(root.filePath(QStringLiteral("legacy/preferences.json")));
    const auto legacyBody = QByteArray(R"({"version":1,"audio_backend":"asio",)"
        R"("alsa_pcm":"hw:3,0","asio_driver":"ESI MAYA44"})");
    if (!legacy.open(QIODevice::WriteOnly) || legacy.write(legacyBody) != legacyBody.size())
        return false;
    legacy.close();
    {
        const Profile old(legacyDir);
        const auto migrated = old.loadPreferences().audioOutput;
        if (migrated.device(AudioBackend::Alsa) != QStringLiteral("hw:3,0")
            || migrated.device(AudioBackend::Asio) != QStringLiteral("ESI MAYA44")
            || migrated.backend != AudioBackend::Asio) {
            qCritical("Legacy audio settings did not migrate to the device map.");
            return false;
        }
    }

    const Profile profile(profileDir);
    Session seed;
    seed.directory = sourceDir;
    seed.selectedPath = tape;
    seed.recursive = true;
    seed.cachedRows = {{tape, 7, 0}, {cachedOnly, 256, 0}, {recursive, 7, 0}};
    Preferences preferences{false, false};
    preferences.audioOutput = {.backend = AudioBackend::Asio,
                               .devices = {{AudioBackend::Alsa, QStringLiteral("hw:1,0")},
                                           {AudioBackend::Asio, QStringLiteral("ASIO 测试")},
                                           {AudioBackend::PipeWire, QStringLiteral("sink-studio")}}};
    if (!profile.saveSession(seed) || !profile.savePreferences(preferences)
        || profile.loadPreferences().audioOutput != preferences.audioOutput)
        return false;

    QProcess primary;
    const auto primaryTrace = root.filePath(QStringLiteral("primary.ndjson"));
    start(primary, executable, profileDir, primaryTrace);
    if (!primary.waitForStarted() || !waitUntil([&] {
            return logged(primaryTrace, QStringLiteral("startup.cached_view_ready"), 3)
                && logged(primaryTrace, QStringLiteral("library.scan_finished"), 2);
        })) {
        qCritical("Cached startup or recursive reconciliation did not complete.");
        return false;
    }
    const auto restored = profile.loadSession();
    if (restored.selectedPath != tape || restored.directory != sourceDir || !restored.recursive
        || restored.cachedRows.size() != 2) {
        qCritical("Reconciliation did not retain the saved selection and discard the stale row.");
        return false;
    }

    QProcess opener;
    QProcess launcher;
    const auto openerTrace = root.filePath(QStringLiteral("opener.ndjson"));
    const auto launcherTrace = root.filePath(QStringLiteral("launcher.ndjson"));
    start(opener, executable, profileDir, openerTrace, {root.relativeFilePath(tape), recursive});
    start(launcher, executable, profileDir, launcherTrace, {QStringLiteral("--toggle")});
    if (!succeeded(opener) || !succeeded(launcher)
        || !logged(openerTrace, QStringLiteral("ipc.acknowledged"))
        || !logged(launcherTrace, QStringLiteral("ipc.acknowledged"))
        || !logged(primaryTrace, QStringLiteral("ipc.received.open"))
        || !logged(primaryTrace, QStringLiteral("ipc.received.toggle"))
        || !logged(primaryTrace, QStringLiteral("window.files_opened"), 2)) {
        qCritical("Secondary processes did not forward both open and toggle to the primary.");
        return false;
    }

    primary.kill();
    if (!primary.waitForFinished())
        return false;

    QProcess following;
    QProcess peer;
    const auto followingTrace = root.filePath(QStringLiteral("following.ndjson"));
    const auto peerTrace = root.filePath(QStringLiteral("peer.ndjson"));
    start(following, executable, profileDir, followingTrace, {QStringLiteral("--start-in-tray")});
    start(peer, executable, profileDir, peerTrace);
    const auto ownsSession = [](const QString &trace) {
        return logged(trace, QStringLiteral("startup.cached_view_ready"), 2);
    };
    const auto forwarded = [](const QString &trace) {
        return logged(trace, QStringLiteral("ipc.acknowledged"));
    };
    const bool recovered = following.waitForStarted() && peer.waitForStarted() && waitUntil([&] {
        return (ownsSession(followingTrace) && forwarded(peerTrace))
            || (ownsSession(peerTrace) && forwarded(followingTrace));
    });
    if (!recovered)
        qCritical("Concurrent launches failed to elect one primary after forced process exit.");
    for (auto *process : {&following, &peer}) {
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished();
        }
    }
    return recovered;
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication application(argc, argv);
    const auto arguments = application.arguments();
    return arguments.size() == 2 && exerciseLifecycle(arguments.at(1)) ? 0 : 1;
}
