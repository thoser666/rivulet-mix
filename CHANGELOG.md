# Changelog

## Unreleased

### Added

- **Solo and PFL per track.** Every track row (1–6) has an **S** button, with a mode selector, an active-solo indicator, **Clear solos** and an OBS hotkey *Clear all track solos*. In-place solo mutes the other tracks on the plugin bus through the master chain, including the limiter; a soloed track ignores its stored mute and clearing the solo restores the stored mute states exactly. PFL keeps the plugin bus, meter and recorder normal and plays the soloed tracks pre-fader on the playback paths (output device, OBS monitoring and monitor outputs), independent of the master fader and master mute, bypassing the master EQ, compressor and limiter (only the safety clamp and monitor volume apply). Multiple soloed tracks sum, auto-ducking keeps working on the plugin bus, monitor outputs and presets are not disturbed, and OBS' stream/record mix and source volumes stay untouched. The solo mode is saved per profile; the solo buttons are runtime-only and reset at startup and on a profile load. Covered by unit tests for solo masks and effective mutes and integration tests for in-place solo, PFL, ducking, presets, monitor outputs and settings.
- **Click-free gain ramps.** Master fader and mute, monitor volume and the six track faders and mutes now fade to a new gain over 10 ms instead of jumping in one sample. This removes mute clicks, preset-recall clicks and zipper noise while a fader is dragged. A change during a running fade continues from the current gain, mute reaches exact silence, unmute returns exactly to the stored fader value, and the first block after start or a profile load starts at the target without a fade-in. The ramp runs before the EQ, compressor and limiter, so the meter, limiter and outputs see the smoothed signal.
- **Bus recorder (WAV).** The dock records the processed master bus (after gain, equalizer, compressor, limiter and safety clamp, before the monitor volume) to a WAV file: 32-bit float, 24-bit PCM or 16-bit PCM, at the OBS mix rate. The audio thread only copies into a lock-free ring buffer; a separate writer thread converts and writes the file, refreshes the header about once a second and finalizes it on stop or shutdown, so a valid WAV is left even after an unclean stop. Folder and format are saved per profile. The status line shows the active file, a missing folder and write errors (disk full or removed drive) while the audio path keeps running. WAV only (no FLAC encoder is bundled). WAV files are limited to 4 GB by the RIFF header (about 3.1 hours at 48 kHz stereo 32-bit float); before the limit the writer splits to the next numbered file without a gap.
- **Automatic WAV split at the 4 GB limit.** When the next chunk would exceed the RIFF size limit, the writer finalizes the current file and continues in the next numbered file (`...-1.wav`, `...-2.wav`, ...) in the same folder. The refused chunk is written into the new file, so no frame is lost or duplicated at the split. The status line and the OBS log show the new active file. If no new file can be created, the recording stops cleanly with its own size-limit warning and the current file stays valid.
- **Bus recorder tests.** New recorder-only tests cover path building, partial blocks below the writer chunk, several push blocks, ring wraparound, automatic split into numbered files without a gap, exclusive file names and a write error in the writer thread (`RLIMIT_FSIZE` on POSIX). The ring tests now cover partial reads across wraparound and a concurrent producer/consumer stress test that runs under TSAN; the WAV tests cover exclusive file creation and the RIFF 4 GB limit.
- **Parametric EQ on the master bus.** Optional stereo-linked five-band EQ (low shelf, three bells, high shelf) in the plugin bus before the compressor and limiter. Each band has bypass, frequency (20-20000 Hz), gain (-12..+12 dB) and Q (0.1-10 for bells, shelf slope 0.1-1.0 for shelves); off by default. A disabled band or one at 0 dB is skipped, so a flat EQ leaves the bus bit-identical. The settings are saved per profile and in presets; profile files from earlier versions load with the EQ off and flat. Acts on the plugin's output and master meter, not on OBS' stream/record mix.

### Fixed

