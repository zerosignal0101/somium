# Somium

Somium is a local desktop audio player, sample browser, and search workbench for Windows and Ubuntu.

- [Technical specification](SPEC.md) defines the product behavior and milestone acceptance gates.
- [Development plan](docs/development.md) defines the repository layout, M0 work order, and verification approach.

## Build and run

Use CMake 3.25+, Ninja, C and C++20 compilers, a matching Qt 6.8+ SDK with Qt Widgets, Qt SQL's SQLite driver, and Qt Multimedia (`qtmultimedia`), and FFmpeg 6.1+ development libraries with the `libopenmpt` demuxer. On Ubuntu, install `libasound2-dev` for MIDI input and `libxcb1-dev x11proto-dev` for X11 shortcuts. CMake downloads pinned libebur128 and Signalsmith Stretch dependencies. It uses an installed HarfBuzz CMake package when available or builds the pinned HarfBuzz source.

On Ubuntu, install the Qt SDK's graphics development dependencies plus `pkg-config libavformat-dev libavcodec-dev libavutil-dev libswresample-dev libfluidsynth-dev libpipewire-0.3-dev libjack-jackd2-dev`. Install `ffmpeg` to run the generated format fixtures.

```sh
cmake --preset debug -DCMAKE_PREFIX_PATH="<path to Qt SDK kit>"
cmake --build --preset debug
ctest --preset debug
```

On Windows, use a Visual Studio Developer PowerShell and the matching MSVC Qt kit. For x64, run `vcpkg install "ffmpeg[core,avformat,avcodec,openmpt,swresample]:x64-windows" "fluidsynth:x64-windows"` and pass `"-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_INSTALLATION_ROOT/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows` when configuring. Put the Qt kit's `bin` directory on `PATH` before running CTest or the application.

Run `build/debug/somium` on Ubuntu or `.\build\debug\somium.exe` on Windows. The `release` preset writes to `build/release`. Keep the media, audio, and MIDI modules beside the executable, including the built Linux output modules.

On Ubuntu, choose an audio backend in **Preferences → Playback**. **Automatic** tries native PipeWire first and uses Qt Multimedia if PipeWire cannot open a route. **ALSA (direct)** opens a PCM such as `hw:PCH,0` and defaults to the first ALSA card. Use `aplay -l` to list hardware playback devices. **JACK** uses the running server's sample rate and connects its output ports to the first available physical playback ports. You can reroute them in the JACK graph. Explicit backend selections report setup errors in the banner above the workspace.

On Windows, keep `somium_wasapi.dll` and `somium_directsound.dll` beside the executable. **Automatic** tries WASAPI shared on the Windows default playback device and uses Qt Multimedia if native setup fails. **WASAPI exclusive** requests direct access to that device and prefers the source sample rate. If Windows denies access, release the device in the other application, enable exclusive access in Windows sound settings, or choose shared mode. **DirectSound** offers a stereo PCM 16-bit compatibility path to the default playback device. Set `SOMIUM_AUDIO_BACKEND` to `wasapi-shared`, `wasapi-exclusive`, or `directsound` to override the saved choice on Windows.

To build **ASIO** support on Windows, obtain the SDK from Steinberg and pass `-DSOMIUM_ASIO_SDK="<path to unpacked ASIOSDK>"` when configuring. Keep `somium_asio.dll` beside the executable. Under **Preferences → Playback**, select **ASIO** and choose an installed driver. Somium plays through its first two outputs, or one output on a mono device. Set `SOMIUM_AUDIO_BACKEND=asio` to select it for one process and `SOMIUM_ASIO_DRIVER` to override the driver with its registry name.

The status bar shows the active backend. **Monitor → Audio Output Details…** shows the device or ports, sample rate, channel count, and any rate conversion or fallback. `SOMIUM_AUDIO_BACKEND=qt`, `pipewire`, `alsa`, or `jack` overrides the saved choice for that process. `SOMIUM_ALSA_PCM` overrides the ALSA PCM. The CMake options `SOMIUM_PIPEWIRE` and `SOMIUM_JACK` can disable the corresponding modules.

To audition `.mid` and `.midi` files, choose an `.sf2` bank on the **Playback** tab in **Preferences**. Automatic mode looks for `default-GM.sf2` beside the executable and then for the system General MIDI bank on Ubuntu. Install `timgm6mb-soundfont` on Ubuntu to supply a system bank. The metadata inspector shows track details and cue labels even before a bank is configured.

