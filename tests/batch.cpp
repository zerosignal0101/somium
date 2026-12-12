#include "audio/decoder.h"
#include "library/batchqueue.h"
#include "storage/profile.h"
#include "storage/usertags.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QFuture>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtEndian>

#include <algorithm>
#include <array>

namespace {

using namespace somium;

bool write(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

QByteArray read(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

template <typename Value>
QByteArray little(Value number)
{
    QByteArray result(sizeof(Value), Qt::Uninitialized);
    qToLittleEndian(number, result.data());
    return result;
}

QByteArray stereoWave()
{
    const auto data = (little(qint16(16384)) + little(qint16(0))).repeated(3500);
    const auto payload = QByteArray("WAVEfmt ") + little(quint32(16)) + little(quint16(1)) + little(quint16(2))
        + little(quint32(48000)) + little(quint32(192000)) + little(quint16(4)) + little(quint16(16))
        + "data" + little(quint32(data.size())) + data;
    return QByteArray("RIFF") + little(quint32(payload.size())) + payload;
}

BatchResult run(const Profile &profile, QStringList retry = {}, bool waiting = true)
{
    QPromise<BatchResult> promise;
    const auto future = promise.future();
    promise.start();
    runBatchQueue(promise, profile.batchJournal(), profile.loadPreferences(), QStringLiteral("en"),
                  profile.userTagDatabase(), retry, waiting);
    promise.finish();
    return future.result();
}

bool copyAndConvert(const QDir &root)
{
    if (!root.mkpath(QStringLiteral("input/sub")) || !root.mkpath(QStringLiteral("output")))
        return false;
    const Profile profile(root.filePath(QStringLiteral("profile")));
    const auto source = root.filePath(QStringLiteral("input/sub/tone.wav"));
    const auto second = root.filePath(QStringLiteral("input/a.wav"));
    const auto destination = root.filePath(QStringLiteral("output"));
    const QDir output(destination);
    const auto wave = stereoWave();
    if (!write(source, wave) || !write(second, wave) || !write(root.filePath(QStringLiteral("input/notes.txt")), "notes")
        || !write(output.filePath(QStringLiteral("001-input-a.wav")), "existing"))
        return false;
    const BatchTarget target{QStringLiteral("Test Copy"), destination, QStringLiteral("{index}-{parent}-{name}")};
    Preferences preferences;
    preferences.batchTargets.append(target);
    if (!profile.savePreferences(preferences))
        return false;
    const auto targetList = profile.loadPreferences().batchTargets;
    if (targetList.size() != 1 || targetList.constFirst().naming != target.naming || targetList.constFirst().directory != destination)
        return false;
    QString error;
    if (!enqueueBatch(profile.batchJournal(), targetList.constFirst(), {root.filePath(QStringLiteral("input")), source}, error))
        return false;
    const auto pending = run(profile, {}, false);
    if (pending.jobs.size() != 1 || pending.jobs.constFirst().state != BatchState::Waiting
        || output.entryList(QDir::Files).size() != 1)
        return false;
    const auto done = run(profile);
    if (done.jobs.size() != 1 || done.jobs.constFirst().state != BatchState::Finished || done.jobs.constFirst().completed != 2
        || read(output.filePath(QStringLiteral("001-input-a.wav"))) != "existing"
        || read(output.filePath(QStringLiteral("001-input-a (2).wav"))) != wave
        || read(output.filePath(QStringLiteral("002-sub-tone.wav"))) != wave
        || read(source) != wave || read(second) != wave || output.entryList(QDir::Files).size() != 3)
        return false;

    const BatchTarget converter{QStringLiteral("Test Convert"), destination, QStringLiteral("converted-{name}"),
        BatchOperation::Copy, BatchFormat::Wave, {ClipEncoding::Pcm16, 44100, ClipChannels::Mono}};
    if (!enqueueBatch(profile.batchJournal(), converter, {source}, error))
        return false;
    const auto converted = run(profile);
    if (converted.jobs.size() != 2 || converted.jobs.constLast().state != BatchState::Finished)
        return false;
    const auto decoder = openAudio(output.filePath(QStringLiteral("converted-tone.wav")), error);
    std::array<float, 2> samples{};
    if (!decoder || decoder->stream().channels != 1 || decoder->stream().rate != 44100 || decoder->stream().bits != 16
        || decoder->stream().frames != 3216 || decoder->read(20, samples) != 2
        || samples[0] < 0.24f || samples[0] > 0.26f)
        return false;
    return clearCompletedBatchJobs(profile.batchJournal(), error) && run(profile).jobs.isEmpty()
        && read(source) == wave && output.entryList(QDir::Files | QDir::Hidden).size() == 4;
}

QString makeCheckpoint(const Profile &profile, const BatchTarget &target, const QString &source,
                       const QString &destination, const QByteArray &contents, QString phase)
{
    QString error;
    if (!enqueueBatch(profile.batchJournal(), target, {source}, error))
        return {};
    const QDir folder(profile.batchJournal());
    const auto ids = folder.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Time);
    const auto path = folder.filePath(ids.constFirst());
    const auto id = QFileInfo(path).completeBaseName();
    auto data = QJsonDocument::fromJson(read(path)).object();
    const auto stage = QDir(target.directory).filePath(QStringLiteral(".somium-batch-") + id + QStringLiteral("-fixture"));
    if (phase == u"prepared" && !write(stage, contents))
        return {};
    if (phase == u"prepared" && !write(destination, "concurrent write"))
        return {};
    const auto hash = QString::fromLatin1(QCryptographicHash::hash(contents, QCryptographicHash::Sha256).toHex());
    data.remove(QStringLiteral("inputs"));
    data.insert(QStringLiteral("total"), 1);
    data.insert(QStringLiteral("destination_root"), QFileInfo(target.directory).canonicalFilePath());
    data.insert(QStringLiteral("phase"), phase);
    data.insert(QStringLiteral("stage"), stage);
    data.insert(QStringLiteral("destination"), destination);
    data.insert(QStringLiteral("output_hash"), hash);
    data.insert(QStringLiteral("source_hash"), hash);
    return write(path, QJsonDocument(data).toJson(QJsonDocument::Compact))
        && write(path + QStringLiteral(".files"), QJsonDocument(QJsonArray{source}).toJson(QJsonDocument::Compact)) ? id : QString{};
}

bool recovery(const QDir &root)
{
    if (!root.mkpath(QStringLiteral("recovery")))
        return false;
    const Profile profile(root.filePath(QStringLiteral("recovery-profile")));
    const auto source = root.filePath(QStringLiteral("recover.wav"));
    const QDir output(root.filePath(QStringLiteral("recovery")));
    const auto destination = output.filePath(QStringLiteral("recover.wav"));
    const auto wave = stereoWave();
    if (!write(source, wave))
        return false;
    const BatchTarget copy{QStringLiteral("Interrupted Copy"), output.absolutePath()};
    const auto id = makeCheckpoint(profile, copy, source, destination, wave, QStringLiteral("prepared"));
    if (id.isEmpty())
        return false;
    const auto paused = run(profile);
    if (paused.jobs.size() != 1 || paused.jobs.constFirst().state != BatchState::Paused
        || QFileInfo::exists(output.filePath(QStringLiteral("recover (2).wav"))))
        return false;
    const auto recovered = run(profile, {id});
    if (recovered.jobs.size() != 1 || recovered.jobs.constFirst().state != BatchState::Finished
        || read(destination) != "concurrent write" || read(output.filePath(QStringLiteral("recover (2).wav"))) != wave)
        return false;

    const Profile moveProfile(root.filePath(QStringLiteral("recovery-move-profile")));
    const BatchTarget move{QStringLiteral("Interrupted Move"), output.absolutePath(), QStringLiteral("{name}"),
        BatchOperation::Move, BatchFormat::Wave};
    const auto moveId = makeCheckpoint(moveProfile, move, source, destination, wave, QStringLiteral("published"));
    if (moveId.isEmpty())
        return false;
    const auto failure = run(moveProfile, {moveId});
    return failure.jobs.size() == 1 && failure.jobs.constFirst().state == BatchState::Failed
        && failure.jobs.constFirst().completed == 0 && read(source) == wave && read(destination) == "concurrent write";
}

bool moveToTrash(const QDir &root)
{
#ifdef Q_OS_LINUX
    if (!root.mkpath(QStringLiteral("trash-home")) || !root.mkpath(QStringLiteral("move-output")))
        return false;
    const auto trash = root.filePath(QStringLiteral("trash-home"));
    qputenv("XDG_DATA_HOME", QFile::encodeName(trash));
    const Profile profile(root.filePath(QStringLiteral("move-profile")));
    const auto source = root.filePath(QStringLiteral("to-trash.wav"));
    const BatchTarget move{QStringLiteral("Move Converted"), root.filePath(QStringLiteral("move-output")),
        QStringLiteral("{name}"), BatchOperation::Move, BatchFormat::Wave, {ClipEncoding::Pcm16, 32000}};
    const auto wave = stereoWave();
    QString error;
    if (!write(source, wave)
        || !changeUserTags(profile.userTagDatabase(), {source}, {QStringLiteral("Moved")}, false, error)
        || !enqueueBatch(profile.batchJournal(), move, {source}, error))
        return false;
    const auto result = run(profile);
    if (result.jobs.size() != 1 || result.jobs.constFirst().state != BatchState::Finished) {
        if (result.jobs.size() == 1)
            qCritical().noquote() << result.jobs.constFirst().detail;
        return false;
    }
    const auto destination = QDir(move.directory).filePath(QStringLiteral("to-trash.wav"));
    const auto decoder = openAudio(destination, error);
    const auto tags = loadUserTags(profile.userTagDatabase(), error);
    return decoder && decoder->stream().rate == 32000 && !QFileInfo::exists(source)
        && tags.value(destination) == QStringList{QStringLiteral("Moved")} && !tags.contains(source)
        && read(QDir(trash).filePath(QStringLiteral("Trash/files/to-trash.wav"))) == wave;
#else
    Q_UNUSED(root);
    return true;
#endif
}

bool clipboardPaste(const QDir &root)
{
    if (!root.mkpath(QStringLiteral("clip-source")) || !root.mkpath(QStringLiteral("clip-target")))
        return false;
    const auto sourceDir = root.filePath(QStringLiteral("clip-source"));
    const auto targetDir = root.filePath(QStringLiteral("clip-target"));
    const auto fileName = QStringLiteral("Voice+商.wav");
    const auto input = QDir(sourceDir).filePath(fileName);
    const auto target = QDir(targetDir).filePath(fileName);
    const auto bytes = stereoWave();
    if (!write(input, bytes))
        return false;
    const Profile profile(root.filePath(QStringLiteral("clip-profile")));
    BatchTarget copy;
    copy.name = QStringLiteral("Paste Files");
    copy.directory = targetDir;
    copy.clipboard = true;
    QString error;
    if (!enqueueBatch(profile.batchJournal(), copy, {input}, error))
        return false;
    const auto copied = run(profile);
    if (!copied.error.isEmpty() || copied.jobs.size() != 1 || copied.jobs.constFirst().state != BatchState::Finished
        || read(input) != bytes || read(target) != bytes)
        return false;
    auto move = copy;
    move.directory = sourceDir;
    move.operation = BatchOperation::Move;
    if (!enqueueBatch(profile.batchJournal(), move, {input}, error))
        return false;
    const auto unchanged = run(profile);
    return unchanged.error.isEmpty() && unchanged.jobs.size() == 2
        && std::all_of(unchanged.jobs.cbegin(), unchanged.jobs.cend(), [](const BatchJob &job) {
            return job.state == BatchState::Finished;
        }) && read(input) == bytes && QDir(sourceDir).entryList(QDir::Files).size() == 1;
}

bool queueRemoval(const QDir &root)
{
    if (!root.mkpath(QStringLiteral("source")) || !root.mkpath(QStringLiteral("target")))
        return false;
    const Profile profile(root.filePath(QStringLiteral("profile")));
    const auto source = root.filePath(QStringLiteral("source/tone.wav"));
    if (!write(source, stereoWave()))
        return false;
    const BatchTarget target{QStringLiteral("Removable"), root.filePath(QStringLiteral("target")),
        QStringLiteral("copy-{name}")};
    QString error;
    if (!enqueueBatch(profile.batchJournal(), target, {source}, error)
        || !enqueueBatch(profile.batchJournal(), target, {source}, error))
        return false;
    const auto queued = run(profile, {}, false);
    if (queued.jobs.size() != 2)
        return false;
    for (const auto &job : queued.jobs) {
        if (job.state != BatchState::Waiting || job.id.isEmpty())
            return false;
    }
    const auto journal = QDir(profile.batchJournal());
    if (!removeBatchJob(profile.batchJournal(), queued.jobs.constFirst().id, error))
        return false;
    if (journal.entryList({QStringLiteral("*.json")}, QDir::Files).size() != 1)
        return false;
    if (removeBatchJob(profile.batchJournal(), queued.jobs.constFirst().id, error))
        return false;
    const auto remaining = run(profile, {}, false);
    if (remaining.jobs.size() != 1 || remaining.jobs.constFirst().id != queued.jobs.constLast().id)
        return false;
    // A marker is how a running worker is asked to drop an entry; a later run
    // must consume it and leave neither the record nor its manifest behind.
    if (!cancelBatchJob(profile.batchJournal(), queued.jobs.constLast().id, error))
        return false;
    const auto canceled = run(profile);
    if (!canceled.error.isEmpty() || !canceled.jobs.isEmpty())
        return false;
    if (!journal.entryList({QStringLiteral("*.json")}, QDir::Files).isEmpty()
        || !journal.entryList({QStringLiteral("*.files")}, QDir::Files).isEmpty()
        || !journal.entryList({QStringLiteral("*.cancel")}, QDir::Files).isEmpty())
        return false;
    return QDir(root.filePath(QStringLiteral("target"))).entryList(QDir::Files).isEmpty();
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir workspace;
    if (!workspace.isValid())
        return 1;
    const QDir root(QFileInfo(workspace.path()).canonicalFilePath());
    if (!copyAndConvert(root)) {
        qCritical("Batch folder copy, naming, conversion, or persistence failed.");
        return 1;
    }
    if (!recovery(root)) {
        qCritical("Batch crash checkpoint or source protection failed.");
        return 1;
    }
    if (!moveToTrash(root)) {
        qCritical("Verified batch move to Trash failed.");
        return 1;
    }
    if (!clipboardPaste(root)) {
        qCritical("Clipboard paste naming or same-folder cut verification failed.");
        return 1;
    }
    if (!queueRemoval(root)) {
        qCritical("Batch queue removal or cancellation failed.");
        return 1;
    }
    return 0;
}