- **The bus recorder failed on Windows paths with umlauts or other special characters.** Recording paths cross the dock and core as UTF-8, but the Win32 calls used the ANSI code page. Folder checks, file creation and cleanup now convert the path to UTF-16, so such folders and file names work.
- **A recording file could be overwritten by a name collision.** The recorder checked whether a file existed and then opened it, which left a race. The WAV file is now created exclusively; on a collision the recorder moves to the next numeric suffix and never truncates an existing file.
- **The active recording path disappeared from the status line when another message arrived.** A device warning or save error replaced the recording message. The dock now reads the active recording from the recorder state and keeps its path visible alongside the other message until the recording stops.
- **The 4 GB WAV size limit was reported as disk full.** The writer now flags the RIFF size limit separately. The recorder splits automatically before the limit; if no new file can be created it shows its own warning with the file path instead of the write-failure message. The file stays valid and a new recording can be started.
- **The WAV write-failure test used `/dev/full` and could remove the device when run as root.** It now writes to a read-only stream, which makes the real `fwrite` fail safely without a special device.

- **The clipping indicator lit while the limiter or compressor held the level.**
  It now shows the output of the bus chain: the peak after compressor and
  limiter, before the safety clamp. It lights only when that output still
  exceeds 0 dBFS and stays dark while the limiter or compressor pull a hot mix
  below full scale. Found in the Windows hand pass for 1.1.1.
- **The percent label under the master fader could be stale.** Recalling a
  preset, stepping presets by hotkey or starting OBS with a saved gain moved
  the fader but left the label at the value from before - 100 % while the fader
  was at 80 %, for example. The label now follows the fader whenever the
  controls are re-read (preset recall, hotkey, restart, profile switch). Found
  in the Windows hand pass for 1.1.1.
- **The preset combo forgot the selected preset on restart.** The selected
  preset index is now saved with the profile (`preset_index` in
  `master-audio-mix.json`) and restored on load, so the combo shows the preset
  the controls came from instead of the first one. Found in the Windows hand
  pass for 1.1.1.

## 1.1.1

### Added

- **Mixer controls on the plugin bus.** Per-track faders and mute (1–6, with post-fader track meters), an adjustable limiter (threshold -20..0 dBFS, release 10..1000 ms), an optional master compressor before the limiter (threshold, ratio, attack, release, gain reduction readout), auto-ducking one track while another track is above -30 dBFS, and up to four per-track monitor outputs (own device, own track, own level). All of these act on the plugin's master bus and playback paths, not on OBS' own stream/record mix. Every value is persisted per profile.
- **More meter readings and a streaming warning.** The dock's master readout switches between peak, RMS and short-term LUFS (K-weighting, ~3 s window), with a true-peak estimate (4x interpolation). A warning appears while short-term loudness is above -14 LUFS or true peak is above -1 dBTP.
- **Mixer presets and hotkeys.** Save, recall and delete mixer control states (master and monitor gain, mute, limiter, compressor, ducking, track faders/mute) per profile. OBS hotkeys toggle master mute and step to the next/previous preset; the dock follows hotkey changes through a revision counter.
- **Master fader tooltip.** The dock's master fader tooltip and the README
  now say what the fader changes: without **Monitor Master Bus** or an
  **Output Device** only the master meter, and OBS' stream/record mix only
  with **Trim All Sources**.
- **The plugin warns when monitoring closes the loop.** The monitoring device
  is read from OBS' audio settings (`MonitoringDeviceId` in the profile) and
  compared with the device of every active Desktop Audio source that is routed
  to an output track - and with the direct output device. The check runs on the
  plugin's own timer, so it works with the dock closed: the OBS log gets one
  warning line per appearance, and an open dock shows a red warning that names
  the source and the device and says which setting to change for the path that
  closes the loop (Monitoring Device, Output Device, or both). That is the
  monitor-path reverb: the bus is played on a device, captured again and summed
  into itself. "Default" is resolved to the endpoint the system plays on right
  now - WASAPI's default render endpoint on Windows, the default sink on
  PulseAudio - so a source on "Default" also matches a concrete monitoring or
  output device that is that endpoint, and the reverse, without opening a
  device. The headless PulseAudio test now also sets up a Desktop Audio source
  on the default sink with monitoring on (`MM_TEST_LOOP=1`) and asserts one log
  line naming source, device and path, not repeated across timer ticks.
