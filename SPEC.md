# Somium Technical Specification

Development baseline derived from the *Somium Product Requirements Document* v1.0, dated November 27, 2026.

Somium is a local desktop application for browsing, auditioning, and searching audio files. A folder tree, a virtualized file table, a large waveform, and a collapsible metadata inspector make up the primary workspace. Files remain in the user's directories. Somium stores configuration, cached metadata and waveforms, and search indexes locally. Accounts, online libraries, multitrack arrangement, and destructive waveform editing are outside product scope.

This specification assigns behavior and verification to milestones M0–M4. The PRD's technology options and illustrative shortcut and result examples inform the design decisions below. The [development plan](docs/development.md) tracks implementation and acceptance evidence.

## 1. Platform and architecture

| Area | Baseline |
| --- | --- |
| Supported desktop targets | Windows 10 and 11 on x64 and ARM64. Ubuntu 22.04 and 24.04 LTS on x64, covering GNOME on Wayland and X11 and KDE sessions. Use an application-supplied Qt runtime for supported installers. Validate deployment and minimum OS compatibility per target. |
| Implementation | C++20, CMake, and Qt 6.8+ Widgets. Use a Qt item model and delegates for the file table, and custom painting for waveform, ruler, and meters. Keep native platform integrations behind shared contracts. |
| Playback | Plan an on-demand libavformat/libavcodec decoder adapter and a 32-bit float PCM engine. Qualify each promised format with fixtures and use a specialized decoder or renderer where needed. Audio device setup, decoder loading, and plugin probing stay off the startup path. |
| Metadata | Normalize filesystem and decoder metadata into a typed record. Add bounded readers for professional chunks such as RIFF/BWF, iXML, cues, and supported Soundminer variants. Preserve original source bytes and track unavailable, unread, and failed fields. |
| Persistence and search | Plan SQLite with WAL, typed metadata columns, FTS5, and a trigram index. Use shared normalization for table filtering and indexing. Keep the database on a local disk and treat index and waveform caches as rebuildable. |
| Concurrency | GUI thread owns windows, interaction, and model publication. Bounded background workers handle enumeration, scanning, serialization, and peaks. The playback callback consumes prepared frames without file I/O, database calls, or UI locks. Use request generations to prevent late directory, playback, or search results from replacing newer state. |

| Capability | Windows | Ubuntu |
| --- | --- | --- |
| Window and native rendering | Per-Monitor DPI Awareness v2 | Wayland fractional scaling and X11 scaling |
| IPC and tray | Per-user named pipe and native notification area | User-private Unix-domain socket and StatusNotifierItem/AppIndicator where available |
| Audio | WASAPI shared first. Exclusive WASAPI and DirectSound compatibility in Player, ASIO in Pro. | PipeWire preferred, with PulseAudio and ALSA compatibility. Add qualified direct ALSA and JACK paths by the corresponding playback gates. |
| Monitoring and locate | `ReadDirectoryChangesW`, with optional USN acceleration. `SHOpenFolderAndSelectItems` for file selection. | `inotify`. `org.freedesktop.FileManager1.ShowItems`, with `xdg-open` for opening the containing folder when selection is unavailable. |
| Pro extraction drag-out | OLE with file-drop or delayed-rendered payload | X11 XDND or Wayland data transfer with URI lists and temporary extracted files |
| Storage and autostart | `%APPDATA%/Somium` for settings, `%LOCALAPPDATA%/Somium` for caches. Per-user startup item. | XDG config and cache directories, defaulting to `~/.config/somium` and `~/.cache/somium`. XDG Autostart. |

Configuration uses versioned UTF-8 JSON. M2 adds an explicit portable mode with configuration and caches under a user-writable directory, plus aliases for mapping library roots across systems. Keep playback session state and disposable caches separate from user preferences. Store the original filesystem path for display and file access. Search normalization never rewrites a path. Use native file identity where available for rename tracking and identify removable roots using stable volume identity plus a path relative to the volume.

Each path alias pairs an absolute Windows root with an absolute Ubuntu root. Apply the longest root match at a directory boundary when opening a migrated profile. Remap saved folders, destinations, encoding overrides, and session paths. Bind pending write and recovery jobs to their original filesystem paths.

## 2. M0 architecture foundation

### 2.1 Lifecycle, IPC, and startup

