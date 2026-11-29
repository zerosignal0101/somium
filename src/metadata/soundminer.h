#pragma once

#include "metadata/wavemetadata.h"

namespace somium {

void readSoundminerTags(QList<WaveTag> &tags, QFile &file, QByteArrayView id, qint64 size,
                        TagEncoding encoding, QStringView language);

} // namespace somium