- **Direct fixes at the loop warning.** When monitoring closes the loop, the
  dock's red warning now carries two buttons: **Turn Off Monitoring** unchecks
  **Monitor Master Bus** at once, and **Change Monitoring Device...** opens OBS
  Settings so the Monitoring Device can be changed there. Both appear only
  while monitoring closes the loop; a loop through the direct output device
  keeps the **Output Device** combo in the dock as its fix and shows no
  monitoring button. The choice is the pure `master_mix_device_loop_actions()`
  and is covered by `master-mix-device-tests`.
- **Windows smoke-load before publish.** `msvc-build.yml` and the Windows job
  of `release.yml` now start the official portable OBS Studio 33.0.3 with the
  built package and wait for `[Master Audio Mix] loaded successfully` and
  `dock created` in the OBS log (`.github/scripts/obs-smoke-test.ps1`). A DLL
  that compiles but does not load in OBS fails the build before the hand pass,
  not at a user.
- **`echo-scan --compare`.** Two recordings of the same material, one with
  monitoring and one without, are scanned together: the tool takes the delay it
  finds in the recording with monitoring and asks the other one for the same
  delay. A copy only the first recording has is the monitoring loop (exit 1); a
  copy both share is something else repeating (exit 0). That replaces "scan
  both with `--threshold 0.30` and compare the lags by eye", and the self-test
  covers both outcomes.
- **Release gate for the Windows hand pass.** A tag fails before either
  platform is built unless `docs/hand-pass/<version>.md` exists and nothing in
  `src/`, `CMakeLists.txt`, `cmake/`, `data/` or `installer/` changed since the
  commit that record names. A dry run stays possible without it, because it
  builds the package the pass is done on.
- **One check for the pinned OBS versions.** The two workflow files, the
  `$Pinned*` constants and the parameter defaults in
  `build-windows-msvc.ps1` have to agree; a half-done version bump now fails a
  text check instead of the next tag.
- **Installer check.** [docs/INSTALLER-CHECK.md](docs/INSTALLER-CHECK.md) tests
  the package around the DLL: fresh install, upgrade, the legacy
  `obs-plugins\64bit` copy, uninstall and the portable zip. The text checks
  fail when the installer stops removing that copy while the checklist still
  claims it does.
- **Installer check in CI.** `.github/scripts/installer-check.ps1` runs in
  `msvc-build.yml` and in the Windows job of `release.yml`. It builds the
  installer on every Windows build and checks silent fresh install (installed
  tree byte-identical to the zip, manifest and setup version), upgrade over
  the latest published release, legacy-copy cleanup with another plugin left
  untouched, silent uninstall (plugin folder and legacy copies removed, other
  plugin kept), and the portable zip layout. What needs a real OBS session -
  seeing the dock in Docks, the *Apps & features* entry and uninstalling
  through it - stays in the manual pass.
- **Feature form.** `.github/ISSUE_TEMPLATE/feature_request.yml` for ideas and
  questions, which have no log to attach. `check-issue-forms.pl` keeps both
  forms valid and keeps the security pointer in the bug form.
- **Architecture note.** [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) maps the
  threads, the modules and the path of one audio block; the text checks fail
  when a module has no row in it.
- **CodeQL for C and C++.** `.github/workflows/codeql.yml` analyzes the plugin
  with the Linux build against `libobs-dev` as its build step, so the ring
  buffer, the DSP edge cases and the timestamp arithmetic are read statically
  as well - the sanitizer jobs only find what a test run executes. Weekly and
  on every push, not yet a required check.
