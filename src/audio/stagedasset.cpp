#include "audio/stagedasset.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryFile>

namespace somium {

QString publishAudioAsset(QTemporaryFile &stage, const QDir &folder, const QString &original, const QString &extension,
                          QString &error)
{
    auto name = original;
    name.replace(u'/', u'_').replace(u'\\', u'_');
    if (name == u"." || name == u".." || name.isEmpty())
        name = QStringLiteral("Somium");
    for (int collision = 0; collision < 10000; ++collision) {
        const auto stem = collision == 0 ? name : QStringLiteral("%1 (%2)").arg(name).arg(collision + 1);
        const auto destination = folder.filePath(stem + extension);
        const QFileInfo initial(destination);
        if (initial.exists() || initial.isSymLink())
            continue;
        if (stage.rename(destination)) {
            stage.setAutoRemove(false);
            return destination;
        }
        const QFileInfo current(destination);
        if (!current.exists() && !current.isSymLink()) {
            error = stage.errorString();
            return {};
        }
    }
    error = QCoreApplication::translate("AudioExport", "Could not find an unused name for the audio file.");
    return {};
}

} // namespace somium
