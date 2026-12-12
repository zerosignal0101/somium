# Waveform, Extraction & Batch Workflows

## Visualization Modes

Use the picker at the top-right of the header bar to switch between:

- **Waveform** — Progressive multi-resolution peak rendering with separate or merged channels (**View → Separate Waveform Channels**), embedded cue/marker flags, and hover time readouts.
- **Spectrum** — Real-time FFT magnitude spectrum scaled to the active output sample rate.
- **Musical Spectrum** — Note/octave-aligned frequency spectrum.

Drag the horizontal grip beneath the visualization to resize it. Somium remembers height per channel count so multichannel files open with comfortable lane spacing.

## Waveform Navigation & Gestures

Press `F1` (**Help → Gestures and Legend**) or **Selection → Waveform Gestures…** for an in-app reference. Holding `Shift` or `Alt` over the waveform also shows the active modifier hint in the time tooltip.

| Gesture / Key | Action |
| --- | --- |
| Click / drag | Seek the playhead. |
| Mouse wheel | Zoom horizontally around the pointer. |
| `Shift+scroll` / horizontal trackpad | Pan horizontally while zoomed in. |
| Middle-drag up / down | Zoom amplitude vertically. |
| `Ctrl+0` | Reset zoom to the full file. |
| Overview rail (bottom of canvas) | Appears while zoomed in; click or drag the highlighted window to jump through the file. The view automatically follows playback. |
| `Alt+Left` / `Alt+Right` | Jump to the previous or next embedded cue, marker, or transient. |

## Selections, Looping & Snapping

- **Select a range** — `Shift+drag` across the waveform. Drag either edge to trim the selection; the readout chip at the bottom-left shows start, end, duration, and exact source frame count.
- **Audition or loop** — Press `Shift+Space` (**Selection → Play Selection Once**) to audition the range once without looping, or `Shift+L` (**Selection → Loop Selection**) for click-safe looped playback.
- **Clear & restore** — `Shift+Right-click` clears the selection; **Selection → Restore Previous Selection** recovers the prior range in one step.
- **A–B loop points** — Press `A` and `B` to place independent loop markers at the playhead, drag either chip directly on the canvas, or choose **Selection → Clear Loop Region**.
- **Snapping** — Choose **Selection → Snap to → Off / Zero Crossing / Transient** to snap selection bounds and slices cleanly to audio features.

## Temporary Slices & Undo

- `Alt+click` on the waveform adds a temporary cut point.
- Drag any slice line to reposition it.
- Right-click a slice line (or press `Delete` / **Selection → Remove Slice at Playhead**) to remove an individual cut.
- **Selection → Clear Temporary Slices** removes all cuts after confirmation.
- **Edit → Undo** (`Ctrl+Z`) and **Redo** (`Ctrl+Shift+Z`) cover temporary slice edits as well as Batch Target removal and Saved Search changes.

## Exporting Clips & DAW Drag-Out

All extraction workflows leave source files untouched and write collision-safe outputs:

- **Drag to a DAW or folder** — Drag the handle at the bottom-right corner of a waveform selection directly into a DAW (such as Reaper, Bitwig, or Ardour) or a file manager. Extracted drag-out WAVs stay in Somium's temporary directory for 24 hours so the receiving application can copy or reference them, and older drop folders are swept automatically on launch.
- **Quick Crop** (`Ctrl+Shift+E`) — Renders the selection to a new WAV next to the source file; **Quick Crop to Folder…** prompts for a destination folder.
- **Export All Slices** — Writes one WAV per temporary slice segment beside the source file.
- **WAV Export Preset…** (**Selection → WAV Export Preset…**) — Configures encoding (`16-bit PCM`, `24-bit PCM`, or `32-bit float`; default `24-bit PCM`), sample rate (source or resampled), channel layout (`Source`, `Mono`, or `Stereo`), and whether to retain supported textual tags, BWF `bext`, iXML production fields, and cues in range (default: metadata stripped). BWF time references and cue offsets are adjusted to the exported frame grid.

## Batch Targets

Open **View → Batch Targets** to dock a reusable drop-target panel for project folders or drives:

1. Click **Add…** to create a target preset specifying the destination folder, operation (**Copy** or **Move**), format (**Keep Original** or **Convert to WAV** with full rate/depth/channel/metadata preset), and naming template using `{name}`, `{parent}`, and `{index}`.
2. Drag file rows from the table—or an entire folder from the folder tree (subfolders are flattened automatically)—onto a target.
3. **Move** presets ask for confirmation and only move each original to the system Trash after the destination output has been staged, verified, and published.
4. **Crash-safe queue** — Queued and in-progress jobs survive application restarts. Select a stopped or failed job and click **Run / Retry** to resume cleanly from its last checkpoint, or click **Remove** / **Cancel** (`Delete`) to drop a job and clean up its temporary staging files.

## Instant Mapping (Keyboard & MIDI Trigger)

Open **Selection → Instant Mapping…** to map up to 26 files (selected or visible rows) or the playing file's temporary slices to letter keys and consecutive MIDI notes:

- The mapping window is non-modal and stays open beside the main workspace, so gain, transport, and waveform slice edits remain live and the slice list updates automatically.
- Select a MIDI input device (ALSA sequencer on Linux, WinMM on Windows) and starting MIDI note inside the window.
- Pressing a mapped letter key or sending a positive-velocity MIDI note-on triggers one-shot playback (replacing any previous audition) with short boundary fades on slices.