- **`echo-scan`, a measurement for the monitor-path reverb.** The tool in
  `tests/echo-scan.c` takes a recording (WAV, 16-bit or float, mono or stereo)
  and correlates it with itself from 10 ms to 200 ms in up to eight windows
  spread over the recording. It prints the strongest lag and its correlation,
  `PASS` below the threshold and `FAIL` above, and exits 0/1/2 so a script can
  use it: that turns "there is a reverb" into a number.
  `master-mix-echo-tests` covers the detector with generated signals (clean,
  40 ms, 90 ms, copies at -6 dB and -12 dB, silence, 16-bit and float WAV, a
  loop at 0.9 and one at 0.5 gain, and a bar of music), so CI runs it without a
  recording and without OBS.
- **`echo-scan` ships with the release.** Every release now carries
  `echo-scan-<version>-windows-x64.exe` as a file of its own - not in the
  plugin zip, where it would sit next to the DLL. It is named in the release
  notes, listed in `SHA256SUMS` and in the SBOM, and the Windows job runs its
  self-test before anything is published.

### Fixed

- **`echo-scan` reported `FAIL` for ordinary music and for loud drums.** The
  threshold was 0.30 with a 2 ms lag floor, where 40 passages of a 119 minute
  music recording peaked at 0.10 to 0.70 on their own, and a kick drum
  reached 0.74 at 18 ms because a 55 Hz tone has a period inside the range.
  The scan now runs from 10 ms over up to eight windows, correlates the first
  difference so a steady tone loses its period, and `FAIL` needs 0.50 - a copy
  at the same level, since a copy of gain g scores g / (1 + g^2) - plus the
  same delay in most windows. The same music now scores 0.19 or less (one
  passage 0.67, shared by 1 of 8 windows), speech 0.05, loud drums 0.02. A
  30 ms copy at -6 dB still scores 0.33 to 0.42, so the with/without-
  monitoring comparison at `--threshold 0.30` finds it. `README.md` and
  `INSTALL.md` say what each score means.

- **The feedback warning was wrong about monitoring.** `README.md` claimed a
  feedback loop was "structurally impossible" and that monitoring cannot cause
  feedback. The direct loop is closed (the bus source has zero track routing),
  but monitoring plays the bus on the monitoring device, and a **Desktop Audio**
  source on that same device captures it and sums it back into the tracks - the
  bus then contains itself, delayed by the 40 ms lead plus the device and capture
  buffers. One trip is a slap-back echo, several are reverb, and near unity loop
  gain it howls. `README.md`, `docs/ARCHITECTURE.md` and `INSTALL.md` say what is
  closed, what is not, and how to check it (monitoring device vs Desktop Audio
  device, Desktop Audio off, lower monitor volume). `master-mix-echo-tests` now
  also covers that signal shape: a decaying loop at 0.5 and at 0.9 loop gain is
  reported at the loop delay, so the measurement the docs point at is tested.

### Changed

