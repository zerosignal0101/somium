#pragma once

#include "metadata/tagpatch.h"
#include "metadata/writeback.h"

class QFile;

namespace somium {

bool planMp3Edits(QFile &source, const TagEdits &edits, QList<TagPatch> &patches, QString &error);
bool updateId3Tag(QByteArrayView original, const TagEdits &edits, QByteArray &updated, QString &error);
bool isId3Field(TagField field);
QList<TagFieldInfo> id3TagFields();
QString validateId3TagEdits(const TagEdits &edits);

} // namespace somium
