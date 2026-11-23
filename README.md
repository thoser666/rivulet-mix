# Master Audio Mix — OBS Studio Plugin

**Master bus, master fader and master level meter for OBS Studio 33+ on Windows.**

OBS Studio lacks a native master output fader, master bus or master audio level
meter, so users cannot directly control the total volume of the mixed audio or
see whether the final output is clipping. That feature request has been
rejected / abandoned in OBS core (see
[obsproject/obs-studio#4741](https://github.com/obsproject/obs-studio/pull/4741)
and #1469).

This plugin implements it as a plugin-side **Master Audio Mix**:

- a **master level meter** (with peak hold, per-track meters and a clipping
  indicator) that shows the real level of the final mix,
- a **master output fader** and **mute** for the master bus,
- a real **master bus**: the plugin sums the audio of all six output track
  mixes into its own buffer and feeds it into OBS as an internal source
  ("Master Audio Mix"), which you can hear through OBS audio monitoring or
  on a dedicated output device,
- fully internationalized (i18n) UI via the standard OBS locale system.

> **Note on scope:** OBS provides no post-mix gain API, so the plugin cannot
> insert a gain stage into OBS' built-in stream/recording encoder path. The
> fader controls the level of the *plugin's* master bus (what you monitor /
> route onward). To adjust the actual stream/record level, enable **Trim All
> Sources**: the fader then scales every source's volume (relative to its
> individual fader, which stays intact) and is restored when the mode is
> turned off. The master meter always shows the real mix, so it tells you
> when the actual output is clipping.

## Download

