# Development Plan

## Repository layout

| Path | Responsibility |
| --- | --- |
| `SPEC.md` | Product behavior, technical contracts, and acceptance criteria derived from PRD v1.0. |
| `CMakeLists.txt`, `CMakePresets.json` | Shared build entry point and Debug/Release presets for both operating systems. |
| `src/app/` | Executable entry point and application lifecycle wiring. |
| `src/audio/` | Float32 decoding, background waveform extraction, playback worker, and audio device module. |
| `src/library/`, `src/storage/` | Background folder listing, persisted startup state, and user preferences. |
| `src/metadata/` | Stream and tag inspection, legacy text decoding, and clipboard and file export. |
| `src/search/` | Shared query compiler, current-folder evaluator, and SQLite FTS5 multi-root index. |
| `src/platform/`, `src/ui/` | Desktop integration, virtual file table, and waveform drawing. |
| `tests/`, `tools/` | Repeatable desktop tests and opt-in measurement utilities. |
| `docs/` | Engineering decisions and development notes. |
| `build/` | Ignored local build outputs. |

The audio output module loads on first audition. The FFmpeg media module loads when a decoder, waveform, or metadata read needs it. The Windows and Ubuntu runtime libraries live with their matching modules.

## Commits

Use Conventional Commits with `type(scope): summary`, for example `feat(audio): add native PipeWire playback`. Include a `BREAKING CHANGE:` footer when a commit changes a public contract incompatibly.

## Milestone status

| Phase | Local implementation | Open acceptance work |
| --- | --- | --- |
| M0 | CMake presets and CI, single-instance IPC, tray recall, cached startup, physical-pixel waveform rendering, locale-aware type. | Native desktop and mixed-DPI qualification, presented-frame timing, and resident resource budgets. |
| M1 | Playback and waveform cache, folder browsing, table filtering, metadata inspection, and clipboard and file exports. | Native audio timing, high-density scrolling, and direct paste in the target spreadsheet apps. |
| M2 | Global index, offline metadata and volume identity, Detail, Cache and Bullet browsing, scan pause and throttling, shared query syntax, facets, saved searches, spectra, WAV and AIFF markers, SoundFont MIDI playback and markers, additional media formats, metadata export presets and templates, PipeWire, WASAPI shared and exclusive, DirectSound, favorites, refresh shortcuts, file actions, portable mode and path aliases, window decoration preference, configurable shortcuts, and global recall adapters. | Remaining format readers and professional tags, Windows audio endpoint qualification, physical hotplug and Windows volume qualification, and target desktop acceptance. |
| M3 | Source-frame editing, selection looping, snapping, slices, quick crop, WAV drag-out, Batch Targets, monitoring, loudness metering, direct output with source-channel solo, pitch and speed for playback and extraction, and ASIO, ALSA and JACK playback. | Native ASIO driver and hardware qualification, physical audio timing and speaker routing, DAW and Windows Batch Targets qualification, and the full EBU loudness test set. |
| M4 | Rendered playback recording, metadata write-back and verification, user and inferred tags, acoustic similarity, keyboard and MIDI trigger mapping, and theme packs. | Native recording and Windows metadata and MIDI qualification, physical MIDI controllers, and acoustic ranking on a real sound library. |

## M0 work order

