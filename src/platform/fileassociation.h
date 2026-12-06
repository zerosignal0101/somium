#ifndef SOMIUM_PLATFORM_FILEASSOCIATION_H
#define SOMIUM_PLATFORM_FILEASSOCIATION_H

#include <QString>

namespace somium {

// Registers Somium as a candidate handler for the audio types it plays:
// per-extension ProgIDs with their own icon, Open-with entries and Default Apps
// capabilities. Everything is written under HKEY_CURRENT_USER and the user's
// current choice is left untouched, so this can safely run on every start.
// Windows only; returns true on other platforms without doing anything.
bool registerFileTypes(QString *error = nullptr);

// Gives the process a stable taskbar identity so shortcuts, pinned buttons and
// the running window share one icon and one grouping key.
void setAppUserModelId();

} // namespace somium

#endif
