#pragma once

#include <QColor>
#include <QIcon>

namespace somium {

enum class TrayIconState
{
    Idle,
    Playing,
    Scanning,
};

enum class UiIcon
{
    Play,
    Pause,
    Stop,
    SkipPrevious,
    SkipNext,
    Loop,
    Record,
    Speaker,
    SpeakerMuted,
    Monitor,
    PitchSpeed,
    Waveform,
    Spectrum,
    MusicalSpectrum,
    Folder,
    Search,
    Global,
    Dim,
    Facets,
    Favorites,
    SavedSearch,
    Sidebar,
    Copy,
    SearchPlus,
    Check,
    Alert,
    Close,
    ScanDetail,
    ScanCache,
    ScanBullet,
    NavigateBack,
    NavigateForward,
    NavigateUp,
    Clock,
    WindowMove,
    WindowMin,
    WindowMax,
    WindowRestore,
    WindowClose,
    Float,
    Dock,
};

QIcon appIcon();
QIcon trayIcon(TrayIconState state, bool darkSurface = true);
QIcon uiIcon(UiIcon kind, const QColor &color, int size = 16, bool filled = false);

} // namespace somium
