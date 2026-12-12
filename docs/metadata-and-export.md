# Metadata Inspection, Export & Editing

## Metadata Inspector

Select any file and press `F4` (or choose **View → Metadata**) to toggle the **Metadata** dock. The inspector groups filesystem attributes, stream properties, general tags, professional production chunks, user tags, and cues/markers.

### Supported Metadata Formats

- **Stream & container properties** — Codec, sample rate, channel count and speaker layout, bit depth, duration, average bitrate, and lossless flag.
- **General tags** — ID3v1 / ID3v2.3 / ID3v2.4 (MP3 and WAV), Vorbis comments (FLAC, Ogg Vorbis, Opus), MP4/M4A atoms, APEv2, and WMA/ASF tags.
- **Professional & production chunks** —
  - **WAV / RF64 / BW64** — RIFF `INFO`, Broadcast Wave `bext` (Description, Originator, Originator Reference, Origination Date/Time, Time Reference, UMID, Coding History, Loudness), `iXML` (Project, Scene, Take, Tape, Speed, Note, Track List), Soundminer (`SNDM` and legacy `SMED` XML), ACID tempo/root note/loop metadata, and `cue ` labels.
  - **AIFF** — Apple Loop `basc` tempo/key/beats, `trns` transient markers, and `MARK` cues.
  - **MIDI** — Format, track details, tempo events, markers, and cue points (readable even without a SoundFont).

### Inspector Actions

- **Copy a single value** — Double-click any value, or right-click and copy it.
- **Copy selected rows** — Select multiple rows and press `Ctrl+C` to copy them as `Name: Value` lines in display order.
- **Search from metadata** — `Alt+click` any searchable value (or choose **Search for This Value** in its context menu) to append a properly escaped filter to the current query while preserving top-level `OR` branches.

### Legacy Tag Encodings

Tags with a Unicode BOM or valid UTF-8 are always decoded as Unicode. For ambiguous legacy byte encodings (GBK, Shift-JIS, Latin-1), configure a global fallback or per-folder override under **Preferences → Metadata**. Somium applies the nearest folder override first, then the global fallback, then best-effort detection.

## Managing Table Columns

Right-click any column header in the file table to:

- Show or hide columns by category or apply built-in presets (**Folder**, **Path**, **Sound Effects**).
- Open **Manage Columns…** to search all 92 supported fields by name or group, tick visible columns, or click **Show All** / **Hide All**.
- Choose **Reset to Default** to restore the default six-column folder layout.

Column visibility, order, widths, and sort state persist across sessions.

## Copying & Exporting Metadata

Somium provides four copy and export levels:

1. **Single cell** — `Ctrl+Shift+C` on the current table cell, or right-click the cell.
2. **Selected inspector rows** — `Ctrl+C` in the Metadata dock (`Name: Value`).
3. **Single file summary** — Right-click a file to copy its parsed metadata as plain text, JSON, Markdown, or a compact technical summary.
4. **Multi-file batch copy & export** — Select rows (`Ctrl+A` selects all current matches in Hide, Dim, and Global views) and use the file context menu's **Batch Copy Metadata** or **Export Metadata…** submenus. Built-in formats are listed directly by scope (e.g., `TSV · Visible Columns`, `TSV · Technical Fields`, `CSV`, `JSON`, `Markdown`, file paths, or stem names).

- **Quick Copy** (`Ctrl+Alt+C`) — Defaults to copying visible columns as UTF-8 TSV in table order (spreadsheet-safe quoting for tabs, commas, quotes, and multiline values).

### Custom Export Presets & Templates

Configure reusable presets under **Preferences → Metadata → Metadata Export Presets**:

- **Field-set preset** — Choose a format (TSV, CSV, JSON, Markdown, etc.) and enter a comma-separated list of field keys (such as `file_name, hz, description, full_path`), or leave it empty to export the currently visible columns.
- **Plain-text template** — Enter a template rendered once per selected file, such as `{file_name} | {hz} Hz | {duration} s | {description}`. Missing values render as empty text; escape literal braces as `{{` and `}}`.
- Saved presets appear as `Preset · <name>` in **Batch Copy Metadata** and **Export Metadata…**, and any preset or built-in format can be assigned to **Quick Copy** (`Ctrl+Alt+C`).

## Atomic Embedded Metadata Editing & Verification

Select one or more files and press `Ctrl+Shift+M` (**Edit Embedded Metadata** from the file or inspector context menu) to edit embedded tags directly:

- **Supported writable formats & fields** —
  - **WAV / RF64 / BW64** — BWF (`Description`, `Originator`, `Originator Reference`, `Origination Date`, `Origination Time`, `Time Reference`, `UMID`), iXML (`Project`, `Scene`, `Take`, `Tape`, `Note`), and standard ID3v2.3/v2.4 text frames.
  - **MP3** — Standard ID3v2.3/v2.4 text frames.
  - **FLAC / Ogg Vorbis / Ogg Opus** — Standard Vorbis comments (preserving unrelated comments; Ogg edits must fit within existing header pages so audio page sequences stay untouched).
- **Multi-file editing** — One dialog covers the entire selection, grouped by format tab. Fields show the shared value when all files agree or indicate differing values. Files in read-only formats are reported without blocking edits to writable files. Use explicit **Set** or **Clear** operations.
- **Backups & crash-safe replacement** — Original `.bak` backups are enabled by default. Each file is copied to a temporary sibling, patched without altering audio payloads or unrelated chunks, verified by digest, and atomically replaced under a per-profile journal. If a batch is interrupted, Somium resolves the active file automatically on next launch, or you can run **File → Retry Metadata Recovery** once a displaced volume returns.
- **Verify Embedded Metadata** — Available from the file context menu to scan selected files for header or chunk issues without modifying any files.
