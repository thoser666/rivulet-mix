# Changelog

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
