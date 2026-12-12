#pragma once

#include <QDateTime>

namespace somium {

// Drag-out clips are written to a folder under the system temporary directory
// and, after a successful drop, deliberately left there: the application that
// accepted the drop may still be copying the file. Nothing removes them once
// that copy is done, so startup retires the folders old enough that no drop
// target can still be reading them. Returns how many folders were removed.
int pruneClipDropFolders(const QDateTime &olderThan);

} // namespace somium
