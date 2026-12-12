# Architecture & Invariants

Core design boundaries and invariants to preserve when fixing bugs or extending Somium.

## Lazy Runtime Modules

Audio output setup, FFmpeg decoding/encoding, and FluidSynth MIDI synthesis must stay off the startup path. Somium loads runtime modules on demand from the directory containing the `somium` executable (see `src/audio/decoder.cpp` and `src/audio/devices.cpp`):

| Module | Platform | Purpose |
| --- | --- | --- |
| `somium_audio` | All | Qt Multimedia fallback audio output |
| `somium_media` | All | FFmpeg decoder/writer and Soundminer `SMED` support |
| `somium_midi` | All | FluidSynth Standard MIDI File renderer |
| `somium_pipewire` | Linux (`SOMIUM_PIPEWIRE=ON`) | Native PipeWire float32 output |
| `somium_alsa` | Linux | Direct ALSA PCM output |
| `somium_jack` | Linux (`SOMIUM_JACK=ON`) | Native JACK float output |
| `somium_wasapi` | Windows | WASAPI shared and exclusive output |
| `somium_directsound` | Windows | DirectSound 16-bit compatibility output |
| `somium_asio` | Windows (`SOMIUM_ASIO_SDK`) | Steinberg ASIO output |

Because modules load by absolute path beside the executable, packaging and `cmake --install` always place them next to `somium` in `bin/` (not in `lib/`).

## Concurrency & Thread Ownership

- **GUI thread** owns all widgets, window state, single `QUndoStack` (`MainWindow`), and model publication. Never block the GUI thread on filesystem enumeration, network mounts, decoding, or SQLite indexing.
  - Folder sidebar `hasChildren()` probes unknown directories asynchronously on a bounded `QThreadPool` so idle disks or hung shares cannot stall painting.
- **Background workers** handle directory scans, metadata inspection, waveform peak extraction, index updates, acoustic analysis, clip exports, metadata write-back, and Batch Targets.
  - Use **request generation counters** so stale directory scans, playback opens, or search results never overwrite newer state.
- **Audio callback** consumes pre-prepared float32 frames via lock-free queues without file I/O, database access, or UI locks.
- **Window hiding** releases waveform render caches and idle decoder buffers while retaining active playback, the window instance, and the index connection.

## Persistence, Versioning & Platform Identity

- **JSON profiles** (`preferences.json`, `session.json`) carry an integer schema `version` (currently `1`) and write atomically via `QSaveFile`. If a file is unreadable, corrupted, or written by a newer schema version, `src/storage/profile.cpp` copies it to `<name>.bak` before falling back to defaults so the next save cannot destroy the original.
- **SQLite databases** stamp `PRAGMA user_version`:
  - **User tags** (`src/storage/usertags.cpp`) live in a dedicated per-profile database independent of the rebuildable search index, refuse to overwrite databases from a newer build, follow Somium-initiated renames/moves, drop rows on Trash, and remap paths via Path Aliases on startup.
  - **Folder cache** and **library index** are disposable/rebuildable caches. Any semantic change to cached metadata fields must bump the metadata cache key revision and/or folder cache schema version so stale rows are discarded automatically instead of answering queries incorrectly.
- **Volume discovery** (`src/platform/libraryvolumes.cpp`) identifies roots by filesystem UUID (Linux), volume GUID (Windows), or remote share identity. It reads `/proc/self/mountinfo` (keeping the highest mount ID on over-mounts) and `$XDG_RUNTIME_DIR/gvfs` on Linux, and `GetDriveTypeW` / `WNetGetConnectionW` / `WNetOpenEnumW` on Windows—never calling `stat()` on mount points during the 5-second poll so unresponsive network shares cannot hang discovery.
- **Path Aliases** map Windows roots to Ubuntu roots using longest directory-boundary prefix matching on load. Pending write/recovery jobs always bind to their original filesystem paths.
- **Drag-out clip cleanup** (`src/platform/clipdrops.cpp`) sweeps temporary extracted clip folders older than 24 hours on primary-instance startup while leaving symbolic links untouched.

