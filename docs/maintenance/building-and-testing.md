# Building, Packaging & Testing

## Prerequisites

- **Common** — CMake 3.25+, Ninja, C and C++20 compilers, Qt 6.8+ SDK (`Widgets`, `Sql` with SQLite driver, `Multimedia`, `Concurrent`, `Network`, `LinguistTools`), FFmpeg 6.1+ development libraries (`libavformat`, `libavcodec`, `libavutil`, `libswresample`, with `libopenmpt` demuxer), and FluidSynth 2.2+.
- CMake fetches pinned `libebur128` and `Signalsmith Stretch` sources automatically, and uses an installed HarfBuzz CMake package when found (or builds the pinned source).

### Ubuntu (22.04 / 24.04+ x64)

Install Qt's OpenGL/XCB graphics prerequisites plus:

```sh
sudo apt-get install -y \
  pkg-config ffmpeg \
  libavformat-dev libavcodec-dev libavutil-dev libswresample-dev \
  libfluidsynth-dev libasound2-dev libpipewire-0.3-dev libjack-jackd2-dev \
  libxcb1-dev x11proto-dev
```

Optional runtime bank for MIDI audition: `timgm6mb-soundfont`.

### Windows (10 / 11 x64 & ARM64)

Use a Visual Studio Developer PowerShell with the matching MSVC Qt 6.8+ kit and install dependencies via vcpkg:

```powershell
vcpkg install "ffmpeg[core,avformat,avcodec,openmpt,swresample]:x64-windows" "fluidsynth:x64-windows"
```

Put the Qt kit's `bin` directory on `PATH` before running CTest or launching `somium.exe`.

## Configure, Build & Install

### Ubuntu

```sh
cmake --preset debug -DCMAKE_PREFIX_PATH="<path to Qt SDK kit>"
cmake --build --preset debug
ctest --preset debug
```

Replace `debug` with `release` for optimized builds (`build/release/somium`).

To install to a prefix:

```sh
cmake --install build/release --prefix /usr/local
```

This installs `somium` and all built runtime modules into `bin/`, plus `assets/somium.desktop`, the scalable `somium.svg` icon, and `assets/somium-mime.xml` (WavPack, True Audio, ReCycle globs) under `share/`, and refreshes desktop and MIME databases. Validate staged Linux metadata with `desktop-file-validate` and `xmllint`.

### Windows

```powershell
cmake -S . -B build/release -G "Visual Studio 17 2022" -A x64 `
  "-DCMAKE_PREFIX_PATH=<path to Qt SDK kit>" `
  "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_INSTALLATION_ROOT/scripts/buildsystems/vcpkg.cmake" `
  "-DVCPKG_TARGET_TRIPLET=x64-windows"
