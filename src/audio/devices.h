#pragma once

#include "audio/output.h"
#include "audio/outputsettings.h"

#include <QList>

namespace somium {

// File name of the lazy module that owns `backend`.
QString outputModuleName(AudioBackend backend);

// The devices `backend` can open, default entry first, as the module reports
// them. Loads the module on demand and returns an empty list when the module is
// missing or does not enumerate its devices.
QList<AudioDevice> listOutputDevices(AudioBackend backend);

} // namespace somium