- The primary instance owns the tray and session. A secondary invocation forwards a validated, versioned local request (`show`, `toggle`, or `open` with absolute file paths) and exits after acknowledgment. Scope the endpoint and instance lock to the current user and desktop session. Serialize concurrent starts and recover stale endpoints only after verifying that there is no live owner. Resolve relative CLI paths against the launching process's working directory.
- With residency enabled and a usable tray, window close hides the window. `Esc` can be configured to hide it. Tray primary-click toggles the window, middle-click toggles playback where the host delivers the event, and the context menu provides Show and Quit Completely. `Ctrl+Q` exits and persists the session. If the tray disappears, keep a visible recovery path and exit normally on subsequent close until the tray returns. Autostart is opt-in and requests a silent tray startup, with a normal visible launch if the tray is unavailable.
- Recall restores the saved monitor and geometry, clamps to an available display when needed, and focuses search when the desktop grants activation. A desktop shortcut or launcher reinvocation provides a recall path in M0. M2 adds configurable global shortcuts. Use the desktop portal where supported on Wayland and document the desktop-managed binding for `somium --toggle`.
- Hiding releases waveform render resources and idle decoder buffers. An active playback session keeps the resources it needs. Retain the window, index connection, and a bounded search working set. Measure the resident budget in hidden idle state.
- Restore the last directory, cached visible rows, selection, and playback position without autoplay. A cache miss yields a responsive empty or loading state. Enumerate directories, reconcile stale rows, and load optional libraries in the background. Report missing paths and stale cache state while those operations run.
- Publish timing events for process launch, first interactive cached view, IPC receipt and acknowledgment, and first presented recall frame. Use frame-presentation evidence when measuring wake. Keep warm recall, IPC handoff, and process cold start as separate measurements.

### 2.2 Scaling and type

- Support 100%, 125%, 150%, 175%, 200%, and 250% with live monitor changes. Render icons from vector sources. Align waveform, ruler, and meter strokes using each window's effective device-pixel ratio, and rebuild size-dependent resources on scale changes.
- Persist UI font family, weight, size in 0.5-point increments, Compact/Standard/Comfortable density, a separate numeric font, and an ordered fallback chain. Apply tabular figures to numerical fields, falling back to the configured mono font where necessary.
- The shaping path must carry the configured `zh-Hans`, `zh-Hant`, `ja`, or `ko` language and respect the configured fallback order. Verify the actual glyphs in the mixed-script fixture, including `骨`, `直`, `关`, and `刃`. M0 must prove the Qt shaping path or qualify a language-aware shaping adapter for surfaces that require it.
- Metadata decoding preserves valid Unicode and accepts directory and global encoding preferences for legacy tags. Use the directory setting first for an ambiguous tag, then the global setting, then detection and a visible replacement fallback. Cover GBK, Shift-JIS, and Latin-1 fixtures. This decoding applies to tag bytes. File paths follow the platform's filesystem representation.

## 3. Player, browsing, and inspection

### 3.1 M1 Player MVP

- **PL-01–06, PL-09.** Decode WAV/BWF/RF64, FLAC, MP3, Ogg/Vorbis, Opus, AAC/M4A, AIFF, and WavPack to float32 PCM. Preserve sample rate through decoding. Perform required device rate conversion explicitly and apply a safe downmix for stereo audition. Support play/pause, stop, seek, full-track loop, A–B repeat, sequential/list loop/shuffle/play-one modes, hover-scroll dB volume, middle-click reset, peak metering, and clipping indicators. Persist the session and optionally retain the playhead across files, clamped to the new duration. Handle device removal and reopening without crashing.
- **WV-01.** Generate waveform peaks asynchronously and show progressive results, including for long files. Support separate or merged channels and configurable colors. Use a size-bounded LRU disk cache keyed by file identity, revision, peak algorithm version, and resolution. Draw a precise hover time and an independent live playhead.
- **BR-01–04.** Browse a folder or a flattened recursive view and use a virtualized table with persisted column visibility, widths, order, and sorting presets. A plain row click auditions by default, `Ctrl+click` changes selection without audition, a click on the currently playing row preserves position, and double-click restarts or starts playback. Offer double-click-to-play as a preference. Keep playing, focused, and selected states distinct. Normal right-click opens Somium actions, and `Shift+right-click` or a submenu opens native file-manager operations.
- **PRD §3.** The header shows playback state, filename, tabular time and technical summary with path and summary copy actions. The waveform sits above transport and the three-pane browsing workspace. Open or close the inspector with `F4` by default. Group file details, stream properties, tags, professional fields, and markers as those readers become available. Encode media category with color and channel topology with symbols. Maintain default text contrast of at least 7:1 and expose playback and selection states independently of color. The status area shows counts, size, cache/index state, and the active audio backend where available.
- **PRD §5.** Read filesystem attributes and basic stream properties (codec, sample rate, depth, layout, channels, duration, bitrate, and lossless status) and normalized tags available from M1 decoders. Deliver all four copy layers and built-in exports in M1. Expose absent or pending fields as such and allow eligible values to prefill a filter.

