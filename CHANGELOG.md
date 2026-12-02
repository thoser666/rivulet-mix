# Changelog

## Unreleased

### Added

- **Dock status line**: failures that previously only reached the OBS log are
  now shown below the meters - an output device that could not be opened,
  settings that could not be saved, a trim journal that could only be applied in
  part, or *Trim All Sources* finding no routed source. Colour-coded by
  severity and dismissible.
- **Trim journal format v2**: entries are linked by the source's OBS UUID, with
  the name kept as the display text and as the fallback for entries written by
  the older name-only format. A source renamed between two sessions gets its
  pre-trim volume back; a source that reuses the name of a deleted one no
  longer inherits that volume. Files of both formats are read, and the next save
  writes v2.
- **Headless PulseAudio test** (`.github/scripts/pulse-headless-test.sh`, wired
  into the Linux plugin build): starts a private PulseAudio daemon with a null
  sink, runs a real OBS under Xvfb with the freshly built module, and checks
  that the "Master Audio Mix" playback stream appears and is uncorked.

### Fixed

- The PulseAudio output never played when the device was set to **Default**:
  the stream was connected with the combo box id `default` instead of the sink
  name that had just been resolved, which PulseAudio rejects asynchronously
  ("no such entity") - the backend still logged "Started output in 'default'".
  It now connects with the resolved sink name and only reports a started output
  once the stream is `READY`; a failed connection ends up in the log and in the
  dock's status line instead.
- The PulseAudio default-sink query no longer dereferences a NULL server info
  structure when the server answers with an error.

## 1.0.0 — 2026-11-23

First public release.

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
- **Monitoring** through OBS' monitoring device, or direct playback on a
  selectable output device (WASAPI).
- **Trim All Sources** mode, which applies the master fader to the actual
  stream/record level and restores the previous source volumes when disabled.
- **Per-profile persistence** of fader, mute, output device and monitoring.
- English and German UI.
- Machine-wide installer for OBS 33 and a portable ZIP in the OBS 33 plugin
  layout.

### Known limitations

- Windows x64 only. The source contains a PulseAudio/PipeWire backend, but there
  are no Linux binaries and it is untested; macOS is not supported.
- OBS offers no post-mix gain stage to plugins, so the fader does not change the
  stream/record level unless *Trim All Sources* is enabled.
- The binaries are not code-signed.
