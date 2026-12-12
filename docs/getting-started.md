# Getting Started & Browsing

## Workspace Layout

Somium's main window is organized into four regions:

1. **Header & Visualization** — Shows the active file name, technical summary (sample rate, channels, bit depth), tabular playback time, and the Waveform / Spectrum / Musical Spectrum canvas with peak meters.
2. **Transport Bar** — Playback, track stepping, full-track and A–B looping, Monitor menu, Pitch / Speed controls, Record Playback, volume slider (wheel to adjust, middle-click to reset, speaker icon to mute without losing level), and clipping indicator.
3. **Browsing Workspace** — Collapsible **Folders Sidebar** (`Ctrl+B`) with **Favorites** and **Saved** searches on the left, the filter/search bar and path strip above the virtualized **File Table** in the center, and collapsible docks (**Metadata** via `F4` and **Batch Targets** via **View → Batch Targets**).
4. **Status Bar** — Displays visible/total file counts, active background work with progress, the active audio backend, and the folder scan mode selector.

Window geometry, sidebar width, and docked or floating panel positions are restored automatically across launches.

## Navigating Folders

- **Folder Tree** — Expand directories in the sidebar; indexed roots show a small badge. Right-click any folder to add or remove it from **Index** or **Favorites**.
- **Breadcrumb & Path Strip** — Click any ancestor segment to jump directly to it. Deep paths fold leading segments behind an ellipsis. Click the empty tail of the strip (or double-click it, or press `Ctrl+L`) to type a path directly.
- **History & Recent Folders** — Step backward/forward through visited folders with **Back** (`Alt+Shift+Left`) and **Forward** (`Alt+Shift+Right`), jump up with **Up One Level** (`Alt+Shift+Up`), or click the clock button to reopen recently visited folders.
- **Subfolders** — Enable **Subfolders** to flatten all supported files in nested directories into one searchable list.
- **Favorites** — Pin frequently used folders via the folder tree's context menu and reopen them from **Favorites** above the tree.

## File Table & Name-Column Marks

Each file name is preceded by a mark encoding two independent properties:

- **Shape** — Channel count (Mono, Stereo, Multichannel, Stems, or Unknown).
- **Fill pattern & color** — Media family (Lossless, Lossy, MIDI, Video audio, or Special/Tracker/DSD). The pattern carries the family independently of color, and dimmed or offline rows drop color completely.

Open **Help → What the Marks Mean…** or right-click any column header to view the visual legend at any time.

### Mouse & Keyboard Interactions

| Action | Behavior |
| --- | --- |
| Click a row | Audition the file (clicking the currently playing row keeps its position). |
| `Ctrl+Click` | Change selection without starting playback. |
| Double-click | Start or restart playback (**Playback → Double-click to Audition** swaps single- and double-click). |
| Right-click | Open Somium's file actions menu. |
| `Shift+Right-click` | Open the desktop file manager's native context menu. |
| `F2` / `Delete` | Rename the file or move selected files to the system Trash. |
| `Ctrl+X` / `Ctrl+C` / `Ctrl+V` | Cut, copy, and paste files. Pasting runs through **Batch Targets** with collision-safe naming and retry support. Use **File → Paste Files into This Folder** when the destination list is empty. |
| `F5` / `Shift+F5` / `Ctrl+F5` | Refresh the current folder, re-read selected files' metadata, or rescan the folder and all metadata together. |

## Folder Scan Modes

Choose a scan mode from the status bar's right-hand menu:

- **Detail** *(default)* — Lists file names and filesystem attributes first, then reads and caches embedded metadata in the background.
- **Cache** — Opens the saved snapshot for the current folder and subfolder setting immediately. Use **Refresh** (`F5`) to update changed entries.
- **Bullet** — Reads only file names and filesystem attributes for very large or slow directories. Use **Refresh Selected Metadata** (`Shift+F5`) or **Rescan Folder and Metadata** (`Ctrl+F5`) when you need tags.

The same menu lets you **Pause Background Scans** or **Throttle Background Scans** for both folder and index workers, and opens **What the modes mean…** for a quick summary.

## Single Instance, Tray Residence & Window Frame

- **Single Instance** — Launching Somium while it is already running brings the existing window forward. Passing one or more file paths opens them in the table and switches to the first file's folder.
- **Tray Residence** — Enable **View → Keep running in tray** to hide the window on close instead of exiting, and **View → Escape hides window** to hide with `Esc`. Enable **View → Start with system in tray** for opt-in login startup. Use `Ctrl+Q` (**File → Quit Completely**) to exit completely and save the session.
- **Borderless Window** — Toggle **View → Borderless Window** to remove the native title bar while keeping full edge/corner resizing, dragging by the empty menu-bar area, double-click maximize, and a 1 px themed outline.

## Command-Line Options

```sh
somium [options] [files…]
```

| Option | Description |
| --- | --- |
| `--toggle` | Toggle visibility of the running instance (useful for desktop global shortcut bindings). |
| `--start-in-tray` | Start minimized to the system tray when a tray host is available. |
| `--portable` | Store preferences, index, and caches in `SomiumData` beside the executable. |
| `--profile-dir <dir>` | Use an isolated profile directory (mutually exclusive with `--portable`). |
| `--version` / `--help` | Print version or command-line help. |

## Profile Locations, Portable Mode & Path Aliases

By default, Somium separates settings from disposable caches:

- **Windows** — Settings in `%APPDATA%\Somium`, caches in `%LOCALAPPDATA%\Somium`.
- **Ubuntu** — Settings in `~/.config/somium` (`$XDG_CONFIG_HOME/somium`), caches in `~/.cache/somium` (`$XDG_CACHE_HOME/somium`).

Run `somium --portable` from a writable folder to keep everything inside `SomiumData` next to the executable. Use the same `--portable` flag in any launcher targeting that profile.

### Sharing a Profile Between Windows and Ubuntu

Before copying or sharing a profile across operating systems, add corresponding library roots under **Preferences → Path Aliases** (for example, mapping `D:/Sounds` to `/media/Sounds`). On launch, Somium remaps favorites, index roots, recent folders, batch destinations, encoding overrides, and user tag paths to the current platform's paths using the longest directory-boundary match.