### 3.2 M2 Complete Player

- **PL-02, PL-10.** Qualify ALAC, APE, TTA, WMA/ASF, MP4/MKV/WebM audio tracks, DSF/DFF, SoundFont MIDI, and MOD/XM/IT/S3M. Provide WASAPI exclusive and PipeWire playback in addition to shared and compatible backends. Expose the actual output path and whether a different device, mode, or rate is needed when a requested mode cannot open.
- **WV-02–03.** Add FFT and note/octave spectra with sample-rate-aware scales. Parse and draw embedded cue and marker flags and guide lines for WAV, AIFF, REX, and MIDI. Provide previous/next marker navigation. Qualify support against format fixtures.
- **BR-05–07.** Add favorites, rename with recoverable input and playing position preservation, system cut/copy/paste and Trash, the refresh matrix (`F5` directory, `Shift+F5` selected metadata, `Ctrl+F5` full directory), and customizable keyboard and global shortcut flows. Include portable mode and a native or borderless title-bar preference.
- Save command remappings and the optional global recall chord per profile. Allow clearing a binding and restoring its default. Reject conflicting shortcuts and reserve the list's search, audition, and selection navigation keys. Global recall uses the native Windows registration, an X11 key grab, or the Wayland Global Shortcuts portal.
- **PRD §5.** Complete general ID3v1/v2 (including in WAV), Vorbis, MP4, APE, and WMA/ASF tag coverage with their relevant formats. Read RIFF INFO, RF64/MBWF, BWF `bext`, iXML and supported Soundminer chunks, including BWF description, originator/reference, timestamps, time reference, and UMID, plus iXML project, scene, take, track list, and FPS when present. Add custom export templates, reusable field sets, and metadata-to-search links for the expanded field set. Qualify extended ACID/Apple Loops, transients, WaveLab cues, REX slices, and MIDI track details across M2–M3.

### 3.3 Metadata copy and export

| Layer | Behavior |
| --- | --- |
| L1 | Copy the exact field value from the table cell menu, `Ctrl+Shift+C` on the current cell, or the inspector's field copy control. |
| L2 | Copy selected inspector fields as `Name: Value` lines in display order with `Ctrl+C`. |
| L3 | Copy one file's parsed metadata as text, JSON, Markdown, or a short technical summary from the file context menu. |
| L4 | Copy/export multi-selected files in table order from the file context menu using the visible columns or a selected field set. In Hide, Dim, and global views, `Ctrl+A` selects the current matches. |

`Ctrl+Alt+C` defaults to TSV. Use UTF-8, optional headers, a stable column count, and quoting for tabs, newlines, or quotes within spreadsheet cells. CSV follows RFC 4180. JSON uses an array of typed objects, with `null` for unknown values. Markdown escapes table separators and represents multiline values within the cell. Support copying only paths or names without extensions. Preserve ordinary punctuation and Unicode. Verify spreadsheet paste of tabs, embedded newlines, quotes, commas, and CJK text in the supported Windows and Ubuntu spreadsheet fixtures. Large exports serialize from a selection snapshot off the GUI thread and report the row count, column count, and format on completion.

Save named presets for an ordered field set, the visible columns, or a plain-text template. Offer presets for batch copy and file export. Let the user assign a built-in format or saved preset to `Ctrl+Alt+C`. Render `{field_key}` placeholders once per selected file in table order, with empty text for missing values and `{{` and `}}` for literal braces.

## 4. Search and indexing

### 4.1 Query contract

| Milestone | Syntax and behavior |
| --- | --- |
| M1 | Current folder or recursive view, `Ctrl+F`, optional type-to-filter, implicit AND, quoted phrase, unary `-`, text fields (`name`, `ext`, `parent`, `path`, `desc`, `artist`, `orig`, `tag`), and exact numeric fields available in the list. Hide displays matches. Dim retains context and keyboard navigation skips nonmatches. |
| M2 | Add global indexed mode (`Ctrl+K` or `Ctrl+Shift+F`), parentheses, `\|` OR, wildcard `*`/`?`, bounded `/regex/` evaluation, numeric comparisons/ranges, `has:` tests, optional pinyin full spelling and initials, and opt-in edit-distance-one `~` fuzzy terms with reduced rank. Add field completion, synced facets, and saved searches. |

