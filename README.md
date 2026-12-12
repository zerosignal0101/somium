# Somium

Somium is a local desktop audio player, sample browser, and search workbench for Windows and Ubuntu. Files stay in your own folders; preferences, caches, and search indexes live locally on disk.

![Somium workspace showing dual-channel waveform with cue markers and selection, file table with format marks, and BWF/iXML metadata inspector](docs/assets/somium-workspace.png)

## Highlights

- **Fast local browsing** — Folder tree with favorites, breadcrumb history, recursive views, virtualized 92-column file table, format/channel marks, and **Detail / Cache / Bullet** scan modes.
- **Broad format & backend playback** — 32-bit float PCM audition for WAV/BWF/RF64, AIFF, FLAC, ALAC, WavPack, APE, TTA, MP3, Ogg/Vorbis, Opus, AAC/M4A, WMA, DSF/DFF, MOD/XM/IT/S3M, MP4/MKV/WebM audio, and SoundFont MIDI, with PipeWire, ALSA, JACK, WASAPI (shared/exclusive), DirectSound, ASIO, and Qt Multimedia outputs.
- **Waveform, monitoring & extraction** — Progressive multi-channel waveforms, FFT and Musical spectra, zero-crossing/transient snapping, temporary slices with undo, DAW drag-out, Quick Crop, Batch Targets queue, stereo/M–S/crossfeed/direct multichannel monitoring, EBU R128 loudness metering, independent pitch/speed, playback recording, and keyboard/MIDI Instant Mapping.
- **Structured & acoustic search** — Unified local filter (`Ctrl+F`) and multi-root SQLite FTS5 global search (`Ctrl+K`) with typed numeric ranges, wildcards, bounded regex, fuzzy terms, Mandarin pinyin matching, offline volume tracking, facets, saved searches, user tags, and acoustic similarity search.
- **Professional metadata & atomic editing** — Inspect and export (TSV/CSV/JSON/Markdown and custom templates) RIFF INFO, BWF `bext`, iXML, Soundminer, ACID, Apple Loops, ID3, Vorbis, MP4, APE, and MIDI metadata, plus journaled atomic embedded tag editing with `.bak` backups.
- **Desktop-first polish** — Single-instance recall (`--toggle`), tray residence, portable mode (`--portable`), cross-platform Path Aliases, HarfBuzz CJK locale shaping, system light/dark/high-contrast tracking, and contrast-validated JSON theme packs.

## Documentation

### User Guide ([`docs/`](docs/README.md))

- [Getting Started & Browsing](docs/getting-started.md)
- [Playback, Audio Backends & Monitoring](docs/playback-and-monitoring.md)
- [Waveform, Extraction & Batch Workflows](docs/waveform-and-extraction.md)
- [Search, Indexing & Similarity](docs/search-and-library.md)
- [Metadata Inspection, Export & Editing](docs/metadata-and-export.md)
- [Customization, Themes & Diagnostics](docs/customization.md)

### Maintainers ([`docs/maintenance/`](docs/maintenance/README.md))

- [Architecture & Invariants](docs/maintenance/architecture.md)
- [Building, Packaging & Testing](docs/maintenance/building-and-testing.md)

## Quick Start

Requires CMake 3.25+, Ninja, C/C++20 compilers, Qt 6.8+ (`Widgets`, `Sql`, `Multimedia`, `Concurrent`, `Network`, `LinguistTools`), FFmpeg 6.1+ (with `libopenmpt`), and FluidSynth 2.2+.

### Ubuntu

```sh
sudo apt-get install -y \
  pkg-config ffmpeg \
  libavformat-dev libavcodec-dev libavutil-dev libswresample-dev \
  libfluidsynth-dev libasound2-dev libpipewire-0.3-dev libjack-jackd2-dev \
  libxcb1-dev x11proto-dev

cmake --preset release -DCMAKE_PREFIX_PATH="<path to Qt SDK kit>"
cmake --build --preset release
ctest --preset release
```

Run `build/release/somium`, or install with `cmake --install build/release --prefix /usr/local`.

### Windows

From a Visual Studio Developer PowerShell with vcpkg and a matching MSVC Qt 6.8+ kit:

```powershell
vcpkg install "ffmpeg[core,avformat,avcodec,openmpt,swresample]:x64-windows" "fluidsynth:x64-windows"

cmake -S . -B build/release -G "Visual Studio 17 2022" -A x64 `
  "-DCMAKE_PREFIX_PATH=<path to Qt SDK kit>" `
  "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_INSTALLATION_ROOT/scripts/buildsystems/vcpkg.cmake" `
  "-DVCPKG_TARGET_TRIPLET=x64-windows"
cmake --build build/release --config Release
ctest --test-dir build/release -C Release --output-on-failure
```

Keep the built `somium_*.dll` modules in the same directory as `somium.exe`. See [Building, Packaging & Testing](docs/maintenance/building-and-testing.md) for optional ASIO builds, packaging details, and opt-in hardware/benchmark suites.

## Links

- [LINUX DO](https://linux.do)

## License

Somium is licensed under the [GNU General Public License, version 3](LICENSE) or (at your option) any later version.
