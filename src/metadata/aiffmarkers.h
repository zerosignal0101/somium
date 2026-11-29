#pragma once

#include "metadata/wavemetadata.h"

namespace somium {

struct AiffMetadata
{
    QList<AudioMarker> markers;
    LoopMetadata loop;
};

bool isAiffPath(const QString &path);
AiffMetadata readAiffMetadata(const QString &path, TagEncoding encoding, QStringView language);

} // namespace somium
