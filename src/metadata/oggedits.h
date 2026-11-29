#pragma once

#include "metadata/tagpatch.h"
#include "metadata/writeback.h"

class QFile;

namespace somium {

bool planOggEdits(QFile &source, const TagEdits &edits, QList<TagPatch> &patches, QString &error);

} // namespace somium
