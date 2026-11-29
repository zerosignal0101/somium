#pragma once

#include "metadata/tagpatch.h"
#include "metadata/writeback.h"

class QFile;

namespace somium {

bool planWaveEdits(QFile &source, const TagEdits &edits, QList<TagPatch> &patches, QString &error);
bool verifyWaveTags(QFile &source, QString &error);
QList<TagFieldInfo> waveTagFields();
QString validateWaveTagEdits(const TagEdits &edits);

} // namespace somium