## Data Integrity Contracts

- **Read-only by default** — Browsing, auditioning, cropping, slice export, drag-out, and recording never mutate source audio files. Outputs always stage first and publish to collision-safe names.
- **Batch Targets** (`src/library/batchqueue.cpp`) persist staging, verification, publication, and completed-file checkpoints in the profile. Moves only send originals to the system Trash after both the published output and source pass verification. Removing a running job writes an `<id>.cancel` sidecar checked between files so the worker stops cleanly and removes staged artifacts.
- **Atomic embedded metadata write-back** (`src/metadata/writeback.cpp`) copies sources in bounded blocks to a temporary sibling, patches only the requested metadata (preserving audio payloads and unrelated chunks/packets), verifies both the staged digest and idempotent re-application, journals active digests in the profile, and performs same-directory atomic replacement (keeping `.bak` when enabled). Interrupted batches recover automatically on startup or via **File → Retry Metadata Recovery**.
- **Rendered playback recording** (`src/audio/recording.cpp`) buffers accepted output frames to a background writer, writes to a temporary sibling (float32 WAV with automatic RF64 past 4 GiB, or 24-bit FLAC), verifies before publishing, and reports verified partial captures if the disk queue overruns.

## Audio & Search Contracts

- **Audio signal chain** — Built-in WAV decoder + lazy FFmpeg/FluidSynth decoders produce interleaved float32 PCM at source rate. Playback applies optional Signalsmith Stretch pitch/speed (preserving source-time playhead), device-rate conversion / layout-aware downmix (or direct multichannel), then monitoring in strict order: **per-channel polarity → monitor matrix or 700 Hz crossfeed → Dim → volume**. EBU R128 loudness (`libebur128`) and 400 ms phase correlation measure frames actually accepted by the output sink.
- **Shared query semantics** (`src/search/query.cpp`) — One parser/compiler drives both the in-memory folder filter and the SQLite FTS5 trigram global index.
  - Bare terms match file names and tags only—never parent folder paths (`parent:` / `path:` are explicit).
  - Mandarin pinyin (`src/search/pinyin.cpp`) matches full spellings and 2+ character initials on bare Latin terms using memoized state walking over `pinyin_table.inc`; files without Han characters skip pinyin projection on the hot filter path.
  - Directory watching caps at 8,192 indexed directories (directories only, never per-file watches) plus 512 watched paths for the active folder view (250 ms debounce), backed by periodic reconciliation.

## UI, HiDPI & Accessibility Invariants

- **Scaling & strokes** — Support 100%, 125%, 150%, 175%, 200%, and 250% DPI with live monitor transitions. Vector icons, physical-pixel-aligned waveform/ruler/meter strokes, and unified time formatting (`src/ui/timeformat.h`) across header, ruler, tooltips, and status text.
- **Typography & CJK shaping** — `src/ui/typography.cpp` passes the configured BCP 47 locale (`zh-Hans`, `zh-Hant`, `ja`, `ko`) through HarfBuzz `locl` shaping for table and inspector display surfaces.
- **Theme contrast** (`src/ui/theme.cpp`) — Built-in Light, Dark, and generated High Contrast palettes enforce ≥ 7:1 contrast for standard text and selection roles. Imported JSON theme packs merge optional `tokens` before validation and are rejected if primary/secondary/muted text or selected text drops below 4.5:1, or `border.control` drops below 3:1.
- **System appearance & motion** (`src/platform/appearance.cpp`) — Tracks live OS color scheme, high-contrast flags, and animation preference (Reduced motion disables meter decay timers and throttles transport/meter repaints to 10 Hz).
- **Error visibility** — Actionable errors route through the persistent dismissible `ErrorBanner` above the workspace (`showStatusError`), never ephemeral status-bar text.
- **Single-column search text** — `SearchLineEdit` measures its text origin while empty so syntax-colored text never jitters horizontally as characters are typed.
- **Linux desktop identity** — `QGuiApplication::setDesktopFileName("somium")` must match `assets/somium.desktop` so Wayland icons, MIME associations, and the Global Shortcuts portal resolve consistently.
