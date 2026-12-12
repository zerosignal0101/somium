#include "platform/clipdrops.h"

#include <QDir>
#include <QFileInfo>

namespace somium {

int pruneClipDropFolders(const QDateTime &olderThan)
{
    const QDir temporary(QDir::tempPath());
    int removed = 0;
    const auto folders = temporary.entryList({QStringLiteral("somium-clips-*")},
                                             QDir::Dirs | QDir::NoDotAndDotDot);
    for (const auto &name : folders) {
        const QFileInfo folder(temporary.filePath(name));
        // A link in the temporary directory is not ours to sweep, and a folder
        // whose timestamp cannot be trusted is only removed after it is older
        // than the cutoff as well.
        if (folder.isSymLink() || folder.lastModified() >= olderThan)
            continue;
        if (QDir(folder.absoluteFilePath()).removeRecursively())
            ++removed;
    }
    return removed;
}

} // namespace somium
