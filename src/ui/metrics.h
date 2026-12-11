#pragma once

#include <QFont>
#include <QFontMetricsF>

#include <QtGlobal>

namespace somium::metrics {

// The interface was laid out in logical pixels against a 17 px UI font. Sizes
// that must keep their proportion when the reader raises the interface font
// (Preferences allows up to 64 pt) go through scaled(): at the default font
// the factor stays at 1, so today's layout is unchanged, and it never shrinks
// below the base size for smaller fonts.
inline constexpr qreal referenceFontHeight = 17.0;

inline qreal scale(const QFont &font)
{
    return qMax(1.0, QFontMetricsF(font).height() / referenceFontHeight);
}

inline int scaled(int base, const QFont &font)
{
    return qMax(base, qRound(base * scale(font)));
}

} // namespace somium::metrics