Choose a folder in the tree or type its path. The path strip keeps the folder history: **Back** and **Forward** (`Alt+Shift+Left` / `Alt+Shift+Right`) step through the folders you visited, **Up One Level** (`Alt+Shift+Up`) walks to the parent, and the breadcrumb jumps to any ancestor, folding the leading segments behind an ellipsis on a deep path. Click the empty end of the breadcrumb (or double-click it, or press `Ctrl+L`) to type a path instead, and the clock button reopens recently visited folders. **Include subfolders** lists files recursively. Press `Ctrl+F` for the local filter. Try `ext:wav -music` or `desc:"metal scrape" hz:>=96000`. **Dim Nonmatches** keeps the folder context visible. Press `Down` to audition the first match, use the arrow keys to move between matches, and press `Tab` to return to the search box. Right-click a table header to manage columns, apply a preset, or open **What the Marks Mean…**, which decodes the mark in front of every name: its shape is the channel count and its fill is the media family. The same legend is in **Help → Gestures and Legend** (`F1`), beside every mouse and key gesture the window relies on. Two letters of a field name open the completion list; `Ctrl+Space` lists all of them, and the **Fields** menu under an empty filter inserts one. `Shift`-right-click a row for the desktop file manager’s own menu.

Choose the folder scan mode from the status bar. **Detail** lists basic fields first, then reads and caches tags in the background. **Cache** opens the saved snapshot for the folder and recursion setting. Use **Refresh** to populate or update it. **Bullet** reads names and filesystem attributes for deep folders. Use **Refresh Selected Metadata** to inspect specific files or **Rescan Folder and Metadata** to re-read every file. The menu labels each mode with the sentence that says what it reads, and **What the modes mean…** collects all three. The same menu can pause or throttle folder and index workers. While an index refresh or a waveform analysis runs, the left side of the status bar names the task, shows a progress bar, and reports the indexed file count when it finishes.

Press `Ctrl+K` to search across indexed folders. The search bar names the visible range and the total (`1–500 of 2,314`) and its tooltip gives the page number, while the status bar reports the whole result set. Right-click a folder in the tree to add it to the index or to Favorites; member folders carry a small badge in the tree. **Index Folders** shows how many roots are indexed and holds the acoustics and refresh switches. The SQLite index keeps cached metadata when a root goes offline. Try `(laser | plasma) impact` or combine **Facets** for channels, format class, duration, sample rate, and description. Use **Saved Searches** to store or reopen the current query and its facets.

Offline results can still be searched, inspected, and exported as metadata. When a recognized volume returns, Somium refreshes the affected results and uses its new mount path if it moved.

Use **Edit User Tags** from the file menu for the current selection, then search with `tag:"Foley Kit"`. Somium also infers keywords from filenames, folders, descriptions, and duration. Enable **Analyze Acoustics for Similarity Search** in **Index Folders** to search for keywords such as `tag:bright` or use **Find Similar Sounds** from a file’s context menu or **View → Find Similar Sounds** (`Ctrl+Shift+S`). The command no longer hides until the index is ready: when the folder is not indexed or acoustics are off, it offers to add the folder and analyze it in one step, then runs the search.

Open **Selection → Instant Mapping** to audition files or temporary slices from the keyboard or a MIDI controller. Choose a MIDI input and first note in the mapping window, which stays open beside the main window so gain, transport, and slice edits remain available; its slice list follows your edits. The displayed letter keys and MIDI notes work while the mapping window has focus.

### Theme packs

Choose **View → Theme → Import Theme Pack** to install and apply a JSON palette. Use the following fields. Colors are opaque `#RRGGBB`. Somium merges the palette with any optional `tokens` object first and then rejects the pack unless primary, secondary, and muted text clear 4.5:1 on every surface, selected text clears 4.5:1 on the selected background, and the control outline (`border.control`, 3:1) stays visible. Filled controls such as the checked buttons and the clip badge keep the accent hue but are deepened until their ink clears 4.5:1.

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

Click an audio file to audition it. Supported formats include WAV, AIFF, FLAC, MP3, Ogg/Vorbis, Opus, AAC/M4A, ALAC, WavPack, APE, TTA, WMA, DSF and uncompressed DFF, and MOD, XM, IT, and S3M tracker modules. Somium can also audition the audio stream in MP4, MKV, and WebM files. **Playback → Double-click to Audition** changes the mouse behavior. The waveform supports click-to-seek, a time tooltip, and separate or merged channels. Use **Loop** to repeat the file or **Set A** and **Set B** to repeat a section. The transport's previous and next buttons step through the visible list and skip offline rows. The volume control responds to the wheel and resets with a middle click; the speaker button mutes playback without losing the fader position, and moving the fader unmutes. **Playback → After Track Ends** controls whether playback stops, advances, repeats the list, or shuffles.

