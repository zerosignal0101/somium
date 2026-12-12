# Playback, Audio Backends & Monitoring

## Supported Formats

Somium decodes audio on demand into 32-bit float PCM at the source sample rate:

- **Lossless audio** — WAV / BWF / RF64 / BW64, AIFF, FLAC, ALAC, WavPack (`.wv`), Monkey's Audio (`.ape`), True Audio (`.tta`).
- **Lossy audio** — MP3, Ogg/Vorbis, Opus, AAC / M4A, WMA / ASF.
- **Video containers (audio track)** — MP4, MKV, WebM.
- **High-resolution & tracker** — DSF and uncompressed DFF (DSD), MOD, XM, IT, S3M.
- **MIDI** — Standard MIDI Files (`.mid`, `.midi`, formats 0–2) rendered via FluidSynth using a SoundFont (`.sf2`).

## Transport & Audition Controls

- **Play / Pause** (`Space`), **Stop**, **Previous**, and **Next** step through visible rows and automatically skip offline entries.
- **Loop** repeats the active file; **A** and **B** (`A` / `B` keys) set independent loop boundaries at the playhead (either chip can be dragged on the waveform, and setting `A` again preserves an existing `B`).
- **Playback → After Track Ends** selects **Play One**, **Sequential**, **Repeat List**, or **Shuffle**.
- **Playback → Keep Position when Switching Files** preserves the playhead timestamp when moving between files (clamped to the new file's duration).
- **Volume & Mute** — Hover and scroll over the volume slider to adjust gain in dB, middle-click to reset to `0 dB`, and click the speaker icon to mute without losing the fader position (moving the fader unmutes automatically).

## Audio Backends & Output Devices

Configure the audio backend and output device under **Preferences → Playback**. Each backend remembers its own chosen output device, so switching backends keeps each selection intact. The active backend appears in the status bar, and **Monitor → Audio Output Details…** inspects the negotiated device or ports, sample rate, channel count, and any rate conversion or fallback.

### Ubuntu (Linux)

| Backend | Behavior |
| --- | --- |
| **Automatic** *(default)* | Uses native **PipeWire** first and falls back to **Qt Multimedia** if PipeWire cannot open a route. |
| **PipeWire** | Opens a native float32 stream at the source sample rate and lists available sinks under **Output device**. |
| **ALSA (direct)** | Opens a hardware or named PCM directly (such as `hw:PCH,0`). The device field is editable for custom ALSA names; run `aplay -l` to list hardware cards. |
| **JACK** | Publishes float output ports to the running JACK server at the server's sample rate and connects to the chosen or default physical playback ports. |
| **Qt Multimedia** | Routes through Qt's desktop audio backend. |

### Windows

| Backend | Behavior |
| --- | --- |
| **Automatic** *(default)* | Tries **WASAPI shared** first and falls back to **Qt Multimedia** if native setup fails. |
| **WASAPI shared** | Low-overhead shared access to any active Windows render endpoint (default listed first). |
| **WASAPI exclusive** | Direct exclusive access preferring the source sample rate. If Windows denies access, release the device in other applications, allow exclusive mode in Windows sound settings, or switch to shared mode. |
| **DirectSound** | 16-bit stereo PCM compatibility path. |
| **ASIO** *(when built with the Steinberg ASIO SDK)* | Uses the selected installed ASIO driver (first two outputs for stereo, or first output on mono devices). |

### Process-Level Overrides

Set environment variables to override the saved backend or device for a single process:

- `SOMIUM_AUDIO_BACKEND`: `qt`, `pipewire`, `alsa`, or `jack` on Ubuntu; `wasapi-shared`, `wasapi-exclusive`, `directsound`, `asio`, or `qt` on Windows.
- `SOMIUM_AUDIO_DEVICE`: Backend-native device or driver name.

Explicit backend or device failures are shown in the dismissible error banner above the workspace rather than failing silently.

## MIDI SoundFont Setup

To audition `.mid` and `.midi` files, select a SoundFont (`.sf2`) under **Preferences → Playback**. In automatic mode, Somium checks for `default-GM.sf2` beside the executable and then for a system General MIDI bank on Ubuntu (for example, `timgm6mb-soundfont`). MIDI track metadata and cue markers are readable in the inspector even without a SoundFont configured.

## Monitoring & Direct Multichannel

Open the **Monitor** menu on the transport bar for real-time audition checks (monitoring effects always reset to bypassed at startup; **Dim** depth is saved per profile):

- **Channel & Stereo Matrix** — Mono Sum `(L+R)/2`, L–R Difference `(L−R)/2`, Mid/Side (Mid on Left, Side on Right), per-channel polarity invert, and stereo headphone crossfeed (700 Hz low-pass blend).
- **Dim** — Attenuates output by a configurable **−12 dB** or **−20 dB**.
- **Direct Multichannel** — Opt-in direct speaker routing when the source file and output device share a matching layout. Falls back automatically to stereo downmix if the device rejects the layout or stereo monitoring is enabled.
- **Solo Source Channel** — Auditions one individual channel (through its native speaker in direct mode, or through stereo/mono output when downmixed). Automatically clears when switching files.

## Loudness & Phase Meter

Enable **Monitor → Show Loudness Meter** to measure the rendered playback stream (post-monitoring and post-volume) using EBU R128:

- **Momentary** (400 ms) and **Short-term** (3 s) loudness in LUFS or relative to −23 LUFS.
- **Integrated** loudness, **Loudness Range (LRA)** (marked provisional during the first 60 s), and **Maximum True Peak**.
- **Stereo Phase Correlation** (400 ms rolling window).

Pausing preserves the current measurement. Seeking, changing files, restarting output, or clicking **Reset Meter** starts a fresh measurement.

## Pitch & Speed

Click **Pitch / Speed** on the transport bar to adjust:

- **Pitch** — `±24` semitones plus `±99` cents fine tuning.
- **Speed** — `25%` to `400%` independently of pitch.

Scroll or middle-drag over values to adjust them, and click **Reset** to return to `0 st`, `0 ct`, `100%`. The waveform and playhead remain in source time.

- **Lock Across Files** — Retains pitch and speed values when auditioning other files instead of resetting on track change.
- **Apply to Exports** — Bakes the active pitch and speed into Quick Crop, Export All Slices, and waveform drag-out exports (updating output duration and cue offsets accordingly).

## Record Playback

Click **Rec** (`Ctrl+R`, unless your desktop already binds `Ctrl+R` to Refresh) during playback to capture Somium's rendered output—including loops, pitch, speed, monitoring, and volume:

- Click the arrow beside **Rec** to choose the output folder and format (**32-bit float WAV** with automatic RF64 above 4 GiB, or **24-bit FLAC**).
- The status bar displays elapsed capture time and estimated file size while recording.
- Pausing playback suspends capture and resumes into the same file when playback continues.
- Stopping capture, changing tracks, reaching end of playback, or exiting cleanly verifies and publishes the recording to a collision-safe filename.
