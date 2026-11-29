#pragma once

#include "metadata/tagpatch.h"
#include "metadata/writeback.h"

class QFile;

namespace somium {

bool planFlacEdits(QFile &source, const TagEdits &edits, QList<TagPatch> &patches, QString &error);
QList<TagFieldInfo> vorbisTagFields();
QString validateVorbisTagEdits(const TagEdits &edits);
bool updateVorbisComments(QByteArrayView original, const TagEdits &edits, QByteArray &output, bool allowSuffix = false);

} // namespace somium