- **`INSTALL.md` matched against the installer.** The guide named an OBS SDK zip
  that OBS no longer ships, promised OBS 28 as a floor, counted five release
  files where there are six (the SBOM is one of them), and left the generated
  `data\manifest.json` out of the manual install. It now builds the SDK with
  `build-windows-msvc.ps1`, installs with `cmake --install`, and names what the
  installer really writes. `docs/INSTALLER-CHECK.md` unpacks the portable zip
  into `plugins\` - it already carries the `master-audio-mix\` folder.
- **One text check for the Docker base.** `.github/scripts/check-docker-pin.pl`
  fails when a second `Dockerfile` appears, when the digest or `ARCH_SNAPSHOT`
  disagrees with `docker/Dockerfile`, when a document or workflow names another
  `archlinux:` base, or when a workflow builds, pulls or runs a container
  without going through `docker/run.sh`. The Linux release job already used that
  script, so the release and the local checks build one base - this is the check
  that keeps it so. `test-check-docker-pin.sh` covers each rule on a fixture;
  both run in the text-checks job and in the release version job.
- **The Docker image is pinned on both halves.** Next to the base image digest,
  `docker/Dockerfile` now names the Arch Linux Archive snapshot of the same day,
  so `pacman -Syu` installs the package bytes of that snapshot instead of
  whatever the mirrors carry on the day of the build. The Linux release build
  and the OBS version it links against are therefore the same in every rebuild;
  a fix or a new OBS reaches the image only by moving both pins. `docker/run.sh`
  stops a build whose image date and snapshot date disagree.

## 1.1.0 — 2026-12-10

### Added

- **Monitor volume** (0–100 %) for the playback paths only: OBS monitoring and
  the direct output device are scaled after the limiter, while the master
  meter, the clipping indicator and OBS' stream/record mix stay untouched.
  It is the headphone level that does not change what goes on stream - in
  particular with *Trim All Sources*, where the master fader sets the stream
  level and the bus gain is fixed at unity, so there was no way to turn the
  monitoring down at all. Persisted per profile like the other controls.
- **Checked downloads.** Every release now carries `SHA256SUMS` next to the
  three packages and `LICENSE`, plus a build provenance attestation for all of
  them. `sha256sum -c SHA256SUMS` verifies the files, and
  `gh attestation verify <file> --repo thoser666/rivulet-mix` shows that this
  build came out of this repository's release run and was not repacked or
  rebuilt by someone else. The packages themselves stay unsigned.
- **SBOM.** Every release carries `master-audio-mix-<version>.cdx.json`, a
  CycloneDX software bill of materials: the OBS SDK version and the obs-deps
  release the module is built against (Qt 6, FFmpeg and SIMDe ship inside
  that release), plus the SHA-256 of every file. When a CVE is published for
  one of those libraries, this says which release to look at.

### Fixed

- A profile whose saved output device is not connected at startup (unplugged,
  or a new endpoint id after re-plugging it into another port, reinstalling the
  driver or re-pairing a Bluetooth headset) no longer reports a failed open on
  every start. Retrying the selection could not work: the device is not in the
  dock's list any more. The selection is kept
  instead - the Output Device list shows it as "Not connected" instead of
  falling back to "Off" - and the device is opened by itself, checked once a
  second, as soon as it is available again.
- An output device that is present but cannot be opened (busy - another
  application holds it in exclusive mode - or a format the backend refuses) is
  no longer left silent until the user picks it again: the open is repeated by
  itself after one second and then with a growing delay of up to a minute, and
  the status line says why nothing is playing.
- A device that disappears while it is playing is noticed instead of failing
  silently. The backend latches it (an invalidated WASAPI client, a PulseAudio
  stream that left `READY` or was moved to another sink), the status line
  reports that the device stopped working, the selection stays and the output is
  reopened as soon as the device is back. Previously every block was dropped
  without a word, so the direct output simply stayed silent.
- The retries above run on the plugin's own timer instead of the dock's meter
  refresh. With the dock closed, a device that was missing or busy was never
  opened again and a device that stopped working went unnoticed for the whole
  session. The dock still shows the status line, but nothing about the output
  depends on it being open.
- The release packages carry the licence text. The plugin is GPL-2.0-or-later,
  but the zip, the Linux tarball and the installer shipped only the module and
  its data, so whoever unpacked one distributed it without the licence.
  `LICENSE` now sits next to the module in all three, and the release job fails
  when it is missing or is not the GPL text.

## 1.0.0 — 2026-12-02

First public release: Windows x64 and Linux x86_64.

### Added

- **Master bus**: sums the six output track mixes and feeds the result back into
  OBS as a private internal source.
- **Master meter**: post-fader peak with peak hold and a clipping indicator for
  the pre-fader mix.
- **Track meters**: peak level of each output track, labelled with the track
  names from *Settings → Output → Advanced → Audio*. Tracks without a name fall
  back to the source routed exclusively to that track, then to "Track N"; the
  tooltip lists every source on the track.
- **Master fader** (0–150 %) and **mute**.
- **Limiter**: an optional soft limiter holds the master bus at -1 dBFS instead
  of letting a hot mix hard-clip. The attack is instantaneous (per sample, no
  look-ahead, so no added latency and no pre-ringing), the gain recovers through
  a 100 ms one-pole release, and one gain serves all channels so the stereo
  image stays intact. The dock shows the current gain reduction while it works.
  Off by default and persisted per profile. It applies to what the plugin
  outputs - monitoring, the direct device output and the master meter; the
  stream/record mix only changes through *Trim All Sources*.
- **Monitoring** through OBS' monitoring device, or direct playback on a
  selectable output device (WASAPI on Windows, PulseAudio/PipeWire on Linux).
- **Trim All Sources** mode, which applies the master fader to the actual
  stream/record level and restores the previous source volumes when disabled.
- **Trim journal format v2**: entries are linked by the source's OBS UUID, with
  the name kept as the display text and as the fallback for entries written by
  the older name-only format. A source renamed between two sessions gets its
  pre-trim volume back; a source that reuses the name of a deleted one no
  longer inherits that volume. Files of both formats are read, and the next save
  writes v2.
- **Dock status line**: failures that previously only reached the OBS log are
  now shown below the meters - an output device that could not be opened,
  settings that could not be saved, a trim journal that could only be applied in
  part, or *Trim All Sources* finding no routed source. Colour-coded by
  severity and dismissible. The messages are translated: the core reports a
  message id plus its arguments, the dock formats it from `data/locale`, so the
  line follows the UI language like the rest of the dock instead of showing
  English text in a German OBS.
- **Per-profile persistence** of fader, mute, limiter, output device and
  monitoring, plus the trim journal that repairs source volumes after a session
  that ended while trimming.
- English and German UI.
- Machine-wide installer for OBS 33 and a portable ZIP in the OBS 33 plugin
  layout, plus a Linux tarball for `~/.local/share/obs-studio/plugins/`.
- **Linux release download** (`.github/workflows/release.yml`): a tag now
  builds the plugin twice and publishes one release with three files - the
  Windows installer and portable zip as before, plus
  `master-audio-mix-<version>-linux-x86_64.tar.gz`. The Linux file is built
  against the current OBS in the `docker/` image and run in a headless OBS
  (the PulseAudio test) before anything is uploaded. macOS is not built: the
  output backend there is the null backend, so no file is published for it.
- **Headless PulseAudio test** (`.github/scripts/pulse-headless-test.sh`, wired
  into the Linux plugin build): starts a private PulseAudio daemon with a null
  sink, runs a real OBS under Xvfb with the freshly built module, and checks
  that the "Master Audio Mix" playback stream appears and is uncorked. A
  second run selects a sink that does not exist and asserts the opposite: the
  device fails to open, the failure reaches the dock's status line (with the
  device id substituted), no stream appears on the server, and the plugin
  stays loaded.
- **Docker dev setup** (`docker/`): the Linux plugin build, `ctest` and the
  headless PulseAudio test against the **current OBS release** - Arch's
  `obs-studio` 33.0.3 with headers, CMake packages and the `obs` binary in one
  package, so the plugin is linked against exactly the OBS that then loads it.
  `docker/run.sh` builds the image once and runs any of the steps, from POSIX
  shells and from Git Bash on Windows, so reproducing the Linux checks no
  longer needs a WSL distribution with OBS, Qt and PulseAudio installed. It
  discards `build/docker` when the image changed, because CMake caches absolute
  paths from the previous distribution. The unit suites also run there under
  ThreadSanitizer and under AddressSanitizer + UndefinedBehaviorSanitizer - the
  two sanitizer legs of the Linux test workflow - so a race or a memory error
  can be reproduced without WSL as well.
- **Tag-driven releases** (`.github/workflows/release.yml`): a pushed
  `v<version>` tag builds the plugin with the MSVC/OBS SDK setup above,
  compiles `installer/RivuletMixInstaller.iss` with the tag's version
  (`/DMyAppVersion`, so the version is no longer edited by hand) and publishes
  the portable zip and the installer on a GitHub release. Pre-release tags
  (`v1.1.0-rc1`) are marked as pre-releases; only tags publish, the branch jobs
  upload a workflow artifact.
- **Hand-written release notes** (`.github/release-notes-template.md`,
  `.github/workflows/release.yml`): a release body is no longer the generated
  commit list. A maintained template carries the parts every version shares
  (downloads, requirements, install, notes), and the job fills in the version,
  the SHA-256 checksums of the built files and the version's own
  `## <version>` section from `CHANGELOG.md`. A tag whose version has no
  changelog section fails instead of publishing notes without content.

