# Search, Indexing & Similarity

Somium uses the same query language for both instant folder filtering and multi-root global search.

## Local Filter vs. Global Indexed Search

- **Local Filter** (`Ctrl+F`) — Filters the current folder (or recursive subfolder view). Toggle **Dim** (**Dim Nonmatches**) to keep surrounding folder context visible while skipping nonmatches during keyboard navigation and `Ctrl+A`.
- **Global Search** (`Ctrl+K` or `Ctrl+Shift+F`) — Searches across every folder added to the SQLite index in pages of 500 hits. The search bar shows the visible page range and total (`1–500 of 2,314`), with the page number in its tooltip.
- **Keyboard Workflow** — From the search field, press `Down` to focus and audition the first match, `Up`/`Down` to step through matches, and `Tab` to return focus to the search box.
- **Field Completion** — Type two letters of any field qualifier to open completion, press `Ctrl+Space` to list all fields, or use the **Fields** menu next to the search box. Press `F1` or choose **Help → Search Syntax…** for the in-app reference.

## Query Syntax Reference

### Bare Terms, Phrases & Logic

- Bare words match the **file name** (split at `_`, `-`, `.`, whitespace, case changes, and digit boundaries, plus joined token forms such as `scifi`) and **tags** — never parent folder names. Use `parent:` or `path:` to match folder names.
- Multiple terms are combined with implicit `AND`. Operator precedence is negation (`-`), then implicit `AND`, then `OR` (`|`).
- Invalid or incomplete syntax keeps the last valid result set visible and displays a local diagnostic until corrected.

| Syntax | Meaning | Example |
| --- | --- | --- |
| `word` | Bare term matching file name and tags | `whoosh impact` |
| `"two words"` | Contiguous phrase inside one field (escape quotes as `\"`) | `desc:"metal scrape"` |
| `-term` | Exclude matching files | `ext:wav -music` |
| `a \| b` | Match either side (`OR`) | `laser \| plasma` |
| `(a \| b) c` | Group alternatives before applying other terms | `(laser \| plasma) impact` |
| `*` / `?` | Case-insensitive wildcards inside a term | `who*sh`, `w?osh` |
| `/pattern/` | Bounded regular expression (up to 256 chars; escape slashes as `\/`; anchor with `^`/`$`) | `/^whoosh_\d{4}/` |
| `~word` | Fuzzy term (edit distance 1 on whole words, 3–64 chars; ranks lower) | `~whoos` |

### Search Fields

| Field | Matches | Example |
| --- | --- | --- |
| `name:` | File name | `name:whoosh` |
| `ext:` | Extension without leading dot | `ext:wav` |
| `parent:` | Immediate parent folder name | `parent:foley` |
| `path:` | Any part of the full path | `path:library` |
| `desc:` | Description or comment text | `desc:"metal scrape"` |
| `artist:` | Artist tag | `artist:"foley archive"` |
| `orig:` | BWF originator tag | `orig:"field unit"` |
| `tag:` | User tags, descriptions, and inferred keywords | `tag:bright` |
| `key:` | Tagged musical key (ACID root note / Apple Loop key; quote spaces) | `key:"F# minor"` |
| `has:` | Presence test: `desc`, `artist`, `orig`, `tag`, or `key` | `has:key` |
| `lossless:` | Lossless codec check (`yes` or `no`) | `lossless:yes` |
| `hz:` | Sample rate (Hz default; `khz` accepted) | `hz:>=96000`, `hz:48khz` |
| `bits:` | Bit depth | `bits:24` |
| `ch:` | Channel count | `ch:2` |
| `dur:` | Duration (`s` default; `ms`, `min` accepted) | `dur:1s..5s`, `dur:<500ms` |
| `size:` | File size (`b` default; decimal `kb`/`mb`/`gb` or binary `kib`/`mib`/`gib`) | `size:<2mb`, `size:500kib..2mib` |
| `bpm:` | Tagged tempo (ACID / Apple Loop / ID3 / Vorbis) | `bpm:120..140` |

### Numeric Comparisons & Ranges

Numeric fields (`hz`, `bits`, `ch`, `dur`, `size`, `bpm`) support exact values (`ch:2`), comparisons (`<`, `<=`, `>`, `>=`), and inclusive ranges (`a..b`, with independent units allowed on each end, e.g. `dur:500ms..2s`). Files missing a numeric field never match positive comparisons on that field.

### Mandarin Pinyin Matching

Bare Latin terms also match Mandarin readings of Chinese names:

- **Full spelling** — `changcheng` matches `长城`.
- **Initials (2+ characters)** — `bj` matches `北京`, `cc` matches `长城`.
- Polyphonic characters match any of their valid readings. Quoted phrases, wildcards, regexes, and fuzzy terms remain literal.

## Indexing Folders, Offline Volumes & Live Watch

- **Adding Roots** — Right-click any folder in the tree and choose **Add to Index**, or open **Index Folders** in the search bar and click **Add Index Folder…**. Indexed folders display a badge in the folder tree.
- **Background Watching** — Somium monitors indexed directories (up to 8,192 directories) and reconciles unmonitored trees periodically. The currently browsed folder also watches for external changes automatically, even when unindexed or in **Cache** mode.
- **Offline Volumes & Remounts** — Roots are tracked by filesystem UUID (Linux), volume GUID (Windows), or network share identity. When an external drive or share is disconnected, cached rows stay searchable, inspectable, and exportable as metadata (with playback marked unavailable). Reconnecting the volume—even at a new mount path or drive letter—reconciles and restores access automatically.

## Facets & Saved Searches

- **Facets** — Click **Facets** beside the search bar to filter interactively by media/format family, channel layout (mono / stereo / multichannel), duration bucket (`<1 s`, `1–5 s`, `>5–30 s`, `>30 s`), sample rate (`44.1 kHz`, `48 kHz`, `≥96 kHz`), and description presence.
- **Saved** — Open **Saved** above the folder tree to store the current query, facets, scope, and sort order under a name and re-run it in one click. Replacing or deleting a saved search prompts for confirmation and supports **Edit → Undo**.

## User Tags, Inferred Keywords & Acoustic Similarity

- **User Tags** — Select one or more files and press `Ctrl+T` (or choose **Edit User Tags** from the context menu) to add or remove custom tags in one transaction. User tags are stored in your profile independently of embedded file tags and survive search-index rebuilds. Inside Somium, tags follow files across renames, Batch Targets moves, cut/paste, and cross-platform Path Aliases, and are cleaned up when files are moved to Trash. Search them with `tag:"Foley Kit"`.
- **Inferred Keywords** — Somium automatically derives searchable keywords from file names, descriptions, and duration.
- **Acoustic Analysis & Find Similar Sounds** — Enable **Analyze Acoustics for Similarity Search** in **Index Folders** to extract spectral bands, brightness/loudness descriptors, and loopability keywords (such as `tag:bright`, `tag:quiet`, `tag:loopable`). Select a reference sound and press `Ctrl+Shift+S` (**View → Find Similar Sounds**, or via the row context menu) to rank indexed sounds by acoustic similarity; refine the results with text queries or facets, and click **Clear Similarity** to return to normal search. If the file's folder is not indexed or acoustics are off, Somium offers to enable both in one step.