Each bare term may match a different searchable field. A phrase must match contiguously within one field. Operator precedence is negation, implicit AND, then OR. Qualifiers bind to one term, phrase, or numeric predicate. Support quoted values with escaped quotes and backslashes. Text fields use Unicode case folding, and exact filename/path values remain available for display and copy. Match filename tokens across `_`, `-`, `.`, whitespace, case transitions, and digit boundaries. Also index joined token forms for queries such as `scifi`. Use trigrams for substring candidates, and verify substring/regex matches against normalized source text.

Use `hz`, `bits`, `ch`, `dur`, `size`, and `bpm` for numeric fields and `key` for musical key. Support `<`, `<=`, `>`, `>=`, exact values, and inclusive `a..b`. Default numeric units are hertz, bits, channels, seconds, bytes, and BPM respectively. Define `ms`, `s`, and `min` for duration and decimal `kb`, `mb`, and `gb` plus binary `kib`, `mib`, and `gib` for file sizes, case-insensitively. Missing values fail positive typed comparisons. Invalid or incomplete syntax keeps the last valid result set and displays a local diagnostic. Clearing the query shows all in-scope rows.

`Alt`-clicking a searchable inspector value appends its filter to the current query and keeps the current search scope. Escape quoted values as literals and group top-level alternatives so the new filter applies to each branch. Keep an incomplete query visible until the user corrects it. ACID root notes and Apple Loop keys are searchable with `key`, and loop tempos are searchable with `bpm`.

`key:` matches the tagged musical key case-insensitively after collapsing whitespace. Use quotes for values with spaces, such as `key:"F# minor"`. `has:key` tests whether a key tag is present.

### 4.2 Interaction and storage

- `Down` in search focuses and auditions the first eligible hit. `Up`/`Down` navigate subsequent eligible hits, skipping dimmed or unavailable rows. `Tab` returns to search from the result list. Selection modifiers allow choosing assets without starting new playback. Search edits discard stale in-flight results. Provide a flat global view with `Parent` and full path.
- Default global relevance orders filename matches ahead of description and tag matches, then parent-path matches. Provide sortable name, duration, sample rate, modification time, and size columns. Use a stable identity tie-breaker and remember view preferences. Advanced facets include media/format, mono/stereo/multichannel, duration buckets (<1 s, 1–5 s, >5–30 s, >30 s), sample rate (44.1 kHz, 48 kHz, 96 kHz and above), and presence of description. A saved search stores the query, facets, scope, and sort and re-evaluates on opening.
- Use shared parser semantics with an in-memory evaluator for current-view snapshots and an indexed candidate planner for global search. Use typed SQLite columns for numerical filtering and FTS structures for token and substring candidates. Fetch the top result page first and verify candidate matches before publishing it. Rebuild disposable indexes on incompatible schema or tokenizer changes.
- User-selected roots can span volumes. Update changed file rows and search entries in the same transaction. Coalesce notifications, reconcile after queue overflow or watcher exhaustion, and make coverage degradation visible. Keep offline roots indexed and browsable for metadata and copy, indicate that playback is unavailable, and reconcile after reconnect.
- **Detail** is the default folder mode. It publishes names and filesystem attributes first, then parses and caches metadata. **Cache** opens a persisted snapshot keyed by folder and recursion setting. An explicit refresh or an incremental change can update it. **Bullet** enumerates names and filesystem attributes and defers heavy parsing to explicit metadata actions. Background folder and index workers support pause and throttling.

## 5. Pro scope

| Milestone | Requirements |
| --- | --- |
| M3 | **PL-03–04, PL-07–10:** multichannel direct output and channel solo, click-safe arbitrary selection loops, separate semitone/cent and speed controls, reset and optional cross-file lock, export-applied pitch/speed, mono/difference/M–S and polarity monitoring, configurable Dim and crossfeed, EBU R128 momentary/short-term/integrated LUFS, LRA, true peak and phase correlation, ASIO and JACK/direct low-latency paths. |
| M3 | **WV-04–07:** horizontal/vertical zoom, reversible sample-accurate selection, transient/zero-cross snapping, temporary slices, batch slice export, quick crop to new files, and drag-out with configurable rate, depth, channel count and metadata treatment. Validate Reaper on both operating systems and exercise Bitwig, Ardour, and native file managers where supported. |
| M3 | **PR-01:** persistent Batch Targets with copy/move, conversion, naming, and rate/depth presets. Use a recoverable queue and stage and verify outputs before finalization. |
| M4 | **PR-02–05:** record rendered playback to WAV/FLAC, including active processing, atomically edit and verify BWF/iXML/ID3/Vorbis with optional backup, support user tags/auto-tags and acoustic-similarity search, map files/slices to keys and MIDI, and ship custom theme packs. |

