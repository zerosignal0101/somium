#pragma once

#include "storage/preferences.h"

#include <QString>

namespace somium {

// The three folder scan modes are a status-bar switch with no room to explain
// itself: the button has to stay one word wide, and "Bullet" means nothing to
// a first reader. These sentences are the one copy the menu tooltip, the button
// tooltip and the reference all print.
QString scanModeName(FolderScanMode mode);
QString scanModeSummary(FolderScanMode mode);

} // namespace somium
