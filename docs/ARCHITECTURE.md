# Architecture: the audio path

A short map of what runs where, so a change can be placed before it is written.
The README explains what the plugin does for a user; this is the inside.

## Threads

| Thread | Owns | Never does |
| --- | --- | --- |
| OBS audio thread | the raw mix callbacks (tracks 1-6), the master bus, gain/mute, the limiter, the meters, the timestamp of the bus, the copy into the recorder ring | open a device, touch Qt, wait on a lock longer than 5 ms, open or write a file |
| UI thread (Qt) | the dock, the device list, opening and closing the output device, starting/stopping the recorder (folder check, file creation, detach), settings | read audio buffers directly |
| device and loop timer | reopening a device that is missing or busy, checking the monitoring loop and polling the recorder writer's error flag, once a second | open a device while the audio thread is inside a write |
| recorder writer thread | draining the ring, converting and writing the WAV file, refreshing the header about once a second, finalizing on stop | touch OBS or Qt, hold the audio lock |

The dock reads a level snapshot at about 30 Hz; the audio thread only writes it
under a mutex. The recorder adds one lock-free SPSC ring: the audio thread
pushes planar float frames, the writer thread reads interleaved float frames.
The recorder pointer is swapped under `outputs_mutex`; the UI thread detaches
it under that lock first and only then joins the writer thread, so the audio
thread never sees a destroyed recorder.

## Modules

Each file has one job, and the ones without OBS in them are unit-tested.

| File | Job |
| --- | --- |
| `src/plugin-main.c` | module load: registers the source, initialises the bus, hooks the frontend events, starts the device timer, registers the hotkeys |
| `src/master-mix.c` | the bus itself: raw mix callbacks, gain and mute, solo/PFL listen bus, limiter, meters, monitoring source, recorder glue (start/stop/status/error polling), per-profile settings, trim journal, status line, device retry, monitoring loop check |
| `src/master-mix-source.c` | the private `master_audio_mix_source` that carries the bus into OBS' monitoring |
| `src/master-mix-dsp.c` | mixdown, gain and clamp, gain ramps (10 ms de-zippering for master, monitor and track gains), peak hold, the limiter - no OBS types |
| `src/master-mix-track.c` | per-track fader and mute on the captured track buffers, solo masks and effective mutes (solo overrides stored mutes without changing them), post-gain peaks |
| `src/master-mix-compress.c` | stereo-linked feed-forward master compressor (threshold, ratio, attack, release) |
| `src/master-mix-eq.c` | stereo-linked five-band parametric EQ (low shelf, three bells, high shelf) before the compressor: RBJ biquads, per-band bypass; flat or disabled bands are skipped so 0 dB is bit-transparent; no OBS types |
| `src/master-mix-duck.c` | auto-ducking envelope: trigger track peak lowers the target track |
| `src/master-mix-loudness.c` | RMS, K-weighted momentary/short-term LUFS and 4x inter-sample peak estimate, streaming warning flags |
| `src/master-mix-preset.c` | mixer state defaults, sanitizing and the preset store behind the dock and hotkeys |
| `src/master-mix-ring.c` | bus recorder ring buffer between the audio thread (single producer) and the writer thread (single consumer); lock-free atomics, drops and counts frames when full |
| `src/master-mix-wav.c` | streaming WAV writer: float32 (format tag 3, fact chunk), PCM24 and PCM16 (format tag 1), 32-bit RIFF size limit (4 GB) reported separately from write errors, header refresh and finalize, no OBS types |
| `src/master-mix-recorder.c` | bus recorder writer thread, folder check, unique timestamped file names, automatic split into numbered files at the WAV size limit without a gap, header refresh every second, drain on stop and clean failure reporting; OBS-free, Win32/pthread threads |
| `src/master-mix-ts.h` | the timestamp arithmetic that feeds the bus back into OBS, including the 40 ms lead |
| `src/master-mix-cycle.c` | which audio cycle a block belongs to |
| `src/master-mix-trim.c` | *Trim All Sources*: which source had which volume, and the journal that repairs them after a crash |
| `src/master-mix-device.c` | the device list, the saved selection, which playback paths close the monitoring loop, and which fixes the warning offers |
| `src/master-mix-timer.h` | the device retry and loop check timer |
| `src/master-mix-output.h` | the backend interface: open, write, stop, lost |
| `src/master-mix-output-win.c` | WASAPI backend, push mode, 100 ms shared buffer |
| `src/master-mix-output-pulse.c` | PulseAudio/PipeWire backend |
| `src/master-mix-output-null.c` | the no-op backend for platforms without one |

## The path of one block