The transport’s **Monitor** menu offers mono sum, L–R difference, mid/side monitoring, per-channel polarity, headphone crossfeed, and Dim with a saved −12 or −20 dB level. Enable **Direct Multichannel** when the file and output device have matching speaker layouts. **Solo Source Channel** auditions one channel. **Show Loudness Meter** displays momentary, short-term, and integrated loudness, loudness range, maximum true peak, and stereo phase correlation. The panel measures playback after monitoring and volume. Use **Reset Meter** to start a fresh measurement.

Open **Pitch / Speed** to change pitch in semitones and cents and set an independent playback speed. Scroll or middle-drag a value to adjust it. **Lock Across Files** keeps the settings when you switch files. **Apply to Exports** renders the current pitch and speed into crops, slices, and selection drag-out.

Click **Record Playback** while a track is playing to capture its rendered audio. Use the arrow beside the button to choose a folder or switch between 32-bit float WAV and 24-bit FLAC. The status bar shows the elapsed recording time and estimated file size while capture runs. Click **Stop Recording** to save, or let playback finish. Pause holds the recording until playback resumes. The saved file includes loop repeats and the active pitch, speed, monitoring, and volume settings.

Use the visualization picker to switch between Waveform, Spectrum, and Musical Spectrum. Drag the grip under the visualization to resize it; the height is remembered per channel, so a file with more channels opens tall enough for every lane instead of squeezing them together. Over the waveform, scroll to zoom horizontally, middle-drag to zoom vertically, `Shift`-scroll to pan, and `Shift`-drag to make a selection. Once zoomed in, the overview rail below the lanes shows the whole file with the current window on it: click or drag it to scroll, and the view pages itself while playback runs. Drag either edge of a selection to trim it; its bounds, length, and frame count appear in the chip at the bottom-left, and **Selection → Play Selection Once** (`Shift+Space`) auditions the range without looping. Use `Shift`-right-click to clear the selection or **Selection → Restore Previous Selection** to recover its previous bounds. `Alt`-click adds a temporary slice; drag a slice line to move it, right-click or `Delete` to remove just that cut, and `Ctrl+Z` to undo. **Edit → Undo** and **Redo** cover slice edits, batch-target removal, and saved-search changes; clearing all temporary slices, removing a batch target, and replacing or deleting a saved search ask for confirmation first. The header, ruler, and pointer readout share one clock format — `minutes:seconds` with as many fractional digits as the zoom resolves. The transport's `A` and `B` set the loop points (`A` and `B` keys), and the chips in the canvas can be dragged: either point moves on its own, and taking A again keeps an existing B. The **Selection** menu also provides snapping, selection looping, quick crop, and slice export, and **Waveform Gestures…** opens the reference at the canvas page. While `Shift` or `Alt` is held, the time tooltip names the gesture that modifier starts.

To extract a selection, drag its lower-right handle or choose **Quick Crop**. **Quick Crop to Folder…** lets you choose the destination. **Export All Slices** creates one WAV per segment in the source file's folder. **Selection → WAV Export Preset…** sets the encoding (16-bit PCM, 24-bit PCM, or 32-bit float), sample rate, channel layout (source, mono, or stereo), and whether to retain supported tags and cues. The default is 24-bit PCM at the source rate and channel layout, with metadata stripped. A successful drag keeps the generated WAV in Somium’s temporary directory so the destination can read it.

Open **View → Batch Targets** to pin a project folder or drive. Add a target, choose original-format copying or WAV conversion, and drag table rows or a folder tree entry onto it. Folder drops flatten supported audio files from subfolders. Use `{name}`, `{parent}`, and `{index}` in the naming template. Confirm a move to send each original to the system Trash after its output is verified. The queue survives relaunch. Select a stopped or failed job and use **Run / Retry** to resume it. **Remove** (or `Delete`) drops a waiting, interrupted, or failed entry and cleans up its staged output; while the queue runs the same button becomes **Cancel**, and the worker stops the job between files.

Launching Somium again recalls the existing window. Pass one or more file paths to open them in the table; Somium also switches to the first file's folder, so the rest of that folder is one click away. Pass `--toggle` to toggle a window when a tray icon is available. On Windows, Somium registers per-format file icons and a Default Apps entry under the current user account, so assigning it under **Settings → Default apps** gives each format its own icon. The **View** menu controls tray residence and opt-in startup at login. `Ctrl+Q` quits completely.

Run `somium --portable` from a writable installation to keep preferences, the library index, and caches under `SomiumData` beside the executable. Use the same `--portable` argument in any launcher for that profile. In GNOME or KDE, bind a desktop custom shortcut to the executable with `--toggle` to recall it. **View → Borderless Window** switches the application frame. In that mode the window still resizes from every edge and corner, drags by the blank part of the menu bar, toggles maximize on a double press there, and keeps a one-pixel themed outline so it stays separated from the desktop.

