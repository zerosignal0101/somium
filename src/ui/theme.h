#pragma once

#include <QColor>
#include <QPalette>
#include <QStringList>

namespace somium {

struct ThemeTokens
{
    bool dark = true;

    // Surface & neutral hierarchy
    QColor bgCanvas;
    QColor bgPrimary;
    QColor bgSecondary;
    QColor bgElevated;
    QColor bgFloating;

    // Crisp 1px borders. The subtle and strong tokens carry structure such as
    // dividers; borderControl outlines the controls themselves and holds at
    // least 3:1 against every surface so the boundary stays visible.
    QColor borderSubtle;
    QColor borderStrong;
    QColor borderFloating;
    QColor borderControl;

    // Text hierarchy
    QColor textPrimary;
    QColor textSecondary;
    QColor textMuted;
    QColor textDimmed;

    // Accents & orthogonal row states
    QColor accentPrimary;
    QColor accentAudio;
    QColor rowHover;
    QColor rowSelected;
    QColor rowPlaying;

    // Audio format dual-encoding semantic colors
    QColor formatLossless;
    QColor formatLossy;
    QColor formatMidi;
    QColor formatVideo;
    QColor formatSpecial;

    // Waveform & metering
    QColor wavePeak;
    QColor waveRms;
    QColor waveGrid;
    QColor wavePlayhead;
    QColor wavePlayedFill;
    QColor waveSelectionFill;
    QColor waveSelectionEdge;
    QColor waveDragHandle;
    QColor waveMarker;
    QColor waveSlice;

    QColor meterLow;
    QColor meterMid;
    QColor meterHigh;
    QColor meterClip;

    // Search query low-noise syntax highlighting
    QColor syntaxPrefix;
    QColor syntaxOperator;
};

struct ThemePack
{
    QString name;
    QPalette palette;
    ThemeTokens tokens;
};

QStringList availableThemes(const QString &directory);
ThemePack loadTheme(const QString &directory, const QString &id, QString &error);
// A two-ink sheet for desktops that report a high-contrast preference: solid
// fills, one-pixel full-strength borders and no tone that depends on subtle
// blends. It ignores the desktop palette on purpose, because Qt only supplies
// one on Windows; black-on-white is chosen by the reported scheme direction.
ThemePack highContrastTheme(bool dark);
QString importTheme(const QString &directory, const QString &path, QString &error);
QString themeStyleSheet(const ThemePack &theme);

// The ink drawn on top of `fill`: near-black on light fills, white on dark
// ones. Callers get the pair that scores highest, not a luminance threshold.
QColor inkOn(const QColor &fill);
// `fill` pushed away from its ink until the pair reaches `minimum` contrast, so
// a brand colour can stay a fill without failing WCAG. When `ink` is given it
// receives the ink that belongs to the returned fill.
QColor legibleFill(const QColor &fill, QColor *ink = nullptr, double minimum = 4.5);

} // namespace somium