The latest installer (`RivuletMix-<version>-Setup.exe`) and the portable plugin
ZIP are on the [releases page](https://github.com/thoser666/rivulet-mix/releases/latest).
See [Install](#install) for the two-line version.

## Features

| Feature | Description |
| --- | --- |
| Master meter | Post-fader peak of the master bus, dB-scaled, with peak hold. |
| Clipping indicator | Lights up when the pre-fader mix exceeds 0 dBFS. |
| Track meters | Peak level of each of the six output track mixes (1–6). Labels use the track names from OBS' advanced output settings (Settings → Output → Advanced → Audio) and update live. Without a track name, the dock uses the name of the source that is routed to exactly one track (for example "Mic" or "Game"); the tooltip lists every source on the track. Tracks with neither fall back to "Track N". |
| Master fader | 0–150 % linear gain for the master bus. |
| Mute | Silences the master bus. |
| Monitor | Routes the master bus through OBS audio monitoring (Settings → Audio → Monitoring Device). |
| Output device | Plays the master bus directly on any audio device — WASAPI on Windows, PulseAudio/PipeWire on Linux — e.g. headphones or a loopback/virtual cable. |
| Trim All Sources | Optional mode where the master fader scales every source volume (relative to its own fader); base volumes are restored on disable. Clearly warned in the dock. |
| Per-profile persistence | Fader, mute, output device and monitoring are saved per OBS profile (`<profile>/master-audio-mix.json`) and restored on startup and profile switch. |
| i18n | `en-US` and `de-DE` locale files; add more in `data/locale/`. |

The bus is fed into OBS as an internal source of type
`master_audio_mix_source` (name "Master Audio Mix"). The plugin creates it
as a **private** source: it lives for the whole session but is invisible to
OBS' scene/save logic and to the Sources list — a persistent public source
would trip OBS' source-leak detection and abort startup. It is **not**
routed to any output track (see "Feedback" below); monitoring works
regardless.

## How it works

```
6 output track mixes (48 kHz, float)
        │  obs_add_raw_audio_callback(0..5)
        ▼
  per-mix capture buffers          ──►  track meters (1..6)
        │  summed once per audio block
        ▼
  master bus (sum of all mixes)    ──►  pre-fader peak → clipping indicator
        │  master gain / mute (fader)
        ▼
  post-fader peak ──► master meter + peak hold
        │
        ├──► device output (Output Device combo): resample to device
        │     format, push-mode WASAPI write (Audio Monitor architecture)
        └──► obs_source_output_audio(private "Master Audio Mix" source)
              └──► OBS audio monitoring (Monitor button)
```

The audio work happens on OBS' audio thread; the UI reads a mutex-protected
level snapshot at ~30 Hz. The "Master Audio Mix" source uses
`obs_source_set_audio_active` so it runs even though it is not in any scene.

**Why there is no audio drift:** the raw mix callbacks deliver the block that
has just finished mixing, and `data->timestamp` is the *exact* start of the
audio cycle that block belongs to — OBS sets `*out_ts = ts.start` and passes it
straight to the mix callback. OBS can only render the block in the *next*
cycle, so the bus is stamped with the start of that cycle plus a fixed lead.

The lead is not optional. libobs uses three clocks that disagree by a fraction
of a nanosecond per block:

- the audio thread's cycle clock accumulates `audio_frames_to_ns()` over its
  sample counter, so consecutive cycle starts are 21333333 / 21333334 ns apart
  at 48 kHz — there is no exact fixed block length to add;
- `source->audio_ts` is pinned to the exact cycle clock by `discard_audio()`;
- `obs_source_output_audio()` *replaces* whatever timestamp we pass with
  `next_audio_ts_min`, a series advancing by `conv_frames_to_time()` — the same
  truncating division — which therefore drifts away from the cycle clock.

If the smoothed timestamp ever falls below `audio_ts`, OBS calls
`reset_audio_data()`, `audio_ts` lands on the drifting series, and from then on
every single cycle hits `add_audio_buffering()` with a sub-frame offset. That
logs `adding 0 milliseconds of audio buffering (source: Master)` and, once the
lag passes one frame, grows real buffering (`adding 21 ms ...`). It is also not
safe to enter: in OBS 31.1.1 `add_audio_buffering()` leaves `struct ts_info
new_ts` uninitialised and only assigns `new_ts.end` inside its loop, so a
`ticks == 0` call publishes a garbage `ts.end` to `mix_audio()` and
`discard_audio()` for *every* audio source in the process.

A constant 40 ms lead keeps the timestamp ahead of `audio_ts`, so `audio_ts`
stays on the exact cycle clock, `min_ts == ts.start`, and
`add_audio_buffering()` is never entered. The lead stays below
`TS_SMOOTHING_THRESHOLD` (70 ms) because past that OBS stops taking the
push-back path. It only costs latency on the monitoring path; the direct
device output does not use it. The full derivation and the invariants are
documented in [`src/master-mix-ts.h`](src/master-mix-ts.h) and covered by
`tests/test_master_mix_ts.c`.

The direct device output is modelled after the battle-tested architecture of
exeldro's [Audio Monitor](https://github.com/exeldro/obs-audio-monitor)
plugin: lazy device open on the first block, `audio_resampler` from the OBS
mix format to the device format, and push-mode WASAPI writes straight from
the audio thread (100 ms shared-mode buffer, blocks are dropped instead of
stalling when the device runs behind).

Use **either** the *Output Device* combo (direct playback) **or** the
*Monitor Master Bus* button (playback through OBS' monitoring device) —
enabling both plays the master twice.

### Feedback warning

The master bus is the *sum of the track mixes*. The internal source is
created private with zero track routing, so its audio can never re-enter the
sum it is made of — a feedback loop is structurally impossible. Monitoring
does **not** cause feedback either (monitoring is separate from track
mixing).

## Requirements

- OBS Studio 33 or newer for the current plugin layout (OBS 32 and older still
  load the plugin from the legacy locations described in INSTALL.md, but OBS
  will drop those in 34.0)
- Qt6 and `obs-frontend-api` (both provided by the OBS SDK)
- CMake ≥ 3.22
- A C11 and C++17 compiler

## Build

With the [OBS SDK](https://github.com/obsproject/obs-studio/wiki/Install-Instructions) installed:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH="<path-to-obs-sdk>"
cmake --build build --config Release
```

### Development fallback (no SDK installed)

`cmake/FindObsSdk.cmake` prefers the official SDK but falls back to an
obs-studio source checkout plus prebuilt DLLs — convenient for quick builds:

```bash
# headers from a source checkout, binaries from the portable OBS ZIP
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      -DOBS_SOURCE_DIR="<obs-studio checkout>" \
      -DOBS_BIN_DIR="<dir with obs.dll, obs-frontend-api.dll>" \
      -DCMAKE_PREFIX_PATH="<Qt6 prefix>"   # e.g. C:/msys64/mingw64
cmake --build build
```

On Windows, MinGW builds force-include `src/msvc-intrinsics.h` to supply the
few MSVC intrinsics the libobs headers reference without guards (MSVC builds
are unaffected).

The plugin binary lands in `build/` as `master-audio-mix` (`.dll` / `.so`).

## Install

See **[INSTALL.md](INSTALL.md)** for the full guide. The short version: OBS 33
loads third-party plugins from one machine-wide location, one folder per
plugin, with the locales next to the module
([legacy plugin developer info](https://obsproject.com/kb/legacy-plugin-developer-info)):

```
C:\ProgramData\obs-studio\plugins\master-audio-mix\
├── master-audio-mix.dll
└── data\locale\en-US.ini
    data\locale\de-DE.ini
```

The `RivuletMix-<version>-Setup.exe` installer writes exactly that (and removes
any copy left in the legacy `obs-plugins\64bit` location). For a portable OBS,
the same tree goes into `<portable root>\plugins\master-audio-mix\`.

> **Windows toolchain requirement:** the official Windows OBS builds use MSVC
> and ship MSVC-built Qt6 DLLs. A MinGW/GCC build of this plugin cannot load
> in that OBS (C++ ABI mismatch: Qt symbols are imported in GCC mangling, but
> OBS' Qt exports MSVC mangling — the plugin is rejected with
> `Failed to load module` in the OBS log). Build with MSVC against the OBS SDK
> for official Windows OBS installations; MinGW builds are for development
> and testing only. See INSTALL.md.

After a restart you will find **Docks → Master Audio Mix** in OBS. Tick
**Monitor Master Bus** to hear the mix on your monitoring device.

## Tests

The logic that can be tested without OBS is split into two units:

- `src/master-mix-dsp.c` — the DSP core (mixdown, gain/clamp, peak hold).
- `src/master-mix-ts.h` — the timestamp arithmetic that feeds the mixed bus
  back into OBS, extracted so the OBS clock invariants are testable too.

Both are covered by unit tests that build and run standalone:

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

`ctest` runs three suites:

| Test | Covers |
| --- | --- |
| `master-mix-dsp-tests` | Summing of multiple track mixes, unclamped pre-fader peak (real clipping detection), gain/clamp, mute, planar multi-channel layout, silent mixes, peak-hold rise/decay |
| `master-mix-dsp-edge-tests` | Zero channels, zero frames, null source pointers, zero mixes, extreme gain |
| `master-mix-ts-tests` | Truncation identical to libobs, cycle-clock monotonicity, the lead staying inside OBS' 70 ms smoothing window, and a regression guard proving the old formula would drift |

Tests are built by default (`MASTER_MIX_BUILD_TESTS=ON`). The test sources
avoid VLAs and MSVC-specific extensions so the same suite runs in the
Windows/MSVC CI job.

## Continuous Integration (Windows/MSVC)

The GitHub Actions workflow `.github/workflows/msvc-build.yml` builds the
plugin with **MSVC against the official OBS SDK** and uploads the packaged
plugin as an artifact (`master-audio-mix-<version>-windows-x64.zip`, ready to
unzip into OBS' user plugin folder, see INSTALL.md):

1. Downloads pinned **obs-studio sources** and prebuilt **obs-deps / Qt6**
   from the `obsproject/obs-deps` releases, verifying SHA256 checksums.
2. Builds `libobs` + `obs-frontend-api` from those sources and installs the
   SDK "Development" component — OBS no longer ships standalone SDK zips, so
   this is the same approach the official
   [obs-plugintemplate](https://github.com/obsproject/obs-plugintemplate) CI
   uses.
3. Configures the plugin with `find_package(libobs)` / `find_package(Qt6)`
   against that SDK, builds with MSVC (Release), runs the unit tests and
   packages `bin/64bit` + `data/locale` into the artifact zip.

The SDK (download + build, several minutes) is cached with `actions/cache`,
so subsequent runs only rebuild the plugin. To bump the OBS version the
plugin is built against, update `OBS_STUDIO_VERSION` and `OBS_DEPS_VERSION`
in the workflow (and the matching SHA256 hashes in
`.github/scripts/build-windows-msvc.ps1`).

> The artifact is the *installable* Windows build. The MinGW build in
> "Development fallback" above is only for local development and testing —
> it cannot load in the official MSVC-built Windows OBS (C++ ABI mismatch).

## Adding a locale

1. Copy `data/locale/en-US.ini` to `data/locale/<lang>.ini`.
2. Translate the values (keep the keys and the `en-US` fallback).
3. Reinstall the plugin's `data` folder.

## Project layout

```
CMakeLists.txt            Build script
data/locale/              Translation files (en-US, de-DE, …)
src/plugin-main.c         Module entry: source registration, frontend events
src/master-mix.h/.c       Master bus core: capture, sum, gain, metering, trim
src/master-mix-dsp.h/.c   Pure DSP helpers (mixdown, gain/clamp, peak hold) - unit-tested
src/master-mix-ts.h      Bus -> OBS timestamp arithmetic and its invariants - unit-tested
src/master-mix-output.h   Device output interface (Audio Monitor architecture)
src/master-mix-output-win.c / -pulse.c / -null.c
                          WASAPI / PulseAudio (Linux) backend / fallback
src/master-mix-source.c   The "Master Audio Mix" OBS source type
src/master-mix-dock.cpp   Qt dock: meter, fader, mute, device, monitoring
tests/                   Standalone CTest suites (no OBS dependency)
```

## Roadmap

- Persist the trim mode as well (currently only fader/mute/device/monitoring are saved per profile).
- Record the master bus to a WAV/FLAC file (custom output) without feedback.
- Loudness metering (LUFS) and longer peak history.
- macOS device-output backend (CoreAudio) for the master bus.

## License

Copyright (C) 2026 Steffen Brumm.

GPL-2.0-or-later (same as OBS Studio), see [LICENSE](LICENSE).