| Order | Slice | Completion evidence |
| --- | --- | --- |
| 1 | **Baseline the desktop shell.** Add machine-readable monotonic timing events, a focusable search surface, and a small seeded cached-list fixture that restores the last directory and selection. Start CI configure/build/smoke jobs for Windows x64 and Ubuntu x64, and document native setup for the other supported lanes. | Release build publishes a cold-start timing sample for a usable cached view. CI launches the bootstrap on both OS families. |
| 2 | **Implement primary-instance ownership and recall.** Add user/session-private IPC, launcher forwarding, tray close/quit, geometry and focus restoration, and the opt-in autostart entry. | Cover simultaneous launch, stale endpoint recovery, `show`/`toggle`/`open`, tray loss and reappearance, desktop relaunch, and complete quit. Capture IPC handoff, recall, and resident resource measurements. |
| 3 | **Prove mixed-DPI rendering.** Add a waveform/ruler diagnostic canvas and exercise native Wayland/X11 and Windows scale changes. | Verify physical-pixel alignment and redraw as the window moves across monitors at different scale factors. Record screenshots and effective device-pixel ratios. |
| 4 | **Prove typography and CJK shaping.** Wire versioned font preferences, ordered fallback, locale selection, numeric styling, and legacy tag-decoding fixtures. | Confirm regional glyphs, ordered fallback, tabular timecode, and IME behavior with mixed Chinese, Japanese, Korean, and Latin text. Qualify an explicit shaping path if the Qt text path cannot carry the selected locale. |
| 5 | **Qualify supported M0 lanes.** Run the Release acceptance suite on target OS and display configurations. Check packaged startup with the intended runtime. | Record results against [the M0 gates](../SPEC.md#6-acceptance-gates), including resource budgets and any unsupported tray, activation or compositor behavior. |

The desktop shell restores a bounded file snapshot and then scans the folder on a worker. It forwards launcher commands over local IPC and includes tray residence and an opt-in login setting. The waveform surface aligns ruler and peak strokes to physical pixels. Preferences and the locale-aware file table and metadata inspector are implemented. Compositor presentation timestamps and physical desktop qualification remain open.

## Verification

- Run the nearest CTest preset after each change. Reserve real-device checks for frame presentation, native desktop integration, audio devices, and benchmark signoff.
- Record cold-start, recall, and handoff separately. Make timing events consumable by a runner and record the build, session type, workload, cache conditions, and raw samples. Maintain an opt-in Release benchmark path to avoid conflating shared CI noise with the product budgets.
- Build repeatable synthetic libraries of 100,000 rows for scrolling/filtering and 500,000 for indexed search. Use deterministic, redistributable payloads and include mixed-script metadata, legacy encodings, long audio, offline roots, and clipboard delimiter cases as those features land.
- Treat display and platform integration as implementation risks during M0. Exercise Windows foreground activation, Wayland compositor behavior, and tray availability on real sessions before committing to deployment details. Confirm the Qt kit and minimum Windows build for ARM64 separately from x64 and qualify the bundled Qt runtime on both Ubuntu LTS releases.

### Startup and IPC measurements

Run this against a Release build from the desktop session being measured.

```sh
python3 tools/measure_startup.py build/release/somium
```

The runner starts ten fresh processes with a seeded one-row cache. It reports in-process elapsed time and external launch-to-observation time, which includes up to a polling interval under an idle scheduler. File-system caches may remain warm between trials. Record the build, hardware, OS, display backend, refresh rate, and scale alongside the JSON output before using the measurements for a milestone gate.

Use `--timing-file <path>` to record newline-delimited JSON for an interactive run. The primary logs `startup.cached_view_ready`, `ipc.received.*`, and `recall.paint_ready`. The launcher logs `ipc.acknowledged` with the send-to-ack duration in the `value` field, in nanoseconds. `recall.paint_ready` stops when the GUI finishes painting the window. The wake gate needs a native compositor presentation timestamp.

### Typography and metadata

Qt handles font selection, line layout, and editable text with native input methods. The table delegate supplies the configured BCP 47 locale to HarfBuzz for Han glyph substitutions on the display surfaces. The synthetic font fixture contains four distinct `locl` substitutions for each of `骨`, `直`, `关`, and `刃`. The test checks the glyph IDs for `zh-Hans`, `zh-Hant`, `ja`, and `ko` in a mixed-script line.

WAV metadata inspection reads bounded chunks on a worker. Tags with a Unicode BOM or valid UTF-8 retain their Unicode interpretation. Other bytes use the nearest configured folder fallback, the global fallback, or best-effort detection. Use a folder override when GBK and Shift-JIS can interpret the same bytes differently. The reader tests cover GBK, Shift-JIS, Latin-1, UTF-8, BOM-tagged UTF-16, folder inheritance, and RIFF INFO and BWF extraction.

### Local baseline

Debug and Release pass the offscreen CTest suite on Ubuntu 26.04.1 x64 with Qt 6.8.3. Xvfb exercise covers the X11 backend at 150% and 200%, plus close-to-tray, launcher recall, and tray loss with an isolated XEmbed test host. X11 at 150% also verifies opening the metadata inspector with F4 and copying a GBK title and numeric stream fields. Headless Weston exercises startup and launcher forwarding over native Wayland at 200%. The Xvfb Release startup sample with typography enabled recorded 76.9 ms p95 across ten fresh processes at 150%. Windows CI is configured for the hosted x64 lane. Signoff still requires the PRD's target systems, real display and tray hosts, and resident CPU and memory measurements.

### Workspace layout

The main window reopens with its frame geometry and its dock layout: which docks are open, which area or tab group they occupy, and where a floating dock sat. The dock state comes from the main window's own `saveState()` and the folder sidebar width from the browser splitter's state; both are bounded and stored in the session file next to the frame geometry. Preferences keep the folder sidebar and the Loudness and Pitch / Speed drawers, so those follow the profile rather than the session.

The dark sheet hides the platform title buttons, and a borderless window leaves a floating dock with no reachable close control, so each dock draws its own header with close and float buttons; the header still forwards dragging to Qt, which keeps redocking and double-click floating. The folder sidebar collapses from the table's directory strip or **View → Folders Sidebar** (`Ctrl+B`), and the splitter gives its width back to the table while collapsed.

An Xvfb run hid the sidebar, opened the metadata inspector, and floated it. A relaunch restored the hidden sidebar, the floating dock at its recorded position, and the main window at the size that run left behind. `app.typography` covers the session and preference round trip for the layout fields.

The path strip paints its own breadcrumb instead of a text field: each ancestor is a segment, leading segments collapse behind an ellipsis when the path outgrows the strip (and when even the marker would squeeze the leaf, the elided leaf stands alone), and the inline editor takes over on a click in the empty tail or on `Ctrl+L`-style typing. Visit history is per session and capped at 100 entries; the recent-folder shortlist (12 entries) lives in the session file and is remapped through the path aliases on load. Back, Forward, and Up are `Alt+Shift+Arrow` because `Alt+Arrow` already steps through waveform markers.

A borderless window paints a one-pixel outline (`border.floating`) in an overlay that ignores the mouse, and puts eight thin native-resize handles around the frame, so all four edges and corners call `QWindow::startSystemResize`. The menu bar's blank area starts a system move, and a second press within the double-click interval toggles maximize. The handles hide while the window is maximized or full screen. A visual check under Xvfb confirmed the outline, the crumb navigation, the recent menu, and the mute state; the native move and resize paths need a real window manager.

### First launch and empty states

A new profile opens the home folder, which often holds no audio. The table therefore stacks its view with a notice that names the state and carries the next action: an unread folder says it is reading, an empty one offers **Open Folder…**, **Include Subfolders** and, while no index exists, **Add Index Folder…**; a filter that hides every row offers **Clear Filter**; Global search distinguishes missing roots, an updating or unavailable index, no matches, and an index without readable audio. The canvas says no audio is loaded instead of painting an empty lane, the metadata inspector names the selection it waits for, and the batch dock replaces both blank lists with the control that fills them.

**Index Folders** now starts with an enabled **Add Index Folder…** command, so the first profile does not have to discover the folder tree's context menu. With residency on, the first close that hides the window posts one tray message naming the tray and **Quit Completely**; the `tray_hint_shown` preference keeps later closes quiet. An Xvfb run on an empty home folder captured the folder, Global, index-menu, inspector and batch notices.

### Background work and failures

One status-strip slot names the work that outlives a transient message, in the order recording, waveform analysis, clip export, metadata export, user-tag update, and index refresh. The waveform supplies a real percentage because `extractPeaks` reports decoded frames; the cache-hit path leaves the bar busy instead. The recording writer reports accepted frames four times a second and the strip derives the elapsed clock and estimated size from the negotiated rate, channel count, and chosen depth. The canvas paints its own centred "Analyzing waveform…" notice, with the same percentage, until the first peaks arrive, so a long file no longer reads as an empty lane.

Failures do not share the transient line. `ErrorBanner` sits above the workspace, keeps the full diagnostic in a selectable label, and only Dismiss or another failure removes it. `showStatusError` routes playback, preference, export, recording, tag, index, and session failures there; the status bar keeps routine counts and confirmations. The theme test checks the banner fill against white ink in both built-in palettes.

Batch Targets adds **Remove** for waiting, interrupted, and failed entries and turns it into **Cancel** while the worker runs. An idle removal deletes the journal record, input manifest, and staged sibling. A running removal writes an `id.cancel` sidecar; the worker tests it before each job and between files, then deletes the entry and its staging file. `app.batch` removes a waiting entry, rejects a second removal, and consumes a cancel marker without leaving records or output behind.

## M1 playback

The built-in decoder streams integer PCM and IEEE float WAV-family data. The lazy media module covers FLAC, MP3, Ogg/Vorbis, Opus, AAC/M4A, AIFF, and WavPack. Both paths return interleaved float32 PCM at the source rate. The playback worker applies layout-aware downmixing, gain, and device-rate conversion when required. Qt Multimedia supplies the initial desktop output adapter. Waveform extraction uses a separate low-priority worker and keeps up to 128 MiB of completed peak data on disk per profile. MP3 and raw AAC use a duration estimate until end of stream and decode forward from a known position for accurate sample addressing.

The automated audio fixtures check 24-bit and float decoding, channel order, sample offsets, gapless MP3 and Opus playback, per-channel peaks, and cache invalidation. `app.media` compares decoded PCM against generated FFmpeg fixture references. Run `build/release/somium_audio_test --output --media /path/to/ffmpeg` with a default audio output to exercise end-of-stream and A–B repeat. A Debug X11 WAV row click submitted its first block in 90.9 ms and created a waveform cache with the source checksum preserved. `playback.first_output_submission` stops at block submission. The PRD's 30 ms first-audible-output target remains open. Device-rate conversion currently uses linear interpolation.

### M1 folder search and metadata

The local filter evaluates implicit AND, phrases, exclusions, field qualifiers, Unicode case folding, and typed numeric comparisons and ranges. Hide displays matches. Dim retains the surrounding rows, and key navigation and `Ctrl+A` use the matches. It publishes name and filesystem matches using a precomputed snapshot and re-evaluates metadata-dependent queries when background tag reads finish. The table supports persisted visibility, column order, widths, and sorting.

Metadata copy and export use snapshots taken in table order. TSV and CSV preserve cell separators, quotes, and multiline text. JSON keeps typed values and represents unknown fields as `null`. Markdown escapes table separators and HTML-sensitive characters. The metadata fixture covers a 500-row export. Measure spreadsheet paste on the target desktop apps and qualify native playback before M1 signoff. M2 adds global search and the rest of Player coverage. M3 and M4 add extraction, monitoring, batch workflows, and verified write-back.

The Linux verification used Xvfb at 150% for keyboard-driven selection and clipboard copy. Calc imported the resulting TSV as 500 data rows and four columns, including a filename with Chinese characters, a comma, quotes, a tab, and a newline. This exercised the clipboard and the import path. Direct paste in the target spreadsheet apps still needs qualification. An isolated PulseAudio sink at 44.1 kHz completed WAV and 48 kHz MP3 playback and A–B repeat. The 100,000-row Release filter fixture took 2.71–2.86 ms across three runs for one query and proxy update. A ten-process Release cached startup sample under Xvfb at 150% recorded a 94.5 ms p95.

A Release Xvfb session at 150% on an i7-12700K with a synthetic X11 tray owner measured 50,592 KiB RSS, 36,733 KiB PSS, and 0.75% of one CPU over 12 seconds while hidden. IPC receipt to GUI paint-ready took 2.94 ms. The resident budgets remain open and recall still needs compositor presentation timing.

### M2 indexed search

Global search stores source paths and cached tags in a per-profile SQLite database. It uses FTS5 trigrams for candidate retrieval and verifies candidates with the same parser as the folder filter. The index handles overlapping roots, retains cached files from offline roots, and reuses metadata when the file size, modification time, and encoding preference match. Folder and file notifications schedule background reconciliation. Watch coverage is capped at 8,192 directories and periodic reconciliation covers unmonitored paths. A directory watch already reports entries being added, removed, renamed, and rewritten inside it, so the budget is no longer split with a per-file watch; spending it on files halved the reach of any library past a few thousand files and pushed it into reconciliation early. Global results page in groups of 500. Facets, saved queries, and field completion share the same parser.

The status-bar scan menu applies Detail, Cache, or Bullet to folder browsing and controls background pause and throttling for folder and index workers. Detail publishes names and basic attributes first, then reads metadata and atomically stores a snapshot keyed by folder and recursion. Cache uses that snapshot for browsing, inspection, and export when fields are available. Refresh enumerates the folder and reuses rows whose file attributes and metadata settings still match. Rescan Folder and Metadata forces fresh tag reads. Bullet defers whole-folder metadata reads, and explicit selected-file inspection and metadata actions are available in all three modes.

The search fixture checks pause and resume, recursive snapshot isolation, reuse and forced rereads, and 96 kHz TSV export after the source file is removed. An Xvfb session exercised all three modes, persistent throttling, and F5 refresh deferred until resume. A separate Release Xvfb run on the i7-12700K published 100,000 Bullet rows in 431 ms from the cached-view-ready event. The synthetic tree used 100 directories of empty WAV-named files on ext4/NVMe. Bullet created no folder metadata database in that run.

The folder sidebar answers `hasChildren()` for every painted row, so listing a directory there used to run a scan on the GUI thread and freeze the window whenever a disk had spun down or a share had stopped answering. Unknown folders are now probed on a two-lane `QThreadPool`: the row answers optimistically so the branch arrow appears at once, and repaints when the probe settles.

The folder view also carries its own `QFileSystemWatcher`, because it does not depend on the index. It watches the browsed folder and, for a recursive listing, the subfolders that listing returned (512 paths). A change other applications make debounces for 250 ms and then rescans, which is what makes an external add show up in an unindexed folder and in Cache mode as well. An Xvfb run browsed a recursive fixture folder, copied a WAV into one of its subfolders, and recorded a second `library.scan_finished` carrying the new row count.

Root locations use filesystem UUIDs on Linux and volume GUIDs on Windows when available. The profile keeps the identity and the volume-relative folder independent of the index. An unchanged network share keeps a stable identity where the platform supplies a remote source. Cached offline rows remain searchable and can be inspected or copied as metadata. The remount fixture verifies that another volume at the old path cannot overwrite those rows, that cached metadata exports the original sample rate, and that a remount restores access at the new path. A mount change during a scan discards that scan and schedules reconciliation.

Volume discovery reads the mount table and never stats a mount point to decide what is mounted. An over-mounted path keeps the layer with the highest mount id, which is the visible one, so the check stays in `/proc/self/mountinfo`. Remote filesystems take their identity from the server named in the mount source; kio-fuse uses the share path below its per-session mount directory; GVFS shares are listed by name under `$XDG_RUNTIME_DIR/gvfs`, which the mount table never shows. Windows adds mapped drives through `GetDriveTypeW` and `WNetGetConnectionW`, and the connections without a letter through `WNetOpenEnumW`, all keyed by the UNC path so a change of drive letter keeps the identity. The poll runs every 5 s and reads the mount table plus the GVFS names, so a mount that has stopped answering cannot hold up the poll.

In Xvfb on Linux, Somium recorded the filesystem UUID for an indexed folder and retained one searchable result when the folder was renamed away. The inspector showed the offline status and cached stream fields. Restoring the folder triggered reconciliation without a manual refresh. This exercised directory loss and recovery on a mounted filesystem. Physical removal and remounting still need native qualification.

Run `build/release/somium_search_test --benchmark-index` to seed and query a synthetic 500,000-row index. Five Release samples after the scan mode changes returned the first 500 hits in 3.53–4.52 ms at the worker boundary on the i7-12700K. In an Xvfb session at 150%, adding a WAV took 195 ms to reach the visible query results. Changing its sample rate took 193 ms to update the results. The desktop fixture used one indexed folder and two files. Record end-to-end latency on a real library and qualify both target desktops for M2 signoff.

### M2 PipeWire playback

Ubuntu opens the lazy `somium_pipewire` module on audition and negotiates packed float32 at the source sample rate. The playback worker accounts for pending and graph-buffered frames and waits for PipeWire's drain notification at natural end of track. The active backend is visible in the status bar. **Monitor → Audio Output Details…** shows the linked node and negotiated stream format. `SOMIUM_AUDIO_BACKEND=qt` selects the Qt Multimedia path, which also handles automatic backend setup failures. Sinks are listed for **Output device** from one registry round trip, and a stream asks for its chosen node by name; when the server substitutes the default because the name is gone, the route fails with that reason instead of playing to the wrong interface.

On a private PipeWire 1.6.2 graph, `somium_audio_test --output` passed stereo playback, end of track, loop, one-shot, pitch and speed, and pause/resume during recording. The 5.1 fixture passed direct output, LFE solo, and return to stereo for L–R monitoring. `pw-dump` showed Somium's native stream and its six port positions. Changing the default between synthetic sinks preserved playhead progress and switched between stereo and direct 5.1 according to the linked sink's layout. Forced Qt and automatic fallback with a missing PipeWire remote both played the one-shot fixture through the private PulseAudio-compatible server. Xvfb showed the active PipeWire status, and a separate monitor capture confirmed the sink received audio. The module was absent from the process before audition, and the playback streams disappeared from the graph on exit. Physical latency and device hotplug remain open.

### M2 Windows playback

Automatic mode tries WASAPI shared first each time it opens an output. Explicit shared or exclusive WASAPI uses the default Windows render endpoint and reports endpoint and format errors. A matching surround layout can play directly. The DirectSound option uses a stereo software buffer and the Windows default playback device. Each module loads on first use and requests a route reopen when it detects a default playback device change.

The x64 modules and playback integration cross-compile with MinGW and Qt 6.8.3. In Wine 10 on a private PipeWire graph, WASAPI shared submitted and drained 24,000 stereo float frames at 48 kHz. DirectSound submitted and drained 88,200 stereo PCM16 frames at 44.1 kHz across buffer wraparound. Both passed pause, resume, and stream reopen checks and produced a monitor capture near −16.5 dBFS. DirectSound also passed a clip shorter than its prefill threshold. The backend gives the downstream mixer 100 ms to finish after the DirectSound play cursor consumes the last frame. Both backends delivered the playback worker's short one-shot slice to the capture sink. The Wine endpoint rejected WASAPI exclusive with `0x8889000e` (`AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED`) and Somium showed the recovery instructions. All 18 Linux CTests passed in both Debug and Release. Native Windows output, sample continuity, default-device changes, and exclusive access on hardware remain open.

On a Windows system with an active default output, run `somium_audio_test.exe --windows-output wasapi-shared`, `somium_audio_test.exe --windows-output wasapi-exclusive`, or `somium_audio_test.exe --windows-output directsound`. Each command verifies the selected backend, a short one-shot slice, and its final playhead position.

### M2 metadata and markers

Metadata preferences store named export presets and the format or preset for `Ctrl+Alt+C`. Presets can export an ordered field set using the built-in formats or render a plain-text template for each selected row. The metadata fixture verifies literal braces, Unicode, missing values, cached offline fields, ordered TSV columns, and writing a template to a text file. An Xvfb run created a named template through Preferences, assigned it to quick copy, and compared the clipboard bytes for two WAV files with Unicode and punctuation in their descriptions. All 17 CTests passed in Linux Debug and Release.

WAV inspection reads BWF time reference, UMID, coding history and loudness fields when present. It also maps iXML project, scene, take, speed, and track names into the metadata inspector. WAV cue labels and AIFF markers appear on the waveform. `Alt+Left` and `Alt+Right` jump to the previous and next marker.

Standard MIDI Files render through a lazily loaded FluidSynth module into 48 kHz stereo float32. The parser supports formats 0–2, tempo changes, SMPTE timing, track details, markers and cue points. Format 2 patterns audition in file order. Each sequence includes a half-second release tail. The waveform and acoustic caches track the SoundFont revision. MIDI metadata can be read without loading the renderer or a bank.

The MIDI fixture generates two SoundFonts and checks timeline conversion, invalid input, seeking, cache separation, and WAV extraction without changing the original MIDI bytes. Both local build presets passed. A Linux Xvfb session used the installed TimGM6mb bank to audition a file into an isolated 48 kHz PulseAudio sink. Its waveform showed two markers, and `Alt+Right` jumped to the first. The FluidSynth package logged initialization diagnostics during successful output. Windows rendering and physical audio devices remain unverified.

The decoder fixtures also exercise ALAC, TTA, WMA, and audio streams in MP4, MKV, and WebM. Stereo DSD64 fixtures in DSF and uncompressed DFF verify PCM samples, seeks, metadata, and waveform length. DSF reports its declared audio length before decoding and excludes final block padding. The inspector reports one-bit source depth and the PCM decode rate. Higher-rate and multichannel DSD and compressed DST still need qualification.

`app.media.ape_tracker` runs against the linked media module with no FFmpeg executable dependency. It checks APE sample values across compression frame boundaries, byte-exact playback seeks, exact length, waveform size, and Unicode APEv2 tags. The checked-in APE fixture contains 147,456 silent 16-bit stereo frames and two pulses. It was encoded with the Monkey’s Audio console at level 2000. Generated MOD, XM, IT, and S3M files exercise audible stereo rendering, repeatable seeks, metadata and waveform length. Tracker files use FFmpeg's libopenmpt demuxer, enabled explicitly in the Windows build configuration. Windows and physical devices need qualification.

The WAV inspector reads ACID tempo, root note, loop type, beat count and time signature. The AIFF inspector reads Apple Loop `basc` fields, derives tempo from beats and source length, and uses `trns` frame offsets to render and navigate transients alongside `MARK` cues. Explicit cues take precedence when a transient shares their source frame. `app.metadata` verifies both loop formats and malformed optional chunks. `app.search` checks that a WAV loop matches its tempo and root note in folder and global results.

Supported WAV Soundminer fields come from `SNDM` records and the legacy `SMED` XML wrapper. The readers keep BWF description alongside Soundminer description, bound input sizes, and omit artwork and waveform data. `app.metadata` verifies both wrappers, source-byte preservation, and malformed chunk handling. `app.search` verifies description lookup through the folder reader and global index. Commercial library samples, other Soundminer variants, ACID stretch markers, WaveLab extensions, and REX slices remain open.

`Alt`-click on an eligible inspector value appends the corresponding filter to the active search. The query fixture verifies literal quotes, backslashes, wildcard characters, and preservation of top-level OR semantics. In Xvfb, `Alt`-clicking the ACID loop's BPM produced `(name:acid | name:apple) bpm:123.5` and reduced the result list to the ACID file. An Xvfb Release run also auditioned an XM and an Apple Loop into a 48 kHz PulseAudio null sink. The Apple Loop waveform displayed eight transient markers, and `Alt+Right` moved the paused playhead to 1.000 s.

### M2 spectrum

The Spectrum and Musical Spectrum share a background FFT analyzer that uses the audio output sample rate. The analyzer combines energy across channels after transforming each channel, which keeps opposite-polarity stereo visible. The audio fixture verifies alignment from 32 to 192 kHz. An isolated 44.1 kHz PulseAudio sink also exercised spectrum capture while playing 48 kHz WAV and MP3.

### M2 file workflows and shortcuts

An Xvfb desktop fixture saved a folder favorite, renamed a WAV, copied it into an empty folder through the File menu, and moved the copy to the system Trash. The copy matched the source byte-for-byte. With Openbox, the Shortcuts preferences rejected a duplicate binding, applied a new Rename binding, and restored it on relaunch. A separate X11 fixture recalled a minimized window using the configured global chord. Headless Weston and a mock D-Bus portal exercised registration, activation, denial, and cleanup. Native Windows and production Wayland compositor qualification remain open.

The X11 preferences UI saved an alias from `D:/Sounds` to a test directory. After relaunch with a Windows-style session, the cached view and directory scan each found the mapped file, and the selected path resolved locally. The profile fixture also checks nested roots, a UNC share, and migration of favorites, index roots, destination folders, and encoding overrides. The reverse direction awaits native Windows qualification.

Debug and Release each passed all 16 CTests after these changes. A ten-process Release startup sample at 150% under Xvfb and Openbox on the i7-12700K measured 69.5 ms p95 from launch to observation of the seeded cached view.

### M3 waveform and extraction

Selections and slices use source-frame positions. The waveform requests finer peaks when zoomed in. Selection loops apply a fade of up to three milliseconds at each edge. Optional zero-crossing and transient snapping read the neighboring source frames on a worker.

Quick crop, slice export, and drag-out share a saved WAV/RF64 preset. Rate conversion and channel remixing use the lazy FFmpeg module. Exports round the duration up to a whole output frame and extend the selection's final sample to complete the resampler's filter without reading beyond the selection. The worker verifies the staged WAV before publishing an unused name. A canceled drag removes its staging directory. A successful drop keeps the extracted clip in the system temporary directory so a receiving application can copy or reference it; startup then sweeps the drop folders older than a day, so repeated drag-outs do not accumulate there. `app.clipdrops` covers the sweep and checks that a look-alike link is left alone.

Metadata retention covers supported textual tags, original little-endian BWF `bext`, selected iXML production fields, and WAV and AIFF cues in the selected range. BWF time references and cue offsets follow the exported frame grid. Original BWF loudness measurements are cleared and channel remixes discard original track names. Unrecognized chunks and container-specific metadata need dedicated support.

A Release Xvfb run used the Selection menu to crop and export three slices, then dropped the selection into Somium’s file table. The crop and dropped WAV both contained 25,696 frames of 48 kHz stereo 24-bit PCM. The slices covered all 102,576 frames and the source SHA-256 remained unchanged. A second X11 run saved a 44.1 kHz mono PCM16 preset in the dialog, relaunched Somium, and dropped the same range. The resulting WAV contained 23,609 frames and retained its Unicode title. The audio tests check anti-aliasing across blocks, conversion of a one-frame selection, channel remixing, BWF reference scaling, and tag/cue retention and stripping. Native DAW interoperability remains open.

Navigating a zoomed view no longer depends on zooming back out. `Shift`-wheel and a trackpad's horizontal axis pan by a fraction of the visible span; the canvas then reserves an overview rail out of the lane area (the canvas request height is unchanged) that draws the whole-file envelope, the current window, and the playhead, and click-drag inside it scrolls. During playback the view pages itself whenever the playhead leaves it, and pausing hands the view back. Selection bounds are adjustable by dragging either edge, the readout chip shows start, end, duration, and source frames, and `Shift+Space` runs one non-looping audition of the range. Temporary slices are dragged and removed individually by right-click or `Delete`. MainWindow owns the only `QUndoStack`: it turns slice snapshots into undo commands, and batch-target removal and saved-search changes share the same history, so **Edit → Undo** and **Redo** cover all three. Clearing every temporary slice, removing a batch target, and deleting or replacing a saved search confirm before they run. A and B store source frames, so a region shaped at sample level reaches the worker intact, and either chip can be dragged without disturbing the other. The ruler steps down to microsecond ticks and chooses label digits from the step, and the header, ruler tooltip, selection readout, and status messages share `ui/timeformat.h` so one clock format covers every surface. `tests/waveform_pixels.cpp` checks the pan, follow, edge-trim, slice, loop-point, and clock behaviour at every registered scale in addition to the physical-pixel invariants.

### M3 Batch Targets

The Batch Targets sidebar stores destination presets in the profile and runs jobs serially on a background worker. Each job captures the target settings at drop time. Folder jobs record a deduplicated input list so retries keep their naming indices. Copies preserve file bytes or use the full-file WAV exporter, including rate, depth, channel and metadata settings. Existing names receive a numeric suffix. Moves ask for confirmation and send each original to the system Trash only after the published output and original both pass verification.

The queue records staging, verified output, publication and completed-file checkpoints in the profile. An interrupted write restarts that file on retry. An interrupted publish can reuse a verified staged file or recognize an already-published output. `app.batch` exercises nested inputs, naming collisions, WAV conversion, checkpoint recovery, a modified destination that blocks a move, and a real Trash move on Linux.

An Xvfb run added a preset through the dialog and dragged a table row into it. The output was 94,242 frames of 44.1 kHz mono PCM16 with the Unicode title retained and the source checksum unchanged. A second Xvfb run killed Somium during a 256 MiB copy, relaunched it, and used **Run / Retry**. The queue cleared the abandoned staging file and published one byte-for-byte copy. Windows and removable-volume behavior still need native qualification.

### M3 Monitoring and loudness

The transport applies polarity, the monitor matrix or headphone crossfeed, Dim, and volume in that order. Headphone crossfeed uses a 700 Hz low-pass filter on the opposite channel. The playback worker advances crossfeed history and level measurements only for frames accepted by the sink, including partial writes. The loudness panel measures those accepted frames. It uses libebur128 for momentary, short-term, and integrated loudness and true peak. Loudness range samples the three-second window at 10 Hz and applies the Tech 3342 gates and percentiles to a bounded histogram. Phase correlation uses a rolling 400 ms stereo window.

Debug and Release passed the 14-test CTest suite. The audio fixture covers matrix routing, polarity, both Dim depths, crossfeed at multiple rates, EBU tone calibration, integrated gating, loudness range, and an intersample true peak. The optional output fixture passed with an isolated 44.1 kHz PulseAudio stereo sink. Through the playback worker, the −20 dB setting reduced measured integrated loudness and true peak by 20 dB, and L–R canceled an in-phase stereo signal. Qualification still requires the full EBU test set and native target devices.

The direct output option negotiates the source speaker layout with Qt. When the layouts match, playback preserves channel order and retains the soloed source channel in its original speaker position. The optional six-channel PulseAudio fixture verified a 48 kHz 5.1 route, solo of its LFE channel, and return to stereo for L–R monitoring. Capture of the sink's six-channel monitor verified the distinct level in each speaker and that only LFE remained during its solo. With a stereo endpoint the same source fell back to stereo and the soloed channel surfaced on both outputs.

The Release X11 desktop run saved the −20 dB Dim option and showed live momentary, integrated, true peak, and correlated stereo readings through the Monitor menu. An attempted download of the official EBU v5.0 fixture archive returned HTTP 403 from this host. The generated calibration fixtures remain available through CTest.

### M3 ALSA and JACK output

Playback preferences store an explicit Linux backend and one device name per backend. ALSA lists the playback PCMs of every card as `hw:card,device` and then the named PCMs from the configuration, opens the chosen one directly, prefers the source rate, and reports the PCM encoding and any conversion to a supported output rate. The field stays editable so an unusual ALSA name can still be typed. Direct multichannel requires the matching ALSA speaker map. JACK publishes float output ports to the running server and shows their current connections. It follows the JACK sample rate and supports mono and stereo routing. The process callback consumes a bounded lock-free queue, and the transport reopens output at the source position when the user changes backends.

The opt-in transport suite passed on a private 48 kHz JACK dummy server. A desktop audition of a 44.1 kHz WAV loaded the JACK module on demand, connected both channels to the server's playback ports, and produced a 48 kHz stereo recording captured independently from its JACK ports. Disconnecting one JACK port updated the route display and survived seeking. Switching JACK to ALSA and back while paused resumed at the selected source position.

`app.audio.alsa` checks all 2,168 float stereo frames of a one-shot audition captured by an isolated ALSA file PCM, including the boundary fades. A silent run on an idle Intel HDA digital PCM negotiated 44.1 kHz stereo S32, accepted 22,050 frames, paused and resumed, and drained successfully. All 18 CTests passed in Linux Debug and Release. End-to-end physical latency, ALSA multichannel hardware, and hardware hotplug remain open.

### M3 ASIO output

Set `SOMIUM_ASIO_SDK` to the unpacked Steinberg SDK to build the lazy `somium_asio` module. The module enumerates the registered drivers for the shared output device list, so preferences no longer read the registry themselves, and saves the selected registry name. The module negotiates sample rate, uses the driver's preferred buffer period, and reports the active driver and negotiated rate. A lock-free queue feeds planar driver buffers. Driver callbacks request reopen or latency updates on the playback worker.

The module, playback worker, profile storage, and preferences cross-compiled for Windows x64 with MinGW, Qt 6.8.3, and ASIO SDK 2.3.4. An isolated COM driver fixture in Wine 10 verified exact selection, missing-driver feedback, fallback from a requested 44.1 kHz source to the driver's 48 kHz, and pause/resume. The captured Float32 and PCM24 channels matched every nonzero sample in a 96,000-frame audition, a short clip, and the Playback worker's faded one-shot slice. In a separate run the fixture requested a reset during playback. The worker reopened the driver and reached the end of the two-second file. All 18 Linux CTests passed in Debug and Release.

Run `somium_audio_test.exe --windows-output asio` from a Windows build with the module and an installed driver. `somium_audio_test --output-devices <backend>` prints the list the module returns, which is how each platform's naming was checked against the system's own view. Native x64 and ARM64 drivers, hardware latency, speaker assignment, driver restarts, and device loss remain to be qualified.

### M3 Pitch and speed

Playback and extraction share an opt-in streaming Signalsmith Stretch processor. Playback keeps the playhead in source time and carries rendered frames forward on partial device writes. Live parameter changes restart output at the current source playhead. Export snapshots the controls before entering the worker and adjusts marker offsets for the rendered speed while preserving the BWF source start reference. Selections shorter than a millisecond use source samples with the requested duration.

The audio fixtures verify octave and cent shifts, independent speed, exact output frame counts, resampling a pitched export, cue offsets, and a one-frame export. The isolated 44.1 kHz stereo output fixture rendered a 400 Hz tone at approximately 800 Hz with a +12 semitone shift and advanced the source timeline at 200% speed. X11 interaction exercised wheel adjustment, middle-drag adjustment, and one-click reset.

### M4 Record Playback

The playback worker copies accepted output frames to a bounded queue. A separate writer encodes, flushes and verifies staging files at the negotiated rate and layout. Recordings publish to unused filenames in the chosen folder. FLAC quantizes to 24-bit. WAV preserves float32 samples. A playback-format change ends the current capture and reports the saved path when verification succeeds.

The audio fixtures decode stereo WAV and 5.1 FLAC and compare every sample, including positive full scale. They also exercise collision-safe publication, empty capture, and a recording that saves the available prefix after queue overflow. The opt-in `somium_audio_test --record-output` passed against an isolated PulseAudio sink. It verified a 400 Hz loop recorded near 800 Hz with octave shift, 175% speed, L–R monitoring with right polarity inverted, and −20 dB Dim. The test paused, resumed, and verified the source checksum. An X11 run started and stopped recording from the transport and produced a playable 48 kHz stereo float WAV. The opt-in `somium_audio_test --record-rf64` wrote more than 4 GiB, then verified the RF64 header, speaker layout, frame count, and decoded samples past the 4 GiB offset. Windows and physical devices remain to be qualified.

A second X11 run quit with `Ctrl+Q` while recording and verified the finalized 48 kHz stereo 24-bit FLAC and the unchanged source checksum.

### M4 Embedded metadata write-back

The file table and metadata inspector open **Edit Embedded Metadata**. One dialog covers the whole selection: each metadata format gets its own tab, and each field echoes the current value (or says the values differ) after a background read. Files whose format cannot be written are counted and named in the status bar instead of blocking the edit. Backups default to enabled and preserve the original bytes in a sibling `.bak`. **Verify Embedded Metadata** reports header problems from the file table. The transaction copies and hashes source bytes in bounded blocks, verifies the staged metadata and bytes, and performs a native same-directory replacement. The profile journal covers the active file. A restart resolves that file, and the user can submit any remaining files again.

The WAVE editor handles little-endian RIFF, RF64, and BW64. ID3 edits cover ordinary ID3v2.3 and ID3v2.4 text frames. WAVE INFO tags keep their own values. Native FLAC and Ogg edits preserve unrelated comments. An Ogg edit must fit its existing header page count so the audio pages retain their original sequence numbers and checksums. Ambiguous, malformed, or unsupported tag structures produce a per-file error. Linux uses a filename exchange on supporting filesystems. The Windows replacement implementation needs native qualification with NTFS, locked files, and recovery from partial replacement failures.

`app.metadata` exercises PCM, ancillary chunks, iXML extensions, embedded ID3, and compressed FLAC frame preservation. It kills the process during staging, before replacement, after replacement, while starting recovery, and after releasing the original. It checks recovery with and without backups and simulates an external write on both sides of replacement. `app.metadata.compressed` compares MP3 payloads and Ogg audio pages through Unicode edits and clear operations. An Xvfb desktop run edited a BWF description through the file menu, checked the saved tag with `ffprobe`, matched both decoded audio SHA-256 values, confirmed the backup matched the original, and exercised the read-only verification action.

On an Intel Core i7-12700K host running Ubuntu 26.04.1 with an ext4 NVMe workspace, `somium_metadata_test --write-large` edited 1,000 WAVE files with 24 MiB of patterned PCM each. The fixture mixed RIFF, RF64, and BW64, then independently compared each resulting audio SHA-256 and checked the written iXML field. `somium_metadata_test --write-rf64` verified a write over the 4 GiB boundary, including the sample bytes beyond that offset. Run the opt-in fixtures with a `TMPDIR` on a filesystem with at least 25 GiB free for the batch or 5 GiB for the RF64 fixture.

### M4 Tags and acoustic search

The profile keeps user tags in a separate SQLite database. A tag snapshot feeds both folder metadata and the cache key for indexed files. Assignments follow the file inside Somium: a rename and a Batch Targets move, including cut and paste, hand the tags to the new path before the original leaves the tree, and moving a file to the Trash drops its rows. A profile that moved between platforms rewrites the stored paths through its Path Aliases at startup. Tags survive rebuilds of the search index, and an external move still requires reassigning them at the new path. `app.usertags` covers folding, a repeated rename, the Trash cleanup, alias remapping, and refusal of a database from a newer build.

Filename tokens, descriptions, and duration generate virtual tags when metadata is inspected or indexed. Folder names do not: a bare word and `tag:` both stop at the file, and `parent:` or `path:` is the explicit way to search the folders above it.

Acoustic indexing is opt-in. It samples up to one second of decoded audio in bounded windows spread over seekable PCM or taken from the beginning of other formats. The descriptor contains eight spectral bands, spectral centroid, duration, sampled loudness, and a loop-boundary estimate for seekable PCM. Results rank by acoustic distance across the indexed candidates, with a stable path tie-breaker. This initial ranker scans the candidate set. Large-library latency and real-library ranking remain open.

`app.search` verifies user-tag case folding, Unicode, rollback of a failed batch, and parity between folder and index queries. The acoustic fixture uses three unnamed audio files and verifies similarity order, filtering, and retrieval by `bright`, `quiet`, and `loopable` tags.

### Profile storage

The session and preference documents carry a schema version. A file that cannot be parsed, or that a newer build wrote, is copied to `<name>.bak` before the reader falls back to the defaults, so the next save cannot destroy the only copy; `app.typography` covers both cases. The user tag database, the folder cache, and the library index stamp `PRAGMA user_version`. The caches refuse a newer schema with a message instead of a query error halfway through a scan, and the tag database refuses to rewrite a file that a newer build wrote.

### M4 Instant Mapping and themes

**Selection → Instant Mapping** maps up to 26 files or temporary slices in list order to letter keys and consecutive MIDI notes. The mapping window is non-modal and stays active beside the main window, so gain, transport, and slice edits remain available while it is open; its slice list follows slice changes for the playing file. Positive-velocity note-on events trigger one-shot audition. Starting a new sound replaces the previous audition. A triggered slice uses its source-frame range and short boundary fades. The session's standard playback mode returns with ordinary transport audition. Linux receives MIDI through the ALSA sequencer and Windows uses WinMM.

**View → Theme** applies the built-in Light or Dark palette, or imports a versioned JSON theme pack into the profile. `app.theme` verifies at least 7:1 contrast for the standard text and selection roles in both built-in palettes, import and reload, and rejection of a low-contrast pack. Validation runs on the merged tokens rather than the legacy palette, so an override cannot reintroduce unreadable text, and filled controls, error prose, and the control outline are derived to keep their own contrast. The pack format is documented in the README.

The opt-in `somium_audio_test --trigger-output` fixture played a slice through an isolated PulseAudio sink, with both track loop and selection loop enabled in the ordinary transport. The triggered playback stopped at the slice end. An Xvfb run triggered the first mapped file by keyboard and the second through a virtual ALSA sequencer port. A velocity-zero message produced no trigger. The same run switched to Dark, imported the README theme, and verified the saved theme ID and rendered colors.

### M4 Preferences surface and shortcut coverage

The preferences dialog now carries **Apply**, which saves and pushes the settings into the live window without closing, and **Restore All Defaults**, which resets typography, encoding, playback, workspace, and shortcuts in one step and keeps the theme, path aliases, presets, index roots, and favorites. The typography page draws a four-row sample with the same `Typography` instance the table uses, so family, weight, size, density, numeric face, fallback order, and CJK locale changes appear in place.

Shortcut validation moved from one page's label to `ui/shortcutconflicts`, a widget-free unit that resolves the effective keys and returns every reserved-key, duplicate-key, and global-recall collision with the commands involved. The dialog renders the result as a footer banner visible from every tab, names conflicts in the Shortcuts tab title, marks the offending rows, and disables Save and Apply until the field is corrected. **Review** selects the Shortcuts page, clears the filter, scrolls to the first conflicted command, and focuses its editor. `tests/preferences.cpp` covers default resolution, cleared fields, reserved keys, default-versus-override duplicates, and recall collisions, and runs as `app.preferences`.

Settings that previously existed only as menu check marks are mirrored on a **Workspace** page and applied through `applyPreferences`, which compares against the current state so an Apply followed by Save does not rescan the folder, rebuild the index, or reload the SoundFont twice. The menu items keep working and are resynchronized with signal blockers after the dialog writes the same fields. **View** is split into navigation, appearance, search, panels, markers, and window sections and ends with **Interface Settings…**; **Playback**, **Selection**, and the status-bar scan menu link to the matching pages.

The header context menu gained **Manage Columns…**, a searchable two-column dialog over all 92 fields with per-column checkboxes, a visible count, Show All and Hide All, and an Apply/Cancel split so a search does not commit changes by itself. Batch copy and export now list `TSV · Visible Columns`-style entries one level below the file menu, with saved presets as `Preset · name`, instead of a format menu nested inside a scope menu.

Loop Selection, Clear Loop Region, Clear and Restore Selection, Remove Slice, Quick Crop and its folder variant, Export All Slices, Reset Waveform Zoom, Edit User Tags, Edit Embedded Metadata, Find Similar Sounds, Record Playback, and the settings entries joined the configurable shortcut table with the defaults listed in the README. Record Playback's action is also added to the window so its chord fires outside the transport button. Its default is conditional: Qt maps Refresh to F5 on Windows and generic Linux, but KDE themes add Ctrl+R, so the chord is claimed only when the effective Refresh keys do not already contain it, and a fresh profile never opens with a conflict it did not create.

Debug built with CMake and the pinned Qt 6.8.3 toolchain, and all 19 CTests passed. Xvfb runs at 150% verified the preview rows, a seeded duplicate showing both conflicts on the Typography tab with Save and Apply disabled, the Workspace page, a saved sidebar change reaching the View menu and the live splitter, the filtered column manager over the BWF group, and the grouped View menu.

### M4 System appearance, pinyin and packaging

**View → Theme → Follow System Colors** resolves through `QStyleHints::colorScheme()` every time the theme is built, and `colorSchemeChanged` rebuilds it, so a desktop that flips at sunset needs no restart. The same entry also reads the high-contrast preference from the desktop (Windows `SPI_GETHIGHCONTRAST`, the appearance portal's `contrast` on Linux) and swaps in a generated two-ink sheet with full-strength outlines; `highContrastTheme()` is checked by `app.theme` for the same 7:1 floor as the built-in packs. **Preferences → Workspace → Motion** defaults to the desktop's answer (`SPI_GETCLIENTAREAANIMATION`, the portal's `enable-animations`, then GTK's setting), and can pin Reduced or Full. Reduced stops the channel meter's decay timer and throttles the decoder-driven transport and meter repaints to 10 Hz instead of the ~50 Hz frame cadence.

The interface catalogue lives in `translations/somium_zh_CN.ts`. `qt_add_translations` runs `lupdate` for the `update_translations` target and `lrelease` for every build, embedding the `.qm` under `:/i18n`; `app/localization` installs the catalogue that matches the profile language before the window builds its menus, and the preference can be changed at runtime. The catalogue is intentionally partial — 330 of 1313 messages are translated — and an untranslated message falls back to the English source; `app.i18n` loads the built `.qm` and asserts both a translated label and that fallback.

Bare latin terms also match the Mandarin reading of a value: full spellings (`changcheng`) and, from two characters up, initials (`cc`). `tools/generate_pinyin_table.py` turns pypinyin's per-character readings into a committed table with every reading per code point, so polyphones stay reachable from either pronunciation; the matcher walks characters with memoized states instead of building every syllable combination. `searchFile()` records once whether the name and the path hold a Han character, which keeps the projection off the 100,000-row filter path for latin-only libraries. The projection follows the field: a bare term reads the name, while `parent:` and `path:` read the path, so the initials of a folder name no longer answer a bare word. Phrase, pattern and fuzzy terms stay literal, and `app.search` covers full, initials, negation, quoting, tag matching, and the folder-initials case.

`install()` now ships the executable and the modules it loads beside it, plus the desktop entry, scalable icon and WavPack/True Audio/ReCycle MIME definitions on Ubuntu, refreshing the shared MIME and desktop caches. `QGuiApplication::setDesktopFileName("somium")` matches the entry so Wayland and the GlobalShortcuts portal share one identity. The Windows resource carries `VERSIONINFO` generated from the project version plus a manifest for long paths, per-monitor DPI, UTF-8 and Windows 10/11 compatibility, and the shell registration now covers every extension in the decode table (31), with new module and video icon families generated by `tools/make_icons.py`.

### Diagnostics and the command line

**Help → Diagnostics…** shows the build, Qt, OS, platform, interface locale, theme resolution, profile paths, index size and current folder, alongside the last 2000 logged messages. **Reset Library Index** cancels the running scan, deletes the index and its journals, and rebuilds; **Clear Caches** deletes the waveform and folder-listing caches and leaves tags, preferences and the index alone. `app/log` chains Qt's message handler, so the same lines still reach stderr and CTest while the window is open.

`--version` prints the project version. The harness switches (`--smoke-test`, `--timing-file`, `--exit-after-startup`) are hidden from `--help` but still parse, and on Windows the GUI-subsystem process attaches to the launching console before Qt starts, so `--help` and a bad argument are visible from cmd instead of vanishing. Debug built with CMake and the pinned Qt 6.8.3 toolchain; all 22 CTests passed, and `cmake --install` staged a prefix whose desktop file passes `desktop-file-validate` and whose MIME package passes `xmllint`.
