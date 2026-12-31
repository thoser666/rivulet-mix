# Master Audio Mix — OBS Studio Plugin

**Master bus, master fader and master level meter for OBS Studio 33+ on Windows
and Linux x86_64.**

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

<p align="center">
  <img src="docs/dock.png" width="460" alt="Master Audio Mix dock in OBS Studio: master meter, master volume, six track meters with faders, limiter, compressor and auto-duck controls">
</p>

> **Note on scope:** OBS provides no post-mix gain API, so the plugin cannot
> insert a gain stage into OBS' built-in stream/recording encoder path. The
> fader controls the level of the *plugin's* master bus (what you monitor /
> route onward). To adjust the actual stream/record level, enable **Trim All
> Sources**: the fader then scales every source's volume (relative to its
> individual fader, which stays intact) and is restored when the mode is
> turned off. The master meter shows the real level of the final mix, and the
> clipping indicator lights when the output of the bus chain exceeds 0 dBFS.

## Download

The latest release is on the
[releases page](https://github.com/thoser666/rivulet-mix/releases/latest):
`RivuletMix-<version>-Setup.exe` (Windows installer),
`master-audio-mix-<version>-windows-x64.zip` (Windows, portable),
`master-audio-mix-<version>-linux-x86_64.tar.gz` (Linux x86_64, for OBS 33's
`~/.local/share/obs-studio/plugins/`) and
`echo-scan-<version>-windows-x64.exe` (the measurement tool on its own). macOS
is not supported. See
[Install](#install) for the two-line version.

## Features

| Feature | Description |
| --- | --- |
| Master meter | Post-fader peak of the master bus, dB-scaled, with peak hold. The readout switches between peak, RMS and short-term LUFS; the meter warns in the dock when the short-term loudness is above -14 LUFS or the true-peak estimate is above -1 dBTP. |
| Clipping indicator | Lights up when the output of the bus chain exceeds 0 dBFS: the peak after equalizer, compressor and limiter, before the safety clamp and before the monitor volume. It stays dark while the limiter or compressor hold a hot mix below full scale, and Reset Peak clears it. |
| Track meters | Peak level of each of the six output track mixes (1–6). Labels use the track names from OBS' advanced output settings (Settings → Output → Advanced → Audio) and update live. Without a track name, the dock uses the name of the source that is routed to exactly one track (for example "Mic" or "Game"); the tooltip lists every source on the track. Tracks with neither fall back to "Track N". |
| Master fader | 0–150 % linear gain for the master bus. Gain changes fade over 10 ms (click-free) before the EQ, compressor and limiter. Without **Monitor Master Bus** or an **Output Device** it only changes the master meter; it affects OBS' stream/record mix only in *Trim All Sources* mode. |
| Mute | Silences the master bus. Mute and unmute fade over 10 ms instead of clicking; mute reaches exact silence and unmute returns to the stored fader value. |
| Track faders and mute | 0–150 % fader and mute per output track (1–6), applied to the captured track copies in the plugin's master bus. Fader moves and mute fade over 10 ms. The track meter reads post-fader (a muted track reads zero). OBS' own stream/record mix and the per-source source faders are untouched. |
| Solo and PFL | Per-track **S** button on every track row (1–6), a mode selector (in-place or PFL), **Clear solos** and the OBS hotkey *Clear all track solos*. In-place solo mutes the other tracks on the plugin bus through the master chain, including the limiter; a soloed track ignores its stored mute, and clearing the solo restores every stored mute state exactly. PFL keeps the plugin bus normal and plays the soloed tracks pre-fader on the playback paths (output device, OBS monitoring and monitor outputs), from the raw track before its fader, mute and auto-ducking, independent of the master fader and master mute, bypassing the master EQ, compressor and limiter (only the safety clamp and monitor volume apply). Multiple soloed tracks sum in both modes. Solo and PFL never touch OBS' stream/record mix or source volumes, keep auto-ducking working on the plugin bus and leave monitor output settings intact. The mode is saved per profile; active solo buttons are runtime-only and reset at startup and on a profile load. |
| Compressor | Optional stereo-linked feed-forward compressor on the master bus, before the limiter: threshold, ratio, attack and release. Shows its current gain reduction in the dock. Acts on what the plugin outputs and on the master meter, not on OBS' stream/record mix. Off by default, persisted per profile. |
| Parametric EQ | Optional stereo-linked EQ on the master bus, before the compressor and limiter: five fixed bands (low shelf, three bells, high shelf), each with bypass, frequency (20–20000 Hz), gain (−12 to +12 dB) and Q (bells 0.1–10, shelves slope 0.1–1.0). Off by default and flat at 0 dB; a disabled or flat band changes no sample. Acts on the plugin's output and master meter, not on OBS' stream/record mix. Saved per profile and in presets. |
| Limiter | Optional soft limiter on the master bus: instant attack, adjustable release (default 100 ms) and threshold (default -1 dBFS). It keeps a hot mix from hard-clipping, preserves the stereo image (one gain for all channels) and shows its current gain reduction in the dock. Off by default, persisted per profile. It acts on what the plugin outputs (monitoring, direct device output, the master meter); OBS' stream/record mix is unaffected unless *Trim All Sources* is on. |
| Auto-ducking | Optional: lowers one track (the ducked track) in the plugin bus while another track (the speech track) is above -30 dBFS. Amount 0–30 dB; attack and release are fixed at 20 ms / 300 ms. Acts on the plugin's master bus only. Off by default, persisted per profile. |
| Presets and hotkeys | Save the mixer control state (master and monitor gain, mute, tracks, limiter, compressor, equalizer, ducking) under a name, recall it from the preset combo, delete it, or step through presets with the OBS hotkeys *Next mixer preset* / *Previous mixer preset*. *Toggle master mute* is a hotkey too. Presets do not store monitor outputs, meter mode, solo mode, solo buttons, monitoring or the output device, and are stored per profile; the selected preset is saved with the profile and shown again after a restart. |
| Monitor outputs | Up to four extra monitor outputs: each plays one output track (1–6) on its own audio device at its own level, independent of the master fader and of the other outputs. A device that is missing or lost is reopened by the plugin's timer. Like the main device output, these paths act on the plugin bus, not on OBS' stream/record mix. |
| Monitor | Routes the master bus through OBS audio monitoring (Settings → Audio → Monitoring Device). Do not monitor to the device that OBS records as Desktop Audio: that device plays the bus and captures it again, which is the reverb this plugin cannot prevent - the dock and the OBS log warn while that is the case, see [Feedback warning](#feedback-warning). |
| Monitor volume | 0–100 % level of the playback paths only (OBS monitoring and the output device), applied after the limiter and faded over 10 ms. The master meter, the clipping indicator and OBS' stream/record mix are unaffected — the headphone level while the master fader keeps its meaning, and the only volume that does not change the stream while *Trim All Sources* is on. |
| Output device | Plays the master bus directly on any audio device — WASAPI on Windows, PulseAudio/PipeWire on Linux — e.g. headphones or a loopback/virtual cable. A device that is busy or disappears is kept selected and reopened automatically. |
| Bus recorder | Records the processed master bus (after gain, equalizer, compressor, limiter and safety clamp, before the monitor volume) to a WAV file: 32-bit float, 24-bit PCM or 16-bit PCM, at the OBS mix rate. Start/stop and the target folder/format are in the dock and saved per profile. The audio thread only copies into a ring buffer; a writer thread writes the file. Paths with umlauts and other special characters work on Windows (UTF-8 is decoded to UTF-16). Each file is created exclusively; a name collision uses the next numeric suffix and never overwrites an existing file. The status line shows the active file (kept visible while another message is shown) and reports a missing folder, write errors or the WAV size limit without stopping the audio path. WAV files are limited to 4 GB by the RIFF header (about 3.1 hours at 48 kHz stereo 32-bit float). Before the limit the writer closes the current file and continues automatically in the next numbered file (`...-1.wav`, `...-2.wav`, ...) in the same folder without a gap; the status line and the OBS log show the new active file. If no new file can be created, the recording stops cleanly with its own status message. WAV only; no FLAC encoder is bundled. |
| Trim All Sources | Optional mode where the master fader scales every source volume (relative to its own fader); base volumes are restored on disable. Clearly warned in the dock. Because OBS saves the scene with the scaled volumes *before* the plugin sees the exit event, the pre-trim volumes are journaled per profile and put back on the next start; the mode itself is resumed when the whole journal could be applied (a session that ended without restoring), and stays off after a regular exit. Journal format v2 links each entry by the source's OBS **UUID**, so a source that was renamed between two sessions still gets its volume back; the name is only the fallback for entries written by the older, name-only format. Switching the scene collection while trimming is treated like a profile switch: the pre-trim volumes go back onto the sources before OBS writes the outgoing collection, so that file is saved untrimmed instead of keeping the scaled volumes with no journal entry to repair them. |
| Status line | Shows the active recording file (kept visible next to other messages until the recording stops) and the failures that would otherwise only reach the OBS log: an output device that could not be opened or stopped working, settings that could not be saved, a trim journal that could only be applied in part, *Trim All Sources* finding no routed source, or the recorder's missing folder, write errors and 4 GB WAV size limit. Colour-coded by severity and dismissible. The core reports the message id plus its arguments, the dock turns that into text from `data/locale`, so the line follows the UI language like every other label. |
| Per-profile persistence | Fader, monitor volume, mute, track faders/mute, solo mode, limiter, compressor and equalizer settings, ducking, meter mode, presets (and the selected preset), monitor outputs, output device, monitoring and the recorder folder/format are saved per OBS profile (`<profile>/master-audio-mix.json`) and restored on startup and profile switch. Active solo buttons are not saved and reset at startup and on a profile load. The file also carries the trim journal (base volumes, mode, fader used) that repairs source volumes after a session which ended while *Trim All Sources* was active. |
| i18n | `en-US` and `de-DE` locale files; add more in `data/locale/`. |

The bus is fed into OBS as an internal source of type
`master_audio_mix_source` (name "Master Audio Mix"). The plugin creates it
as a **private** source: it lives for the whole session but is invisible to
OBS' scene/save logic and to the Sources list — a persistent public source
would trip OBS' source-leak detection and abort startup. It is **not**
routed to any output track (see "Feedback" below); monitoring works
regardless.

## How it works

The inside - threads, modules, the path of one audio block and the invariants
that cost a bug when broken - is mapped in
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

```
6 output track mixes (48 kHz, float)
        │  obs_add_raw_audio_callback(0..5)
        ▼
  per-mix capture buffers          ──►  track meters (1..6)
        │  per-track fader/mute (10 ms ramps; in-place solo overlays mutes)
        │  PFL branch: raw soloed tracks -> PFL listen bus -> playback paths
        │  summed once per audio block
        ▼
  master bus (sum of all mixes)    ──►  pre-fader peak (reference)
        │  master gain / mute (fader)
        ▼
  equalizer (optional, before the compressor)
        │
  compressor (optional)            ──►  gain reduction → dock
        │
  limiter (optional, -1 dBFS)      ──►  gain reduction → dock
        │  chain peak → clipping indicator
        │  clamp to ±1 (safety net)
        ├──► bus recorder ring (WAV writer thread; pre monitor volume)
        ▼
  post-fader peak ──► master meter + peak hold
        │
        │  monitor volume (playback only, after the limiter)
        ├──► device output (Output Device combo): resample to device
        │     format, push-mode WASAPI write (Audio Monitor architecture)
        └──► obs_source_output_audio(private "Master Audio Mix" source)
              └──► OBS audio monitoring (Monitor button)
```

The audio work happens on OBS' audio thread; the UI reads a mutex-protected
level snapshot at ~30 Hz. The "Master Audio Mix" source uses
`obs_source_set_audio_active` so it runs even though it is not in any scene.

The optional **limiter** sits between the fader and the meters. Six summed
tracks plus the fader can easily exceed 0 dBFS, and a hard clamp turns that
into broadband distortion. The limiter instead holds the bus at -1 dBFS: the
attack is instantaneous (per sample, no look-ahead - so no added latency and
no pre-ringing), the gain returns through a 100 ms one-pole release, and one
gain serves every channel so the stereo image does not shift. The dock shows
the current reduction ("Limiter -3.2 dB") while it is working. The bus is
still clamped afterwards as a safety net.

The optional **EQ** sits between the fader and the compressor: a low shelf,
three bells and a high shelf, all stereo-linked, with frequency, gain and Q
(bells) or slope (shelves) per band and a bypass per band. It is off by
default; a disabled band or one at 0 dB is skipped entirely, so a flat EQ
leaves the bus bit-identical. It acts on the plugin's output and master
meter, not on OBS' stream/record mix.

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
plugin: `audio_resampler` from the OBS mix format to the device format and
push-mode WASAPI writes straight from the audio thread (100 ms shared-mode
buffer, blocks are dropped instead of stalling when the device runs behind).

The device itself is opened when it is selected (UI thread), not in the audio
callback: driver init and format negotiation can take hundreds of
milliseconds and would stall the whole mix. The Windows backend refuses an
endpoint whose shared-mode format is not 32-bit float (it would write
garbage), and the audio path only takes the output lock with a 5 ms timeout.
If a device cannot be opened, the failure is reported in the OBS log, in the
dock's status line and to the caller - and the open is repeated by itself,
after one second and then with a growing delay of up to a minute. A busy
endpoint (another application holding it in exclusive mode) frees up on its
own, and a device that stays unusable must not cost the UI thread more than
that. Selecting the device again retries immediately.

A device that is not connected at startup (unplugged, or a new endpoint id after
a re-plug, a driver reinstall or re-pairing a Bluetooth headset) keeps its saved
selection: the *Output Device* list shows it as "Not connected" instead of
falling back to *Off*, and the output opens by itself as soon as the device is
back: the plugin checks the device list once a second on its own timer, so a
closed dock does not stop the retry. Asking the user to select
a device that is not in the list yet cannot help. The same holds when a device
disappears while it is playing: the backend notices it (an invalidated WASAPI
client, a PulseAudio stream that left `READY` or was moved to another sink),
the status line says that the device stopped working, the selection stays and
the device is reopened once it is back.

On Linux three PulseAudio-specific traps are handled explicitly: the combo box
id `default` is resolved to the server's actual default sink name before the
stream is created (`default` is not a sink, and PulseAudio rejects it), a
connection only counts as started once the stream reports `READY`, because
`pa_stream_connect_playback()` fails asynchronously and returns success for a
sink that does not exist, and a stream that is no longer on the sink it was
opened on counts as lost, because a removed sink does not terminate the stream -
the server moves it to another sink, and without the comparison the mix would
keep playing on a device nobody selected. All three are covered by a headless
runtime test, see [Headless PulseAudio test](#headless-pulseaudio-test).

Use **either** the *Output Device* combo (direct playback) **or** the
*Monitor Master Bus* button (playback through OBS' monitoring device) —
enabling both plays the master twice.

**Monitor volume** (0–100 %) scales both of those playback paths after the
limiter and leaves the master meter, the clipping indicator and OBS'
stream/record mix untouched. It is mainly there for *Trim All Sources*: in that
mode the master fader sets the level that goes into the stream and the bus gain
is fixed at unity, so without it there would be no way to turn the headphones
down without changing the stream. 100 % plays the mastered bus unchanged and
0 % is a silent monitor path; the range has no boost on purpose, because a gain
above the limiter would only clip again.

### Feedback warning

There are two loops, and only one of them is closed off.

**The direct loop is impossible.** The master bus is the *sum of the track
mixes*, and the internal source is created private with zero track routing, so
its audio cannot come back into the sum it is made of through the mixer.

**The monitoring loop is possible, through the operating system.** *Monitor
Master Bus* plays the bus on OBS' monitoring device, and OBS records **Desktop
Audio** by capturing what plays on a device. When both are the same device — the
default on a fresh profile, where both are "Default" — the bus is played,
captured as Desktop Audio, mixed into the tracks, and summed into the bus again.
Each trip adds the monitoring delay: the 40 ms timestamp lead plus the device and
capture buffers. One trip is a slap-back echo, several decaying trips are
reverb, and at a monitor volume near 100 % with Desktop Audio source at 100 % the
loop gain reaches about 1 and it howls.

The plugin names this case. Its timer reads the monitoring device from OBS'
audio settings, compares it with the device of every active Desktop Audio
source that is routed to an output track, and with the direct output device -
so the check runs with the dock closed too and writes one warning line per
appearance to the OBS log. An open dock shows a red warning that names the
source and the device, and says which setting to change for the path that
closes the loop. An OBS setting of "Default" is resolved to the endpoint the
system plays on right now, so a concrete device next to it is compared with the
real default instead of being skipped. The loop itself stays: the plugin owns
neither OBS' monitoring nor the capture source.

When monitoring closes the loop, the warning also offers two buttons: **Turn
Off Monitoring** unchecks **Monitor Master Bus**, and **Change Monitoring
Device...** opens OBS Settings so the Monitoring Device can be changed there.
Both appear only while monitoring closes the loop; a loop through the direct
output device keeps the **Output Device** combo in the dock as its fix and
shows no monitoring button.

What to check, in this order:

1. **Settings -> Audio:** the *Monitoring Device* and the *Desktop Audio* device
   have to be different devices (headset for monitoring, speakers for Desktop
   Audio).
2. Or turn **Desktop Audio** off and capture only the applications you need.
3. Do not enable *Monitor Master Bus* and *Output Device* at the same time; that
   plays the bus twice without any loop.
4. Lower **Monitor volume**: it scales the playback path only, so it lowers the
   loop gain without touching the stream.

Measure it instead of guessing: record 10 s with monitoring on, convert the
recording to WAV and run `echo-scan` on it (see [Measuring the echo in a
recording](#measuring-the-echo-in-a-recording)). It reports the copy at its
delay and strength; the same recording with monitoring off reports none.
`master-mix-echo-tests` covers that signal shape - one copy at 40 ms, and a
decaying chain of them as a loop produces.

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

> **Unsigned build:** neither the installer nor the DLLs are code-signed, so
> Windows SmartScreen may show "Windows protected your PC" on the first start
> (*More info → Run anyway*). The release notes carry the SHA-256 checksum of
> every file; `Get-FileHash <file> -Algorithm SHA256` reproduces it. Each file
> also carries a **build provenance attestation**, signed by the release
> workflow itself: `gh attestation verify <file> --repo thoser666/rivulet-mix`
> proves that this exact file came out of this repository's release run and
> not from anyone else's build.

> **Windows toolchain requirement:** the official Windows OBS builds use MSVC
> and ship MSVC-built Qt6 DLLs. A MinGW/GCC build of this plugin cannot load
> in that OBS (C++ ABI mismatch: Qt symbols are imported in GCC mangling, but
> OBS' Qt exports MSVC mangling — the plugin is rejected with
> `Failed to load module` in the OBS log). Build with MSVC against the OBS SDK
> for official Windows OBS installations; MinGW builds are for development
> and testing only. See INSTALL.md.

After a restart you will find **Docks → Master Audio Mix** in OBS. Tick
**Monitor Master Bus** to hear the mix on your monitoring device.

## Reporting a problem

Attach the log: it names the plugin version, the audio format and every device
the plugin opened, and that is what a report is about. Use the
[bug report form](https://github.com/thoser666/rivulet-mix/issues/new?template=bug_report.yml),
or write the same facts by hand. For a feature or a question, use the
[feature form](https://github.com/thoser666/rivulet-mix/issues/new?template=feature_request.yml)
- it asks for no log, because there is none to attach.

**A security problem is not a bug report.** If OBS can be made to crash on
purpose, the audio output can be corrupted, or the installer or the release
pipeline can be abused, do not open an issue: report it privately, as
[SECURITY.md](SECURITY.md) describes.

**What to attach**

- The complete OBS log of the session, not the lines that look relevant.
  **Help → Log Files → Show Log Files** opens the folder
  (`%APPDATA%\obs-studio\logs` on Windows, `~/.config/obs-studio/logs` on
  Linux); the newest `YYYY-MM-DD HH-MM-SS.txt` is the current session.
- If OBS itself closed, the text log from the `crashes` folder next to it. A
  `.dmp` holds the memory of the process, so attach it only when asked for.

**What to remove first**

Open the log before posting, and replace your user name and paths
(`C:\Users\<name>`, `/home/<name>`), device names that identify you, scene,
source and profile names, and any server addresses, URLs or stream keys. Keep
the `[Master Audio Mix]` lines and the audio lines around them intact - shorten
a name instead of deleting a line.

**What the issue should say**

- Plugin version, OBS version and system, and that the plugin was self-built if
  it was.
- Whether OBS closed or only the sound stopped, and the dock's status line if
  one was shown.
- Steps to reproduce, and how often it happens if it is not every time.

The retry attempts are written at debug level; attach a debug log when you can
reproduce the problem with one.

## Tests

The logic that can be tested without OBS is split into OBS-free units, none of
which depends on OBS or Qt:

- `src/master-mix-dsp.c` — the DSP core (mixdown, gain/clamp, peak hold,
  limiter).
- `src/master-mix-ts.h` — the timestamp arithmetic that feeds the mixed bus
  back into OBS, extracted so the OBS clock invariants are testable too.
- `src/master-mix-cycle.c` — audio cycle tracking: when a set of per-track
  blocks is one complete OBS cycle, and when a mix that stopped firing counts
  as silent.
- `src/master-mix-trim.c` — the *Trim All Sources* bookkeeping: base volumes
  and the journal that repairs them after a session that ended while
  trimming.
- `src/master-mix-eq.c` — the parametric master-bus EQ: five fixed bands
  (low shelf, three bells, high shelf), RBJ biquads, stereo-linked, flat or
  disabled bands skipped so 0 dB is bit-transparent.
- `src/master-mix-device.c` — the output device policy: what a stored selection
  does on load (open, wait for the device, or nothing), when a recheck is due,
  and how long a failed open waits before it is repeated.
- `src/master-mix-ring.c` — the bus recorder's single-producer/single-consumer
  ring buffer between the audio thread and the writer thread.
- `src/master-mix-wav.c` — the streaming WAV writer (32-bit float, 24-bit PCM,
  16-bit PCM), including header refresh and finalize.
- `src/master-mix-recorder.c` — the recorder's writer thread and file naming,
  driven by the OBS glue in `src/master-mix.c`.

Because the suites link only against those units, they build and run without
the OBS SDK — on any Linux/macOS machine with a C compiler, and in the
Windows/MSVC CI job:

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

`ctest` runs seventeen suites:

| Test | Covers |
| --- | --- |
| `master-mix-dsp-tests` | Summing of multiple track mixes, unclamped pre-fader peak, gain/clamp, mute, planar multi-channel layout, silent mixes, peak-hold rise/decay, limiter (below-threshold passthrough, instant attack per sample, stereo image, release recovery, invalid arguments), monitor volume (the documented playback order: the level snapshot and the limiter come first, so the meter does not move when the headphones are turned down; the 0–100 % slider mapping and its clamp; unity, halving, full mute, invalid arguments) |
| `master-mix-dsp-edge-tests` | Zero channels, zero frames, null source pointers, zero mixes, extreme gain |
| `master-mix-ts-tests` | Truncation identical to libobs, cycle-clock monotonicity, the lead staying inside OBS' 70 ms smoothing window, and a regression guard proving the old formula would drift |
| `master-mix-cycle-tests` | Completion independent of block order, one cycle per timestamp, the first cycle never waiting for silence, silence after two missed cycles, a late block replacing the silence, out-of-range mixes |
| `master-mix-trim-tests` | Add/find/remove (swap removal), gain-relative rebase, target volumes, journal capture (unnamed sources skipped, duplicate names deduped, UUIDs recorded), one entry per UUID and per name, a renamed source matched by UUID, a deleted source whose name was reused *not* inheriting its volume, format v1 entries falling back to the name, a name-only source kept but counted and expiring after three starts, retirement of applied entries, the load policy for profile switches and resuming the mode, and the scene-collection switch (base volumes restored before OBS saves, nothing carried into the next collection) |
| `master-mix-device-tests` | Load policy for a stored output device (no selection, `default`, a present device, one that is missing from a usable list, and no list at all yet), the recheck interval (due right away when the device was never checked, not before the interval, and not postponed forever by a clock that moved backwards), the delay before a failed open is repeated (one to two seconds at first, growing with every failure, capped instead of growing without bound), and which playback paths close the loop for a Desktop Audio source (monitoring only, output device only, both, none; with a concrete id and with `default` resolved against the current endpoint), the `default` keyword check, the once-per-appearance log state (one line per appearance, reset when the loop ends, NULL state safe), and which direct fixes the loop warning offers for monitoring and output-only loops (both buttons when monitoring closes the loop, none for output-only) |
| `master-mix-loudness-tests` | Loudness and peak measurement: initialisation and silence, RMS and peak of a constant and a sine, the true-peak estimate between samples (4x interpolation), the K-weighted loudness calibration in LUFS, the streaming warning flags (short-term LUFS above -14, true peak above -1 dBTP) and the dB conversions |
| `master-mix-compress-tests` | Master-bus compressor: below the threshold the signal passes through, the ratio reduces above it, one gain for all channels (stereo image), release recovery, reset clears the envelope, parameter sanitising and degenerate inputs |
| `master-mix-duck-tests` | Auto-ducking envelope: a quiet trigger stays idle, a sustained trigger settles at the amount, release returns to unity, amounts differ, zero amount never ducks, NaN and out-of-range values fall back, reset and NULL safety, odd frame sizes match, a NaN trigger is inactive |
| `master-mix-eq-tests` | Parametric EQ: band defaults and sanitising (range, NaN, shelf slope), flat and disabled bands bit-transparent, bell gain at the centre frequency, bell selectivity, low and high shelf response, stereo-linked channels with silence, reset, invalid arguments, extreme settings and Nyquist clamping |
| `master-mix-preset-tests` | Preset store: defaults, sanitising clamps (including the EQ bands), NaN fallback, add/find/replace, name rules and limits, remove |
| `master-mix-track-tests` | Per-track faders and mute: gain clamp, gain and peak, mute zeroes the buffer and reads zero, planar stereo layout, NULL gains and mute fallbacks, NULL and empty safety, zero and NaN gain, solo masks (bit clamping, inactive bits), effective mutes for no solo, single and multiple solos, solo overriding a stored mute, stored mutes restored when the solo clears, and soloed tracks summing while other tracks are zero |
| `master-mix-ring-tests` | Recorder ring buffer: init validation, planar-to-interleaved copy, short and long blocks, partial blocks and partial reads across wrap-around, wrap-around over many small blocks, overflow drops with drop counter, missing planes as silence, and a concurrent producer/consumer stress test (run under TSAN) |
| `master-mix-wav-tests` | WAV writer with real temporary files: float32 (with fact chunk), PCM16 and PCM24 headers and sizes, short and long blocks, clamping/NaN, header refresh mid-recording, finalize, exclusive file creation, invalid arguments, the RIFF 4 GB size limit and a failed write stream |
| `master-mix-recorder-tests` | Recorder writer thread against real temporary files: path building, partial blocks below the writer chunk, several push blocks, ring wraparound, automatic split into numbered files without a gap, exclusive file names and a writer-thread write failure (`RLIMIT_FSIZE` on POSIX) |
| `master-mix-integration-tests` | The real `master-mix.c` against the OBS stubs: preset apply and cursor, trim recall while *Trim All Sources* is active, monitor-output lifecycle and retries, loop detection through monitor outputs, the settings round trip (including `preset_index`, recorder folder/format, EQ bands and bad values), the clipping indicator after compressor and limiter, the EQ in the master bus (flat pass-through, low-shelf boost, old profile files without EQ keys load flat), in-place solo (single and multiple solos, mute restore, solo overriding mute, limiter interaction), PFL (pre-fader and pre-mute playback bus independent of the master fader/mute, limiter bypass with safety clamp, plugin bus unchanged), solo with auto-ducking, monitor outputs and presets, solo mode persistence and solo button reset at startup/profile load, and the bus recorder (start/stop, WAV content matching the post-limiter meter, PCM16, missing folder with the audio still running, shutdown finalizing the file) |
| `master-mix-echo-tests` | The self-test of `echo-scan` (a tool, not a suite of the plugin): it generates noise with and without a delayed copy, writes it as 16-bit and 32-bit float WAV, mono and stereo, and checks that the detector reports the right lag (40 ms, 90 ms) and ignores a clean or a silent recording; a copy at -6 dB and one at -12 dB sit below the default threshold and above a lowered one; a monitoring loop at 0.9 gain is reported and one at 0.5 gain needs the lowered threshold; a bar of music with changing notes is not reported, which is the case the default is calibrated against; and `--compare` blames the monitoring path only when the copy is in one of the two recordings |

Tests are built by default (`MASTER_MIX_BUILD_TESTS=ON`). The test sources
avoid VLAs and MSVC-specific extensions so the same suite runs in the
Windows/MSVC CI job. Without an OBS SDK the configure step says so and
generates the tests only; the plugin target needs the SDK (see INSTALL.md).

### Measuring the echo in a recording

`echo-scan` is not an FFmpeg filter - FFmpeg has none. It is a small C tool in
this repository (`tests/echo-scan.c`), and CMake builds it. In the steps below
FFmpeg does one thing only: it converts the OBS recording into the WAV file
that the tool reads. The tool does the measurement.

It looks for a late copy of the audio: it correlates the signal with itself
from 10 ms to 200 ms in up to eight half-second windows spread over the
recording, and reports the strongest lag and its correlation. That turns the
reverb from the monitor path into a number - if monitoring goes to the device
OBS records as Desktop Audio, the bus reaches the mix twice, and the copy
shows up at the monitoring latency.

Build the tool once. No OBS SDK is needed: without one, CMake builds the tests
and this tool only. The Windows build of the tool also ships with every
release as `echo-scan-<version>-windows-x64.exe`, so a user of a published
build does not have to compile it.

```bash
cmake -S . -B build
cmake --build build --target echo-scan
```

Then convert the recording and measure it:

```bash
# FFmpeg converts only: OBS records MKV/MP4, the tool reads WAV.
ffmpeg -i recording.mkv -ac 1 -ar 48000 recording.wav

# The tool measures. It is where CMake put it:
#   Ninja or MinGW:  build/echo-scan
#   Visual Studio:   build/Release/echo-scan.exe
build/echo-scan recording.wav
```

#### What the number means

The scan correlates the **first difference** of the signal, not the signal
itself. A delayed copy survives that - the filter is linear - but a steady
bass note or a kick loses most of its energy, and with it the period that
would otherwise look like a delay. Without that filter, loud drums scored
0.74 at 18 ms and were reported as a copy.

For a copy of gain g the score is `g / (1 + g^2)`: both signals are in the
normalisation, so 0.5 is the ceiling for a single copy.

| Score | What it is |
| --- | --- |
| 0.0 | nothing repeats |
| 0.1 to 0.2 | music, speech or drums: a rhythm, but no delayed copy |
| 0.3 to 0.45 | a copy at about -6 dB |
| 0.5 | a copy at the same level; `FAIL` starts here |
| 0.8 | a monitoring loop at 0.9 gain |

Measured on this machine, mono, 48 kHz: 40 passages of a 119 minute music
recording score 0.19 or less - one passage reaches 0.67 at a lag that only 1
of 8 windows shares, so it still passes; 68 s of speech scores 0.05; 30 s of
loud drums 0.02. A silent recording stops with `error: nothing to analyse`
(exit 2).

`FAIL` needs both: 0.50 or more, and the same lag in most of the windows. A
copy at the same level does that, and so does a loop that nearly runs away.

#### Finding a quiet copy: record with and without monitoring

A normal monitoring loop is about -6 dB, which is inside the range music
reaches on its own, so one recording cannot be judged against a fixed bar.
Record the same material twice - 30 s with **Monitor Master Bus** off, then
30 s with it on, same sources, same device, same settings otherwise - and
compare them:

```bash
build/echo-scan --threshold 0.30 --compare with-monitoring.wav without.wav
```

The tool scans both recordings, takes the delay it finds in the one with
monitoring, and asks the other recording for that same delay. `FAIL` (exit 1)
means the loop adds a copy the other recording does not have; a copy both
recordings share is something else repeating. The lag and both scores are
printed, so the result can be read and not only used.

A 30 ms copy at -6 dB reached 0.42 in speech (8 of 8 windows), 0.33 in loud
drums (5 of 8) and 0.39 in music (8 of 8); all three fail at 0.30. Speech,
drums and all 40 music passages pass at 0.30 without the copy, so that bar is
low enough for a quiet loop and still above the material.

The exit status matches the verdict - 0 clean, 1 late copy (with `--compare`:
a copy only the recording with monitoring has), 2 bad input - so a script can
use it. `--threshold`, `--min-lag-ms`, `--max-lag-ms` and `--compare` change
the bar, the range and the mode. `build/echo-scan --selftest` runs the detector's own checks
on the binary you just built; `master-mix-echo-tests` runs them in CI without
a recording and without OBS.

The suites can be built harder (GCC/Clang, still without any SDK):

```bash
cmake -S . -B build -DMASTER_MIX_TESTS_WERROR=ON                   # warnings are errors
cmake -S . -B build -DMASTER_MIX_TESTS_SANITIZE=thread             # ThreadSanitizer
cmake -S . -B build -DMASTER_MIX_TESTS_SANITIZE=address,undefined  # ASan + UBSan
```

## Continuous Integration (Linux)

`.github/workflows/linux-tests.yml` runs the seven suites on Ubuntu 24.04
without downloading the OBS SDK, three ways: plain with `-Werror`, under
ThreadSanitizer (`-DMASTER_MIX_TESTS_SANITIZE=thread`) and under
AddressSanitizer + UndefinedBehaviorSanitizer
(`-DMASTER_MIX_TESTS_SANITIZE=address,undefined`, with `halt_on_error=1` for all
three runtimes). A race or memory error introduced into the extracted
bus/trim logic then fails CI instead of only showing up in a live OBS session.

The same workflow has a second job, `Text checks`, that runs the two text
checks once instead of per matrix leg. `.github/scripts/check-locale.pl`: every
`MasterAudioMix.*` key the code uses has to exist in every locale file, no
locale may define a key the code never uses, every value containing whitespace
has to be quoted, and a translation has to name the same `%1`…`%4` arguments as
`en-US` does for that key - a key that is added or renamed in one place only
would otherwise ship as a raw key or a blank label, and a translation that loses
an argument shows an empty spot in the status line. `release.yml` runs the same
check in its version job, before anything is built.

`.github/scripts/check-docs.pl` guards the other half of that: `README.md`,
`INSTALL.md` and the release-notes template each state which OBS version a
release is for, and they had drifted apart (two said 33+, `INSTALL.md` still
promised "28 or newer" while the installer only writes OBS 33's layout). The
script fails on an OBS version below the oldest one the module runs on (30), on
a "tested with" pin below the release floor (33), and on a file that never
names the floor at all. Because the workflow above ignores Markdown-only
changes, `.github/workflows/docs-check.yml` runs that check on its own when a
`.md` file changes - a docs-only commit still gets checked, without starting
the sanitizer legs for a README edit.

`.github/scripts/check-docker-pin.pl` holds the container to one base, because
the Linux release job does not build a container of its own - it calls
`docker/run.sh`, the same script a local run uses. The check fails on a second
`Dockerfile` anywhere, on a digest or an `ARCH_SNAPSHOT` that disagrees with
`docker/Dockerfile`, on another `archlinux:` reference in a document or a
workflow, and on a `docker build`/`run`/`pull` that bypasses the script. A
second base would build the release from something the checks never ran on, and
nothing else would notice; `test-check-docker-pin.sh` exercises each case on a
fixture. `release.yml` runs the same check in its version job, so a tag with a
broken pin fails before either platform is built.

`.github/workflows/linux-plugin-build.yml` builds the plugin itself on the same
runner image, against Ubuntu's `libobs-dev` (OBS 30) plus `libpulse-dev` and
Qt6: with `-DCMAKE_PREFIX_PATH=/usr/lib/x86_64-linux-gnu/cmake` the config
packages of `libobs` and `obs-frontend-api` resolve, and the job builds the real
`master-audio-mix` target, linked with `-Wl,--no-undefined` so a libobs or
libpulse symbol the plugin cannot resolve fails the build instead of the plugin
load in OBS. It is the only job that compiles
`src/master-mix-output-pulse.c`. That file needs a byte FIFO, which OBS keeps
in an internal header whose name changed: `util/circlebuf.h` up to OBS 32,
`util/deque.h` from 33 on (`circlebuf.h` was removed upstream).
`src/obs-ring-buffer.h` includes whichever header the installed OBS ships and
exposes one type and four calls for both, so the backend builds against every
version from 30 through the current release.

### Headless PulseAudio test

The same job then runs `.github/scripts/pulse-headless-test.sh`, a real runtime
test of the Linux backend (no GPU, no desktop session needed):

1. starts a private PulseAudio daemon (own `XDG_RUNTIME_DIR`, `PULSE_SERVER`
   unset so a session server cannot be measured by accident) with a
   `module-null-sink` sink, which becomes the default sink;
2. installs the freshly built `master-audio-mix.so` into a throw-away OBS
   configuration and selects the default sink the way a user does - through
   `master-audio-mix.json` (`"output_device": "default"`), which
   `master_mix_load_settings()` applies on `FINISHED_LOADING`;
3. starts OBS under Xvfb (llvmpipe) and waits for a sink input named
   "Master Audio Mix" to appear, then asserts that it is uncorked - the
   backend only uncorks once a full target buffer of real audio blocks was
   pushed;
4. fails the job if OBS logged a module load error or an `undefined symbol`;
5. runs a second time with `MM_TEST_DEVICE=mm_no_such_sink` and
   `MM_TEST_EXPECT_FAILURE=1`: the sink is not in the server's list, so the
   plugin must keep the selection without opening anything, report it in the
   dock's status line (the dock logs the text it displays, because a headless
   run cannot look at it) with the device id substituted, and put no stream on
   the server. That is the regression test for a stored device that is gone:
   dropping it silently and opening it anyway (which can only fail) both fail
   here.
6. runs a third time with `MM_TEST_LATE_DEVICE=mm_late_sink`: that sink does not
   exist when OBS starts, so the selection has to be kept first, and the sink
   is then created while OBS runs. The plugin must notice it and open it
   without anyone touching the dock or the device list - and push audio into
   it. That is the regression test for the device housekeeping running on the
   plugin's own timer instead of the dock's meter refresh, which only ever ran
   while the dock was polling.
7. runs a fourth time with `MM_TEST_LOST_DEVICE=mm_lost_sink`: the sink is
   unloaded while the master is playing on it. PulseAudio does not terminate
   the stream, it moves it to another sink and the stream stays `READY`, so the
   backend detects the loss by comparing the stream's sink with the one it
   opened on; the dock's status line has to name the device, the selection has
   to stay - no fallback to another sink, the profile still names it, the retry
   waits for the id - and the sink is then created again, which has to reopen
   the device and push audio into it. The reopen has to land in that sink: the
   plugin's own `Started output in '<sink>'` line has to name it again, and the
   check counts the lines because the first open logged the same one - a stream
   that exists on some other sink does not pass. That is the regression test for
   the lost path, which had no runtime coverage before.
8. runs a fifth time with `MM_TEST_LOOP=1`: the throw-away scene collection has
   a Desktop Audio source on the default sink, monitoring is on and the master
   gain is 0 (so the detected loop stays silent). The core's timer has to put
   exactly one `monitoring loop` line into the OBS log that names the source,
   the device and the monitoring path, and must not repeat it while the loop
   stays. That is the runtime test for the loop check that no longer needs the
   dock.

Each run keeps its own work directory (OBS log, PulseAudio log, the throw-away
OBS configuration), so a failed job uploads the whole log instead of the tail
the step prints: `pulse-logs` in this workflow, `linux-run-logs` in
`release.yml`.

The check is deliberately end-to-end instead of a unit test: the PulseAudio
backend cannot be exercised without a server, and the interesting mistakes are
API misuse that compiles cleanly. It found the first one: `output_start()`
passed the combo box id `"default"` to `pa_stream_connect_playback()` instead
of the sink name it had just resolved, so PulseAudio failed the connection
asynchronously while the log still claimed "Started output". Run it locally on
any Linux box with `obs`, `pulseaudio` and `xvfb` installed, or through the
Docker setup below:

```bash
bash .github/scripts/pulse-headless-test.sh build/master-audio-mix.so data/locale
```

### Docker: the same checks without a Linux install

`docker/` runs the Linux checks against the **current OBS release** in
one container, so a Windows or macOS checkout needs only a running Docker
engine - no WSL distribution with OBS, Qt and PulseAudio installed, and no host
toolchain.

The image is Arch Linux because its `obs-studio` package is the current
upstream release (33.0.3 when this was written) and, unlike Ubuntu's
`libobs-dev` (still OBS 30) or the official OBS .deb/PPA (no headers), it
contains the headers, the `libobs`/`obs-frontend-api` CMake packages and the
`obs` binary in one package. The plugin is therefore compiled and linked
against exactly the OBS that then loads it in the headless test, and the
`LIBOBS_API_MAJOR_VER >= 33` code paths (monitoring API, plugin layout) are
compiled on Linux too instead of only by the Windows job. The hosted CI keeps
using Ubuntu's OBS 30 on purpose: it is the oldest OBS the module still compiles
and runs against (the audio monitoring is compiled out below 33), so the two
together cover the whole range a release can land in. The base image is pinned by tag and digest in `docker/Dockerfile`, and the package repositories are pinned to the same day in the Arch Linux Archive, so `pacman -Syu` installs the same package bytes in a rebuild a year later - `obs-studio` included. The two pins move together and `docker/run.sh` refuses a Dockerfile where their dates disagree; the entrypoint prints the SDK version it found, so a green run names the OBS it was green against. `.github/scripts/check-docker-pin.pl` keeps it that way: one Dockerfile, no other base named anywhere, no second build path next to `docker/run.sh`.

| Step | What runs |
| --- | --- |
| `plugin` | configure + build `master-audio-mix` against that OBS with `-Werror` and `-Wl,--no-undefined`; asserts that the PulseAudio backend was compiled |
| `locale` | `.github/scripts/check-locale.pl`: every `MasterAudioMix.*` key the code uses exists in every locale file, no locale defines a key the code never uses, every value containing whitespace is quoted, and every value names the same `%1`…`%4` arguments as `en-US` |
| `docs` | `.github/scripts/check-docs.pl`: the OBS requirements in `README.md`, `INSTALL.md` and the release-notes template agree with what ships - nothing below OBS 30, and the release floor of 33 named in every one of them |
| `tests` | configure with `-DMASTER_MIX_TESTS_WERROR=ON`, build, run the seven suites through `ctest` (no SDK needed) |
| `tsan` | the same suites under ThreadSanitizer (`-DMASTER_MIX_TESTS_SANITIZE=thread`) - the `tsan` leg of the Linux test workflow |
| `asan` | the same suites under AddressSanitizer + UndefinedBehaviorSanitizer (`-DMASTER_MIX_TESTS_SANITIZE=address,undefined`), with the same `TSAN_OPTIONS`/`ASAN_OPTIONS`/`UBSAN_OPTIONS` as CI, so a sanitizer report fails the step instead of only warning |
| `pulse` | `.github/scripts/pulse-headless-test.sh` against the module built by `plugin`, five times: a working device, a device that is not connected, a device that appears while OBS runs, one that is unloaded while the master plays on it and comes back, and a monitoring loop that has to be logged once with source, device and path. Every run keeps its `obs.log` and `pulse.log` in `build/docker/pulse/<run>/`, which is what a failed CI run uploads |
| `all` (default) | every step above, in that order: `locale`, `docs`, `plugin`, `tests`, `tsan`, `asan`, `pulse` |

Only the toolchain lives in the image; the checkout is bind-mounted at `/src`,
so editing code needs no rebuild. Build output goes to `build/docker/`, which
is git-ignored and does not disturb a host build in `build/`.

```bash
bash docker/run.sh            # builds the image on first use, then runs everything
bash docker/run.sh tsan       # only the ThreadSanitizer run (asan: ASan + UBSan)
bash docker/run.sh pulse      # only the headless PulseAudio test
REBUILD=1 bash docker/run.sh  # rebuild the image after editing docker/Dockerfile
```

The wrapper works from Git Bash as well: it sets `MSYS_NO_PATHCONV` and converts
the mount path with `cygpath`, so the container path `/src` is not rewritten
into a Windows path. It also starts the container with
`--security-opt seccomp=unconfined`: ThreadSanitizer turns ASLR off through
`personality()`, and Docker's default seccomp profile blocks that call, which
makes every test abort with "unable to disable ASLR". The container still runs
as an unprivileged user. From a POSIX shell the two commands are equivalent to
running the steps listed above:

```bash
docker build -t rivulet-mix-linux -f docker/Dockerfile .
docker run --rm -v "$PWD:/src" rivulet-mix-linux all
```

OBS runs as an unprivileged user (uid 1000) inside the container, and the
PulseAudio test keeps its private daemon, configuration and logs in a temporary
directory, so nothing leaks into or out of the image.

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
4. Builds `RivuletMix-<version>-Setup.exe` with Inno Setup and runs
   `.github/scripts/installer-check.ps1`: silent fresh install, upgrade over
   the latest published release, legacy-copy cleanup, silent uninstall with
   another plugin left untouched, and the portable zip layout. The same check
   runs in the Windows job of `release.yml`; what remains manual is in
   [docs/INSTALLER-CHECK.md](docs/INSTALLER-CHECK.md).

The SDK (download + build, several minutes) is cached with `actions/cache` —
only the SDK directories (install prefix, obs-deps, Qt6), never the plugin
build tree or the downloaded archives — so subsequent runs only rebuild the
plugin. To bump the OBS version the
plugin is built against, update `OBS_STUDIO_VERSION` and `OBS_DEPS_VERSION`
in the workflow (and the matching SHA256 hashes in
`.github/scripts/build-windows-msvc.ps1`).

Those versions are pinned on purpose, so nothing here notices when OBS changes
its plugin API. `.github/workflows/obs-next.yml` covers that: every Monday it
asks GitHub for the newest obs-studio release (a beta counts, that is the early
warning) and the newest obs-deps release, reads the SHA256 of the three
archives from the release assets, and builds the plugin against that SDK. A week
with no new release builds nothing, and a red run is the message. It publishes
nothing, uploads no artifact and is no required check.

> The artifact is the *installable* Windows build. The MinGW build in
> "Development fallback" above is only for local development and testing —
> it cannot load in the official MSVC-built Windows OBS (C++ ABI mismatch).

### Releases

Pushing a tag `v<major>.<minor>.<patch>` runs
`.github/workflows/release.yml`: it builds the plugin per platform — Windows
with the same MSVC/OBS SDK setup as the job above (installer +
`master-audio-mix-<version>-windows-x64.zip`, and `echo-scan.exe` as
`echo-scan-<version>-windows-x64.exe`), Linux against the current OBS
release in the `docker/` image, checked in a headless OBS first
(`master-audio-mix-<version>-linux-x86_64.tar.gz`) — and publishes all four
files on one GitHub release. A tag with a suffix (`v1.1.0-rc1`) is published as
a pre-release - see [Pre-releases](#pre-releases) below. macOS is not built:
the plugin has no macOS support (the output backend there is the null backend),
so no file is published for it. Only tags publish; the branch jobs just upload
a workflow artifact.

Each release also carries `master-audio-mix-<version>.cdx.json`, a CycloneDX
SBOM written by `.github/scripts/write-sbom.ps1` from the versions the job was
given: the obs-studio SDK and the obs-deps release (Qt 6, FFmpeg and SIMDe are
inside it), plus the SHA-256 of every released file. It is listed in
`SHA256SUMS` and covered by the attestation like the other files. It records
what the build used; it does not scan the DLL's imports.

The release text is not the commit list: `.github/release-notes-template.md`
holds what every version shares (downloads table, requirements, install steps,
notes), and the job fills in the version, the SHA-256 checksums of the four
built files and the version's own section from `CHANGELOG.md`. A tag whose
version has no `## <version>` section in the changelog fails the job (for a
pre-release the section of its base version counts, see below), so the notes are
written while the changes are still fresh — move `## Unreleased` to
`## <version> — <date>` before tagging.

```bash
git tag -a v1.1.0 -m "Rivulet Mix 1.1.0"
git push origin v1.1.0
```

#### Pre-releases

A pre-release is the same build as the release, only tagged and marked
differently: `v1.1.0-rc1`, `v1.1.0-beta.2`. `release.yml` accepts
`v<major>.<minor>.<patch>[-suffix]` and uses the whole version, suffix included,
so it ends up in the file names, in `data/manifest.json` and in the string the
module logs on load - the Windows and Linux jobs compare that against what they
built. The publish job creates the release with `--prerelease`, so GitHub shows
it as *Pre-release* and it never becomes the *Latest* release:
`/releases/latest` keeps pointing at the last final version.

Two things follow from the suffix:

- `project(VERSION ...)` in `CMakeLists.txt` only accepts numbers, so the
  numeric part is used there; everything a user sees keeps the full string.
- The release notes use the changelog section of the **base version**:
  `v1.1.0-rc1` is documented by `## 1.1.0`, because that is the release it
  previews. An exact `## 1.1.0-rc1` section wins when it exists, and a version
  with neither fails the job like any other.

```bash
git tag -a v1.1.0-rc1 -m "Rivulet Mix 1.1.0-rc1"
git push origin v1.1.0-rc1
```

To redo one, delete the release before the tag is re-pushed
(`gh release delete v1.1.0-rc1`): the publish job creates it, it does not
replace an existing one.

## Adding a locale

1. Copy `data/locale/en-US.ini` to `data/locale/<lang>.ini`.
2. Translate the values (keep the keys, the `en-US` fallback and the `%1`…`%4`
   placeholders of the status messages). Put double quotes around every value
   that contains a space: OBS' text lookup ends an unquoted value at the first
   whitespace, so `Master Audio Mix` would be read as `Master`
   (`.github/scripts/quote-locale.pl` does it for you).
3. Run `perl .github/scripts/check-locale.pl` (or `bash docker/run.sh locale`):
   it fails on a key the code uses but the file does not define, on a key
   nothing uses any more, on a key defined twice, on a value that needs quotes,
   on placeholders that differ from the ones `en-US` uses on that key and on a
   number above `%4` (no `.arg()` call fills it, so it stays literal). CI runs
   the same check.
4. Reinstall the plugin's `data` folder.

## Project layout

```
CMakeLists.txt            Build script
data/locale/              Translation files (en-US, de-DE, …)
src/plugin-main.c         Module entry: source registration, frontend events
src/master-mix.h/.c       Master bus core: capture, sum, gain, metering, trim
src/master-mix-dsp.h/.c   Pure DSP helpers (mixdown, gain/clamp, peak hold, limiter) - unit-tested
src/master-mix-ts.h      Bus -> OBS timestamp arithmetic and its invariants - unit-tested
src/master-mix-cycle.h/.c Audio cycle tracking (complete cycle, silent mixes) - unit-tested
src/master-mix-trim.h/.c  Trim bookkeeping and the persisted journal - unit-tested
src/master-mix-output.h   Device output interface (Audio Monitor architecture)
src/master-mix-output-win.c / -pulse.c / -null.c
                          WASAPI / PulseAudio (Linux) backend / fallback
src/obs-ring-buffer.h     OBS byte FIFO: util/circlebuf.h (≤32) or util/deque.h (33+)
.github/scripts/         CI helper scripts (headless PulseAudio runtime test)
src/master-mix-source.c   The "Master Audio Mix" OBS source type
src/master-mix-dock.cpp   Qt dock: meter, fader, mute, device, monitoring
tests/                   Standalone CTest suites (no OBS dependency, build without the SDK)
                         and echo-scan.c, the recording scanner
```

## Roadmap

- Longer peak history ([#78](https://github.com/thoser666/rivulet-mix/issues/78)).
- macOS device-output backend (CoreAudio) for the master bus ([#79](https://github.com/thoser666/rivulet-mix/issues/79)).

## License

Copyright (C) 2026 Steffen Brumm.

GPL-2.0-or-later (same as OBS Studio), see [LICENSE](LICENSE).
