#pragma once

#include <QString>

namespace somium {

// Keeps the most recent messages the process logged, so the Diagnostics window
// can show why something failed without asking the user to reproduce it in a
// terminal. Messages still reach the handler that was installed before, and in
// a debug build that is the default one that prints to stderr.
void installLogCapture();
void clearCapturedLog();
QString capturedLog();

} // namespace somium
