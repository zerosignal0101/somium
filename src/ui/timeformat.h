#pragma once

#include <QString>
#include <QtGlobal>

#include <cmath>

namespace somium {

// Every surface that names a moment in a file goes through here: the header's
// position readout, the ruler labels, the pointer tooltip, the selection
// readout and the transport messages. Minutes never wrap into an hours field,
// so a 90-minute file reads `90:00.000` in the same shape as a 30-second one,
// and the caller picks how many fractional digits the current zoom resolves
// instead of each surface inventing a format of its own.
inline QString clockText(double seconds, int decimals = 3)
{
    const int digits = qBound(0, decimals, 6);
    qint64 scale = 1;
    for (int index = 0; index < digits; ++index)
        scale *= 10;
    const auto units = static_cast<qint64>(std::llround(qMax(0.0, seconds) * double(scale)));
    const auto perMinute = 60 * scale;
    auto text = QStringLiteral("%1:%2").arg(units / perMinute)
        .arg(units % perMinute / scale, 2, 10, QLatin1Char('0'));
    if (digits > 0)
        text += QLatin1Char('.') + QStringLiteral("%1").arg(units % scale, digits, 10, QLatin1Char('0'));
    return text;
}

inline QString timeText(qint64 milliseconds)
{
    return clockText(milliseconds * 0.001, 3);
}

} // namespace somium