The M3 waveform uses wheel zoom horizontally, drag zoom vertically, `Shift+drag` to select, `Shift+right-click` to clear, and `Alt+left-click` to add a temporary slice. Drag the selection handle to start extraction. Keep previous selection bounds available for one-step restore.

Stereo monitoring operates after downmix and device-rate conversion. Apply per-channel polarity before the monitor matrix. Use `(L+R)/2` for mono sum and `(L−R)/2` for difference, duplicated across the stereo pair. M/S sends the mid signal to the left and side signal to the right. A mono device plays the mid signal in M/S mode. Stereo headphone crossfeed blends in a low-passed signal from the opposite channel. Store the Dim depth in the profile and start each app session with the monitoring effects bypassed.

Direct multichannel is opt-in and requires a known source layout that matches the system output configuration. Preserve source speaker order and fall back to the stereo downmix if the device rejects the layout or the user enables stereo monitoring. Solo plays the selected source channel through its native speaker during direct playback and through the available stereo or mono output during downmixed playback. Clear solo when changing files.

The Windows ASIO module builds against a locally supplied Steinberg SDK. Open the selected installed driver on first audition. Prefer the source rate when the driver accepts it and otherwise use the driver's current rate with explicit conversion. Use the first two outputs for stereo, or the first output for mono devices. Prepare driver buffers outside the real-time callback and account for reported output latency when draining.

Pitch and speed have independent controls. Allow ±24 semitones with ±99 cents of fine adjustment and 25–400% speed. The waveform and playhead stay in source time. Reset to 0 semitones, 0 cents, and 100% speed. Track changes reset the values unless **Lock Across Files** is active. **Apply to Exports** snapshots the current settings for crops, slices, and selection drag-out. Exported duration and cue positions follow the rendered speed. For finite selections shorter than a millisecond, preserve source samples and use the requested output duration because the selection contains too little audio for spectral pitch analysis.

The loudness panel measures the rendered audio accepted by the output, including monitoring and volume. Display the 400 ms momentary and 3 s short-term readings after their respective windows fill, in LUFS or relative to −23 LUFS. Track integrated loudness, loudness range, and maximum true peak for the current measurement. Mark loudness range as provisional for its first 60 seconds. Display stereo phase correlation over 400 ms when both channels contain signal. Pause preserves the measurement. Seeking, changing files, restarting output, and manually resetting the meter start a new measurement.

**PR-02.** Record Playback starts capture in one click during playback and uses the saved folder and format. Capture Somium’s rendered frames as the output accepts them, including pitch, speed, loops, monitoring, and application volume. Pause suspends capture and resume continues the same recording. End the recording on an explicit stop, track change, end of playback, incompatible output format change, or orderly application exit. Keep the negotiated rate and layout. Use float32 WAV with RF64 for large files or 24-bit FLAC for supported layouts. Write to a temporary sibling and verify the finished stream before publishing a new filename. If the disk queue overruns, end capture and report any verified partial recording that was saved.

**PR-03.** Edit one chosen field across a selection from the file table or open the same editor for the inspected file. Use explicit Set and Clear operations and offer an original backup beside each edited file. Supported fields include BWF description, originator and reference, origination date and time, time reference, and UMID. Support iXML project, scene, take, tape, and note. Support common ID3v2.3/v2.4 text fields in MP3 and WAVE, and common Vorbis comments in native FLAC, Ogg Vorbis, and Ogg Opus. A batch shares one metadata format, with RIFF, RF64, and BW64 sharing the WAVE editor. The Verify Embedded Metadata action reports supported header and field problems without writing files.

Copy each source to a temporary sibling while applying bounded metadata patches. Preserve audio payloads and unrelated chunks, fields, and packets. Verify the staged digest and confirm that reapplying the same edit requests no further changes. Persist the verified stage and original digests before replacement. Hold onto the displaced original until its digest and the published replacement match. A batch commits one file at a time. Automatic startup recovery resolves an interrupted file, and the file menu can retry recovery if the original location becomes available again. Reject unsupported layouts, links, and ambiguous tags when safe preservation cannot be established.