### Fixed

- An output device that could not be opened looked exactly like a working one:
  `master_mix_output_create()` handed back an output object even when the
  backend had already failed to start the stream, so the status line stayed
  empty and the user got silence with no explanation. Both backends now destroy
  the object and return `NULL` when the device did not open, which is the case
  the core's error path (log line plus dock status message) waits for. Selecting
  the same device again retries the open instead of returning early on the
  unchanged id.
- Locale values are quoted now. OBS' text lookup ends an unquoted value at the
  first whitespace, so the dock showed only the first word of every label
  ("Master" instead of "Master Audio Mix") and the new device-failure status
  read "Could".
- The PulseAudio output never played when the device was set to **Default**:
  the stream was connected with the combo box id `default` instead of the sink
  name that had just been resolved, which PulseAudio rejects asynchronously
  ("no such entity") - the backend still logged "Started output in 'default'".
  It now connects with the resolved sink name and only reports a started output
  once the stream is `READY`; a failed connection ends up in the log and in the
  dock's status line instead.
- The PulseAudio default-sink query no longer dereferences a NULL server info
  structure when the server answers with an error.
- Building against OBS 33 failed: upstream removed `util/circlebuf.h` and now
  installs `util/deque.h` instead. `src/obs-ring-buffer.h` includes whichever of
  the two the installed headers provide and exposes one byte-FIFO type for
  both, so the backend builds against OBS 30 through the current release.
- The headless PulseAudio test prepared a profile without `basic.ini`. From OBS
  33 on that counts as an unusable profile: OBS silently created a new
  "Untitled2", never read the plugin's settings file and opened no device - a
  failure that looked like a broken backend. The script now writes the profile,
  the scene collection and the `[Basic]` profile/collection selection, which is
  the same layout OBS creates itself.
- Switching the scene collection while *Trim All Sources* was active left the
  outgoing collection saved with the trimmed volumes, and its journal entries
  were thrown away: the next capture overwrote them with the new collection's
  sources, so the old faders could never be repaired. The switch now behaves
  like a profile switch - `OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING` fires
  before OBS writes the outgoing collection, so the pre-trim volumes go back
  onto the sources there and that file is saved untrimmed. The mode ends with
  the collection and the journal starts over with the new collection's sources;
  the dock controls follow instead of showing an active trim for a mode that is
  no longer running. Covered by
  `test_collection_switch_restores_before_the_save()`.

### Known limitations

- macOS is not supported: there is no macOS build (the output backend there is a
  null backend) and no file is published for it.
- OBS offers no post-mix gain stage to plugins, so the fader does not change the
  stream/record level unless *Trim All Sources* is enabled.
- The binaries are not code-signed.
