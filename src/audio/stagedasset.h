#pragma once

#include <QString>

class QDir;
class QTemporaryFile;

namespace somium {

QString publishAudioAsset(QTemporaryFile &stage, const QDir &folder, const QString &original, const QString &extension,
                          QString &error);

} // namespace somium
