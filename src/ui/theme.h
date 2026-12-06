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

    // Crisp 1px borders
    QColor borderSubtle;
    QColor borderStrong;
    QColor borderFloating;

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
QString importTheme(const QString &directory, const QString &path, QString &error);
QString themeStyleSheet(const ThemePack &theme);

} // namespace somium