```
6 raw mix callbacks (tracks 1-6, 48 kHz float)
  -> per-track capture buffers
  -> track faders/mute (10 ms ramp)     -> track meters (post fader, target post duck)
       in-place solo overlays the mutes; stored mutes stay intact
       PFL branch: raw soloed tracks -> PFL bus -> playback paths only
  -> auto-ducking (trigger track -> target track)
  -> sum                                -> pre-fader peak (reference)
  -> master gain / mute (10 ms ramp)
  -> equalizer (optional, before the compressor)
  -> compressor (optional, before the limiter)
  -> limiter (optional, adjustable threshold/release, default -1 dBFS)
  -> chain peak                         -> clipping indicator (above 0 dBFS)
  -> clamp to +-1
  -> bus recorder ring (WAV writer thread; post clamp, pre monitor volume)
  -> post-fader peak / RMS / LUFS / true peak -> meter, loudness warning, peak hold
  -> per-track monitor outputs (own device, own level, post track fader)
  -> monitor volume (playback only, 10 ms ramp)
       -> device output (resample, backend write)
       -> private source -> OBS monitoring
```

**Solo and PFL** act on the plugin's own paths only. In-place solo replaces the mute mask of the track stage for that block (non-soloed tracks muted, soloed tracks audible regardless of their stored mute) while the stored mute array stays untouched, so clearing the solo restores the previous state. The soloed tracks still pass through the master gain, EQ, compressor, limiter and auto-ducking. PFL leaves the plugin bus, meter and recorder normal and builds a separate listen bus from the raw captured tracks before any track stage; that bus feeds only the playback paths (device output, bus source and monitor outputs) through the monitor volume, with a safety clamp but no fader, mute, ducking or master effect. Solo buttons are runtime-only and reset at startup and profile load; the solo mode is saved per profile and neither is stored in presets.

## Invariants that cost a bug when broken

- The bus timestamp carries a **40 ms lead** ahead of `audio_ts`. Without it OBS
  enters `add_audio_buffering()` every cycle, and in OBS 31.1.1 that function
  publishes an uninitialised `ts.end` for every audio source in the process.
  The derivation is in `src/master-mix-ts.h` and `tests/test_master_mix_ts.c`.
- A device is **opened on the UI thread**, never in the callback: driver init
  can take hundreds of milliseconds and would stall the whole mix.
- The audio path takes the output lock with a **5 ms timeout** and drops the
  block instead of stalling when the device runs behind.
- The bus source has **zero track routing**
  (`obs_source_set_audio_mixers(..., 0)`), so the bus cannot re-enter the sum
  through the mixer. That closes the direct loop only. Monitoring plays the bus
  on OBS' monitoring device, and a **Desktop Audio** source on that same device
  captures it and feeds it back into the tracks - one trip per loop, each
  delayed by the 40 ms lead plus the device and capture buffers. The plugin's
  timer reads the monitoring device from OBS' audio settings
  (`MonitoringDeviceId` in the profile config), compares it with the device of
  every active Desktop Audio source routed to an output track (and with the
  direct output device), and names the loop while they match - it can name the
  loop, not close it. Running the check on the module's timer instead of the
  dock's refresh means it also reaches the OBS log with the dock closed; the
  dock only renders the result. At the warning it offers **Turn Off Monitoring**
and **Change Monitoring Device...** (opens OBS Settings) when monitoring
closes the loop; the choice is `master_mix_device_loop_actions()` in
`src/master-mix-device.c`. A setting of "Default" on either side is
  resolved to the current default endpoint (WASAPI / PulseAudio) before the
  comparison, so a concrete device next to it is not skipped. `echo-scan`
  measures a recording of it.
- The bus source is **private**: a public source that is in no scene trips OBS'
  source-leak detection at shutdown.
- The bus recorder **never does file I/O on the audio thread**: the callback
  only copies the processed bus into the ring (no lock, no allocation). The
  writer thread owns the WAV file. A full ring drops new frames and counts
  them instead of blocking the mix; stop/shutdown detach the recorder under
  `outputs_mutex` before joining the writer thread and finalizing the WAV.
- WAV uses a 32-bit RIFF size field (4 GB). The writer splits automatically
  before the limit into the next numbered file in the same folder and writes
  the refused chunk there, so no frame is lost or duplicated. The UI thread
  polls the active path and updates the status line and the OBS log. If the
  next file cannot be created, the recording stops cleanly with its own status
  message and the current file stays valid.
- *Trim All Sources* writes the pre-trim volumes to a journal **before** OBS
  saves the scene, because OBS saves the scaled volumes first.

## Where the tests are

`tests/` holds one suite per OBS-free module (DSP, timestamps, cycle, trim,
device list, loop path flags, the once-per-appearance log state and the fixes
the warning offers, plus the recorder's ring buffer and WAV writer); the
integration suite drives the recorder thread against real temporary WAV files.
The plugin
build and the headless PulseAudio run (which includes a monitoring-loop case,
`MM_TEST_LOOP=1`) are in `docker/` and in `linux-plugin-build.yml`; the Windows build is in
`msvc-build.yml`, which also smoke-loads the package in a portable OBS
(`.github/scripts/obs-smoke-test.ps1`) and waits for the plugin's load and dock
lines. What neither can do - hear the bus and move the fader in a real session
- is `docs/WINDOWS-HAND-PASS.md`.
