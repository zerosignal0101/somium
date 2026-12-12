# Customization, Themes & Diagnostics

Open **File → Preferences…** (`Ctrl+,`) to configure Somium. Click **Apply** to preview changes in the live window without closing the dialog, or **Restore All Defaults** to reset typography, encoding, playback, workspace, and shortcuts while keeping your theme, path aliases, export presets, indexed folders, and favorites.

## Typography & CJK Shaping

Under **Preferences → Typography**:

- Set the UI font family, weight, size (in `0.5 pt` increments), row density (**Compact**, **Standard**, **Comfortable**), a dedicated numeric font (tabular figures for durations, sample rates, and sizes), and an ordered font fallback list.
- Select a **CJK Locale** (`System`, `Simplified Chinese`, `Traditional Chinese`, `Japanese`, or `Korean`) so Han glyphs in the file table and metadata inspector render with regional glyph variants via HarfBuzz shaping. For Simplified Chinese browsing, install a font such as Noto Sans CJK SC and select **Simplified Chinese**.
- A live four-row preview inside the dialog redraws immediately using the same rendering engine and row height as the file table.

## Workspace, Interface Language & Motion

Under **Preferences → Workspace**:

- Mirror and manage window/browsing preferences in one place: borderless window, tray residence, Escape-to-hide, folders sidebar visibility, separate waveform channels, default scan mode, background scan throttling, double-click audition, playhead retention, after-track mode, waveform snap mode, and metadata export headers.
- **Interface Language** — Switch between English and the shipped translations (Simplified and Traditional Chinese, German, Spanish, French, Japanese, Russian) at runtime; any untranslated strings fall back gracefully to English.
- **Motion** — Defaults to following the desktop animation setting (**System**), or pin to **Reduced** (disables meter decay animations and throttles transport/meter repaints to 10 Hz) or **Full**.

## Keyboard Shortcuts & Global Recall

Under **Preferences → Shortcuts**:

- Filter, rebind, clear, or restore defaults for transport, navigation, browsing, waveform, selection, extraction, metadata, and panel commands.
- Shortcut conflicts (duplicates, reserved list-navigation keys, or global-recall collisions) disable **Save** and **Apply** and show a banner across every Preferences tab with a **Review** button that jumps directly to the first conflicting row.
- **Global Recall** — Assign an optional system-wide hotkey (a key plus Ctrl, Alt, or Super/Win) to show or hide Somium from any application:
  - **Windows** — Registered natively.
  - **Linux (X11)** — Registered via X11 key grab.
  - **Linux (Wayland)** — Registered through the desktop Global Shortcuts portal (your desktop may ask for confirmation). If your compositor does not expose the portal, bind a custom desktop shortcut to `somium --toggle`.

Press `Ctrl+/` (**Help → Keyboard Shortcuts…**) at any time to view every currently active binding—generated dynamically from your profile so custom bindings appear immediately.

## Themes & Custom JSON Theme Packs

Open **View → Theme** to switch between:

- **Follow System Colors** — Tracks OS light/dark changes and high-contrast mode live without restarting.
- **Light** and **Dark** — Built-in high-contrast palettes (≥ 7:1 text and selection contrast).
- **Import Theme Pack…** — Install and activate a custom versioned JSON palette into your profile.

### Theme Pack Format

Colors use opaque `#RRGGBB` hex strings. You may also include an optional `tokens` override object. Somium merges overrides first and rejects any pack whose primary, secondary, or muted text falls below 4.5:1 on any surface, whose selected text falls below 4.5:1 on the selection background, or whose control outline (`border.control`) falls below 3:1. Filled controls automatically adjust contrast while keeping your accent hue.

```json
{
  "version": 1,
  "name": "Slate",
  "colors": {
    "window": "#171c23",
    "panel": "#10141a",
    "alternate": "#1c222a",
    "text": "#f1f4f8",
    "muted": "#aeb8c6",
    "selection": "#91c5ee",
    "selection_text": "#102331",
    "accent": "#8ac5f7",
    "outline": "#708299",
    "marker": "#d0a2f0"
  }
}
```

## In-App Help, Diagnostics & Maintenance

All reference and troubleshooting tools live under the **Help** menu:

- **Gestures and Legend** (`F1` or `Ctrl+Shift+/`) — Waveform gestures, browsing controls, format marks, search syntax, and active keys.
- **Keyboard Shortcuts…** (`Ctrl+/` or `Ctrl+F1`) — Live list of every bound shortcut.
- **Search Syntax…** and **What the Marks Mean…** — Direct jumps to the corresponding reference tabs.
- **Diagnostics…** — Displays the build, Qt/OS/platform versions, interface locale, active theme resolution, profile/cache paths, index size, current folder, and the last 2,000 log messages. Includes two one-click repair actions:
  - **Reset Library Index** — Cancels any running scan, deletes the SQLite search index and its journals, and rebuilds from your configured roots.
  - **Clear Caches** — Deletes waveform peak and folder-listing caches while preserving preferences, favorites, user tags, and the library index.
- **About Somium** — Shows version, build configuration, compiler/Qt/OS details, quick buttons to open or copy settings and cache folders, third-party licenses, and **Copy Details** for bug reports.