Before moving a profile between Windows and Ubuntu, add the corresponding library roots in **Preferences → Path Aliases**. For example, map `D:/Sounds` to `/media/Sounds`. On launch Somium remaps saved folders, including favorites, index roots, and batch presets, then reconciles the library using local paths.

Use **Favorites** above the folder tree to reopen saved folders; add or remove one from the folder tree's context menu. `F5` refreshes the list, `Shift+F5` rereads selected metadata, and `Ctrl+F5` rescans the folder and its metadata. The file table supports `F2` rename, `Delete` to move to Trash, and the standard cut, copy, and paste shortcuts. Use **File → Paste Files into This Folder** when the destination is empty. Paste runs through Batch Targets with collision-safe filenames and a retryable queue.

Open **File → Preferences** to configure UI and numeric fonts, weight, point size, row density, and the ordered font fallback list. The preview under the font fields redraws as you change them, using the same row height, numeric face, and CJK shaping as the file table. Select a CJK locale for Han glyphs in the file table and metadata inspector. For browsing with Simplified Chinese glyphs, install a suitable font such as Noto Sans CJK SC and select **Simplified Chinese**.

**Apply** saves without closing the dialog, so a font or density change can be checked against the live table. **Restore All Defaults** resets typography, encoding, playback, workspace, and shortcuts together while keeping the theme, path aliases, export presets, indexed folders, and favorites. A shortcut conflict disables Save and Apply and shows a banner at the bottom of the dialog on every tab, with a **Review** button that jumps to the first conflicting field.

In **Preferences → Shortcuts**, select an action to change, clear, or restore its key. Changes apply when saved and are stored in the current profile. The table covers the transport, file, and view commands plus **Loop Selection** (`Shift+L`), **Quick Crop** (`Ctrl+Shift+E`), **Record Playback** (`Ctrl+R` unless the desktop already maps that chord to Refresh), **Reset Waveform Zoom** (`Ctrl+0`), **Edit User Tags** (`Ctrl+T`), **Edit Embedded Metadata** (`Ctrl+Shift+M`), **Find Similar Sounds** (`Ctrl+Shift+S`), and the selection and slice commands. **Global recall** is optional and uses one key with Ctrl, Alt, or the system key. On Wayland, the desktop portal manages the assigned key and may ask for approval. If that portal is unavailable, bind `somium --toggle` in the desktop’s keyboard settings.

Select a file and press `F4` to open **Metadata**. The inspector reads stream properties, decoder tags, WAV-family RIFF INFO, BWF, iXML, Soundminer, and ACID tags, and Apple Loop fields from AIFF. Apple Loop transients appear on the waveform with cue markers. Set a global or folder-specific fallback on the **Metadata** preferences tab for ambiguous legacy tags. Double-click a value to copy it, or press `Ctrl+C` to copy selected fields with their names. `Alt`-click a searchable value or choose **Search for This Value** in its context menu to add it to the current query.

In the file list, right-click to copy the cell, copy one file's metadata, or copy or export selected rows as TSV, CSV, JSON, or Markdown. `Ctrl+A` selects the current matches. `Ctrl+Alt+C` defaults to copying the visible columns as TSV in table order.

Open **Preferences → Metadata → Metadata Export Presets** to save an ordered field set or a custom template. For a field set, choose a format and enter keys such as `file_name, hz, description, full_path`. Leave the field set empty to use the visible columns. A template such as `{file_name} | {hz} Hz | {duration} s | {description}` renders once for each selected file. Missing values render as empty text. Use `{{` and `}}` for literal braces. Find them under **Batch Copy Metadata** and **Export Metadata…** as `Preset · name` entries, or select a **Quick copy** preset for `Ctrl+Alt+C`. The batch and export submenus list each format once per scope, labelled `TSV · Visible Columns` and `TSV · Technical Fields`, instead of nesting a scope menu inside the format menu.

**Preferences → Workspace** collects the window, layout, and browsing switches that also appear in **View**, **Playback**, **Selection**, and the status-bar scan menu: borderless window, tray residence, Escape-to-hide, folders sidebar, separate channels, scan mode, throttling, double-click audition, position retention, after-track mode, snap mode, and export headers. Those menus keep their one-click items and end with an **… Settings** entry that opens this page.

Right-click a column header and choose **Manage Columns…** to search all 92 fields by name or group, tick the visible ones, or use **Show All** and **Hide All**. The header menu keeps its group submenus and the Folder, Path, and Sound Effects presets, and **Reset to Default** restores the six-column layout.

CTest covers startup, IPC, rendering, locale-specific glyphs, metadata, decoder fixtures, waveform caching, filtering, and batch recovery. The [development plan](docs/development.md) records qualification results and open gates.