**PR-04.** Store user tags in the profile independently of embedded tags and the rebuildable library index. Add or remove tags from the selected files in one transaction. Match tags case-insensitively in folder and global search and show them in the metadata inspector. Infer searchable keywords from filename and parent tokens, description, and duration. Optional background acoustic analysis adds approximate loudness, spectral centroid, and loop-boundary keywords. **Find Similar Sounds** uses the selected sound as a reference and ranks analyzed library files by spectral content with smaller adjustments for duration, level, and loopability. Text and facets can refine those results.

**PR-05.** Instant Mapping snapshots the visible or selected files or the currently playing file's temporary slices. The dialog shows the assigned letter keys and consecutive MIDI notes. Choose the MIDI input and first note in the dialog. A key or positive-velocity note-on starts a one-shot audition and replaces the previous audition. Slice playback starts and ends at source-frame bounds and fades at the edges.

Use built-in Light and Dark palettes, with at least 7:1 contrast for active and inactive standard text and selection roles. The user can import and switch compact versioned JSON theme packs. Persist the selected pack in the profile. Merge optional token overrides before validating a pack, and reject it unless text and selection contrast hold on the resulting surfaces and control outlines stay visible at 3:1. Derive filled-control ink and error prose from the pack's brand colors instead of trusting them.

M1–M3 treat source audio bytes and embedded metadata as read-only. Explicit file-manager actions may rename, move, or trash originals from M2. A combined move-and-convert preset verifies the new output before sending the original to recoverable Trash. Crops and conversions always write new destinations, with collision-safe naming. In M4, write metadata to a temporary sibling, verify it, and atomically replace the original under a recoverable journal. Detect changes to the original since the job began and abort safely where atomic replacement or rollback cannot be guaranteed.

## 6. Acceptance gates

Collect raw measurements and record hardware, OS, display server, display scale/refresh rate, dataset and cache state, build configuration, and metric boundaries. Use Release builds on a documented local SSD reference machine per operating system. Headless tests cover deterministic behavior. Audio, display, desktop integration, and latency signoff require the target environments.

| Gate | Required evidence |
| --- | --- |
| M0 lifecycle | Resident recall ≤40 ms from IPC receipt to first presented frame, with restored placement and focus when granted. Secondary `open` handoff <20 ms from send to acknowledged dispatch. Cold start ≤250 ms P95 over 10 fresh processes to an interactive view with previously cached rows, using seeded fixture data until the M1 cache lands. Hidden idle resident working set ≤35 MB and CPU <0.1%. Record Windows working set and Linux RSS, with Linux PSS as a supplemental measure. |
| M0 display | On Windows and Ubuntu verify clarity and locale-specific glyphs at 150% and 200%. Exercise all supported scale settings, live mixed-DPI monitor moves, native IME entry, autostart, tray recovery, and single-instance behavior on applicable sessions. |
| M1 Player | Smooth ≥60 fps scrolling at 100,000 rows, paced to 120 Hz where supported. Current-list filter ≤15 ms from query change to published results on 100,000 rows. SSD audition ≤30 ms to first output audio frame for common formats. Complete all copy layers and verify 500 selected files paste as correctly aligned TSV in target spreadsheet applications. |
| M2 search | First playable page ≤50 ms from query submission on a warm 500,000-file multi-root index. Local external adds/modifications become searchable within 2 seconds in the healthy watcher path. Run the structured query `desc:metal hz:>=96000 ch:2 dur:<10s -music`, audition by keyboard, multi-select, and paste aligned Unicode metadata. Compare folder-filter and global-query results on a shared fixture. |
| M3 extraction | Recall, locate, and drag a clip into a DAW in ≤10 seconds for a documented user scenario. Confirm stable drag-out into Reaper on Windows and Ubuntu, including Ubuntu 24.04 Wayland at 150% with CJK metadata and tabular timecodes. Verify output format and source preservation. |
| M4 data integrity | Batch-edit 1,000 large files with zero corruption. Kill the process at replacement and recovery boundaries and confirm either the original or a verified replacement is recoverable. Verify retrieval via virtual keywords or similar timbre on a labeled library fixture. |

The roadmap uses both strict and inclusive forms for some latency targets. This specification uses the numerical limits in PRD §9 as inclusive gates. CLI handoff retains the separate strict limit from §2.1.
