#pragma once

#include "storage/preferences.h"

#include <QPalette>

namespace somium {

// What the desktop told us about how it wants windows drawn. The palette is
// the one Qt built from the platform theme before Somium installed its own, so
// a high-contrast desktop can still be described after the theme takes over.
struct SystemAppearance
{
    Qt::ColorScheme colorScheme = Qt::ColorScheme::Unknown;
    bool highContrast = false;
    bool reduceMotion = false;
    QPalette palette;
};

// Reads the desktop settings once the QApplication exists and before the first
// Somium theme is installed. The desktop palette is remembered, not re-read:
// QApplication::palette() is Somium's palette after applyTheme().
SystemAppearance captureSystemAppearance(const QPalette &desktopPalette = {});
const SystemAppearance &systemAppearance();

// Whether animations should be suppressed for this setting. System falls back
// to what the desktop asked for; Reduced always suppresses them.
bool motionReduced(MotionSetting setting);

} // namespace somium
