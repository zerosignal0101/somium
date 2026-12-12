#include "platform/clipdrops.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QThread>

using namespace somium;

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    QTemporaryDir workspace;
    if (!workspace.isValid())
        return 1;
    const auto root = QFileInfo(workspace.path()).canonicalFilePath();
    // QDir::tempPath() reads TMPDIR on Unix and TEMP/TMP on Windows, so point
    // the sweep at the workspace through the variable the platform follows.
    qputenv("TMPDIR", QFile::encodeName(root));
    qputenv("TEMP", QFile::encodeName(root));
    qputenv("TMP", QFile::encodeName(root));
    QDir temporary(root);
    if (!temporary.mkdir(QStringLiteral("somium-clips-old"))
        || !temporary.mkdir(QStringLiteral("clip-target")))
        return 1;

    // Removal has to recurse into the clip the drop left behind.
    QFile clip(temporary.filePath(QStringLiteral("somium-clips-old/clip.wav")));
    if (!clip.open(QIODevice::WriteOnly) || clip.write("RIFF") != 4)
        return 1;
    clip.close();

    // The cutoff is the fresh folder's own timestamp: it sits strictly after
    // the old folder was created and the comparison is inclusive, so one sweep
    // separates the two without writing timestamps behind the file system's
    // back.
    QThread::msleep(100);
    if (!temporary.mkdir(QStringLiteral("somium-clips-fresh"))
        || !temporary.mkdir(QStringLiteral("unrelated")))
        return 1;
    // A link that looks like a drop folder is still not one this process
    // wrote, so the sweep leaves it and its target alone even though the target
    // is now older than the cutoff.
    if (!QFile::link(temporary.filePath(QStringLiteral("clip-target")),
                     temporary.filePath(QStringLiteral("somium-clips-link"))))
        return 1;

    const auto cutoff = QFileInfo(temporary.filePath(QStringLiteral("somium-clips-fresh"))).lastModified();
    const auto removed = pruneClipDropFolders(cutoff);
    if (removed != 1 || QFileInfo::exists(temporary.filePath(QStringLiteral("somium-clips-old")))
        || !QFileInfo::exists(temporary.filePath(QStringLiteral("somium-clips-fresh")))
        || !QFileInfo::exists(temporary.filePath(QStringLiteral("unrelated")))
        || !QFileInfo::exists(temporary.filePath(QStringLiteral("clip-target")))
        || !QFileInfo::exists(temporary.filePath(QStringLiteral("somium-clips-link"))))
        return 1;

    // A second sweep has nothing left to do.
    return pruneClipDropFolders(cutoff) == 0 ? 0 : 1;
}