cmake --build build/release --config Release
ctest --test-dir build/release -C Release --output-on-failure
```

When packaging on Windows, keep `somium_audio.dll`, `somium_media.dll`, `somium_midi.dll`, `somium_wasapi.dll`, `somium_directsound.dll`, and (if built) `somium_asio.dll` in the same directory as `somium.exe` alongside the required Qt, FFmpeg, and FluidSynth runtime DLLs. Copy Qt's `translations` directory beside `somium.exe` as well: the bundled catalogue only covers Somium's own strings, and Qt draws the standard buttons, the file dialog and the line-edit menu from `qtbase_<language>.qm`.

### CMake Options

| Option | Platform | Default | Effect |
| --- | --- | --- | --- |
| `SOMIUM_PIPEWIRE` | Linux | `ON` | Build `somium_pipewire` module |
| `SOMIUM_JACK` | Linux | `ON` | Build `somium_jack` module |
| `SOMIUM_ASIO_SDK` | Windows | `""` | Path to unpacked Steinberg ASIO SDK (containing `common/iasiodrv.h`) to build `somium_asio` |

## Automated Test Suite (CTest)

Run `ctest --preset debug` or `ctest --preset release`. The suite runs headlessly (`QT_QPA_PLATFORM=offscreen`) and registers up to 31 tests (28 on Windows):

- **Lifecycle & UI**: `app.bootstrap`, `app.lifecycle`, `app.i18n`, `app.typography` (HarfBuzz `locl` fixture for `骨`/`直`/`关`/`刃`), `app.preferences`, `app.theme`, `app.controlstyle_pixels`, `app.searchfield_pixels.{1,2}`, `app.waveform_pixels.{1,1.25,1.5,1.75,2,2.5}`.
- **Audio & Media**: `app.audio`, `app.media.ape_tracker` (checked-in APE + generated MOD/XM/IT/S3M), `app.audio.alsa` (Linux), `app.media` (requires `ffmpeg` on `PATH`).
- **Search, Storage & Metadata**: `app.search`, `app.usertags`, `app.clipdrops`, `app.batch`, `app.metadata`, `app.metadata.compressed` (requires `ffmpeg` on `PATH`).

## Continuous Integration

`.github/workflows/build.yml` builds, tests and packages both desktop targets on every push to `main`, every pull request and every version tag:

| Job | Runner | Work |
| --- | --- | --- |
| Linux x86_64 (GCC) | `ubuntu-24.04` | Qt 6.8.3 via `install-qt-action`, distribution FFmpeg/FluidSynth/ALSA/PipeWire/JACK packages, Release build, full CTest run, staged install packed as `somium-<version>-linux-x86_64.tar.gz` |
| Windows x64 (MSVC) | `windows-2022` | Qt 6.8.3 MSVC kit, vcpkg `ffmpeg[openmpt]` and `fluidsynth` from a persistent binary cache, Steinberg ASIO SDK 2.3.5, Release build, CTest run, `windeployqt` package as `somium-<version>-windows-x64.zip` |
| Publish GitHub release | `ubuntu-24.04` | on `v*` tags only: attaches both packages to the release of that name |

Notes for maintainers:

- The install tree is exported as the `Runtime` component, so packaging runs `cmake --install --component Runtime` and never picks up the FetchContent harfbuzz headers and static libraries.
- The ASIO SDK (2.3.5 at the time of writing) is downloaded from `download.steinberg.net` during the Windows job, verified against a pinned SHA-256 and unpacked outside the workspace; it is never committed, because the Steinberg licence does not allow redistributing the SDK itself. The package step fails if `somium_asio.dll` is missing, so an unlicensed or broken SDK cannot slip through silently. ASIO is a registered trademark of Steinberg Media Technologies GmbH.
- Qt and the vcpkg archives are cached; the vcpkg cache is saved even when the Windows job fails, so a broken build does not force a 40-minute FFmpeg recompile.
- Documentation-only pushes and changes under `translations/` are skipped.
- The Windows GUI tests get one retry of their failures: `app.lifecycle` launches real processes and can lose that race on a shared runner.

## Opt-In Hardware, Stress & Benchmark Harnesses

These commands exercise real audio devices, large files, or performance budgets outside default CI:

```sh
# Audio output & device enumeration
build/release/somium_audio_test --output --media "$(command -v ffmpeg)"
build/release/somium_audio_test --output-devices <backend>
build/release/somium_audio_test --record-output
build/release/somium_audio_test --record-rf64        # writes >4 GiB temp WAV
build/release/somium_audio_test --trigger-output

# Windows native backends (run on Windows with an active output / ASIO driver)
.\build\release\somium_audio_test.exe --windows-output wasapi-shared
.\build\release\somium_audio_test.exe --windows-output wasapi-exclusive
.\build\release\somium_audio_test.exe --windows-output directsound
.\build\release\somium_audio_test.exe --windows-output asio

# Search & metadata stress suites
build/release/somium_search_test --benchmark-index   # 500,000-row SQLite index
build/release/somium_metadata_test --write-large     # 1,000 x 24 MiB WAVE files (~25 GiB TMPDIR)
build/release/somium_metadata_test --write-rf64      # >4 GiB RF64 write-back (~5 GiB TMPDIR)

# Startup & IPC latency measurement (run in the target desktop session)
python3 tools/measure_startup.py build/release/somium
```

Hidden CLI flags recognized by `somium` for test harnesses (omitted from `--help`): `--smoke-test`, `--timing-file <path>` (writes NDJSON trace events such as `startup.cached_view_ready`, `ipc.acknowledged`, `recall.paint_ready`), and `--exit-after-startup` (requires `--profile-dir`).

## Performance Budgets & Release Verification

When qualifying releases or checking performance regressions on local SSD Release builds:

| Area | Target |
| --- | --- |
| Cold start (cached view) | ≤ 250 ms P95 over 10 fresh processes |
| Resident recall / IPC handoff | ≤ 40 ms to first presented frame; `< 20 ms` launcher send-to-ack |
| Hidden idle footprint | ≤ 35 MB resident working set, `< 0.1%` CPU |
| Table scrolling & local filter | ≥ 60 fps on 100,000 rows; ≤ 15 ms filter update |
| First-frame SSD audition | ≤ 30 ms for common formats |
| Global search & live watch | ≤ 50 ms first 500-row page on 500,000-file index; ≤ 2 s local change visibility |
| Metadata write-back integrity | Zero audio corruption across 1,000-file batch and kill-at-boundary recovery |

Platform-specific checks that require real desktop sessions rather than offscreen tests: mixed-DPI monitor moves (100%–250%), Wayland Global Shortcuts portal / X11 grab / Windows global recall, native system tray loss/recovery, physical audio device hotplug / WASAPI exclusive / ASIO hardware, spreadsheet direct TSV paste, DAW clip drag-out (Reaper, Bitwig, Ardour), and NTFS locked-file metadata replacement recovery.
