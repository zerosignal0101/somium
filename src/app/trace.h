#pragma once

#include <QString>

namespace somium {

void enableTrace(const QString &filePath);
void trace(const QString &event, qint64 value = -1);
qint64 monotonicNanoseconds();

} // namespace somium
