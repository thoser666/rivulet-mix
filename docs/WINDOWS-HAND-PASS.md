# Windows hand pass

CI compiles the DLL and smoke-loads it in a portable OBS without an audio
device - it can prove that the module loads and the dock is created, not that
anything is heard. So this is the check that only a machine with OBS and real
audio output can do. Do it on Windows with OBS 33 and the package the release
will publish, once per release.

The package around the DLL - what the installer writes, removes and leaves
behind - is [INSTALLER-CHECK.md](INSTALLER-CHECK.md).

Write down what you used - plugin version, OBS version, audio device - and the
result of each step. A failed step stops the release: note what you saw, attach
the log, fix first, then start the pass again.

## Setup

1. Install `RivuletMix-<version>-Setup.exe`, or copy the package so that
   `C:\ProgramData\obs-studio\plugins\master-audio-mix\` holds
   `master-audio-mix.dll` and `data\locale\`. A portable OBS takes the same tree
   in `<portable root>\plugins\master-audio-mix\`.
2. Start OBS 33 and open the log: **Help -> Log Files -> View Current Log**.
3. Open **Docks -> Master Audio Mix**.
4. Have one source playing (a microphone or a music file) on a track you hear,
   and one place to listen on: the **Output Device** combo (direct playback) or
   **Monitor Master Bus**, never both - that plays the master twice.

## The steps

| # | Step | What to do | Passes when |
| --- | --- | --- | --- |
| 1 | Load | Start OBS with the package in place and open the dock. | *Docks* lists **Master Audio Mix** and the dock opens with its controls. The log has a `[Master Audio Mix] <version>` line and no `Failed to load module`. |
| 2 | Meter | Play the source. Move the master fader from 0 % to 100 % and back. | The master meter follows the fader, its peak hold falls back after a moment, and tracks 1-6 show the sources routed to them. Nothing stays pinned at the top. |
| 3 | Mute | Click **Mute** while it plays, wait, click it again. | The playback path fades smoothly to silence within about 10 ms with no click, and fades back smoothly on unmute; the master meter falls to zero (the peak hold may take a moment). The button stays lit while muted, and the state is still set after an OBS restart. |
| 4 | Limiter | Turn the source up and the fader to 150 % so the bus is hot, then tick **Limiter**. | The dock shows `Limiter -<n> dB` while it holds the bus, the sound stays clean instead of crackling, and the master meter sits at about -1 dBFS. Untick it: the label goes and the bus is no longer held. The setting is still there after a restart. |
| 5 | Device change | Select a USB headset as the **Output Device**, play something, then unplug the headset. Plug it back after a few seconds. | Unplugged: the status line says the device stopped working, the combo keeps the device (shown as *Not connected*), OBS keeps running and the rest of the mix does not stop. Plugged back: it plays again within a few seconds without selecting it again. |
| 6 | Device change (switch) | With the headset playing, select a different output device. | The sound moves to the new device immediately, with no error in the log and no gap longer than a moment. |
| 7 | Monitoring loop | In **Settings -> Audio**, set the *Monitoring Device* to the device *Desktop Audio* records, then tick **Monitor Master Bus**. With the red warning showing, click **Turn Off Monitoring**, tick **Monitor Master Bus** again, then click **Change Monitoring Device...** and change the device in **Settings -> Audio**. Also try another monitoring device and unticking **Monitor Master Bus** by hand. | While both use the same device the dock shows the red warning, names the Desktop Audio source and the device, and shows **Turn Off Monitoring** and **Change Monitoring Device...**. **Turn Off Monitoring** unticks **Monitor Master Bus** and the warning is gone. **Change Monitoring Device...** opens OBS Settings; after selecting a different Monitoring Device there and closing the settings, the warning is gone. With **Monitor Master Bus** unticked, the warning and its buttons are gone. With the dock closed, the OBS log has one `[Master Audio Mix] ... monitoring loop` line while the loop lasts, and no new line after it ends. |
| 8 | Monitoring loop (SteelSeries GG) | With SteelSeries GG running, set a *Desktop Audio* source to a Sonar device (for example *SteelSeries Sonar - Gaming*) and the *Monitoring Device* to a real output device (headphones or speakers), then tick **Monitor Master Bus**. Then set the *Monitoring Device* to the same Sonar device. | Sonar capture with a real monitoring device: no warning (GG plays the captured Sonar device on the real device, so the bus does not come back). Capture and monitoring on the same Sonar device: the red warning appears, names the Desktop Audio source and the Sonar device, and shows **Turn Off Monitoring** and **Change Monitoring Device...**. **Turn Off Monitoring** unticks **Monitor Master Bus** and clears the warning. |

Steps 5 and 6 also cover the case where the device is opened twice - select the
headset again after a re-plug to see that the second open works. Steps 7 and 8
need no sound of their own: they compare the two device settings and the warning
they produce. The warning also checks the direct **Output Device** when it is
set instead of **Monitor Master Bus**, and its log line is written even when the
dock is closed. Its two buttons appear only when monitoring closes the loop; a
loop through the direct output device is fixed with the **Output Device** combo
in the dock and offers no monitoring button. Step 8 needs SteelSeries GG with its Sonar virtual devices.

### Mixer controls added on the plugin bus (step 9)

Do this with OBS 33 and the package in place; it exercises the controls that
act on the plugin's master bus, not on OBS' stream/record mix:

1. **Track faders and mute:** route a source to one track, move that track's
   fader and click its **M** button. The track meter must follow the fader and
   read zero while muted; the source's own OBS fader must not move.
2. **Limiter parameters:** tick **Limiter**, set threshold and release (for
   example -6 dBFS / 200 ms). A hot mix must hold at the new threshold and the
   dock must show the gain reduction; the clipping indicator must stay dark
   while the limiter holds the level.
3. **Compressor:** tick **Compressor** and lower the threshold; the dock must
   show `Comp -<n> dB` while it works, the sound must get denser without
   clipping, and the clipping indicator must stay dark while the compressor
   holds the level.
4. **Auto-ducking:** put a speech source on track 1 and music on track 2,
   enable **Auto-Duck** with Speech = Track 1, Duck = Track 2. The music track
   must drop while the speech track is above -30 dBFS and come back afterwards.
5. **Monitor outputs:** add an output, pick a device, a track and a level. Only
   that track must play on that device, independent of the master fader.
6. **Meter and warning:** switch the meter readout between Peak, RMS and Short
   LUFS; drive the mix above -14 LUFS or -1 dBTP and check the loudness warning
   appears in the dock.
7. **Presets and hotkeys:** save a preset, change a few controls, recall it.
   Bind *Next mixer preset* and *Toggle master mute* under Settings -> Hotkeys
   and check the dock follows.
8. Restart OBS and check that the new settings and presets are still there.

### Stream mix guard (step 10)

Do this with the dock open and a source routed to a track:

1. **Encoder readout:** the dock shows a separate **Stream mix (encoder)** row
   with peak and short-term LUFS. In simple output mode it follows track 1; in
   advanced output mode it follows the track selected for streaming. It must
   read a value even while the plugin's master bus is muted, and the master
   fader must not move it.
2. **Master fader and limiter:** mute or move the master fader, and drive a
   hot mix through the limiter. The stream mix readout must stay the same;
   the encoder mix clipping warning must appear when the real encoder mix is
   above 0 dBFS, even while the limiter keeps the master meter below it.
3. **Trim All Sources:** enable *Trim All Sources* and move the master fader.
   The stream mix readout must now follow the trimmed source volumes.
4. **Tracks and recording hint:** untick **Read tracks from OBS**, tick two
   tracks and check that the readout sums them. When recording uses other
   tracks than streaming, the source line must name the recorded tracks. If
   OBS' routing cannot be read, the dock must say that all six tracks are
   measured.
5. **Live routing:** change the streaming track under Settings -> Output and
   wait a second; the readout must follow without restarting OBS. Restart OBS
   and check that a manual selection is still there.

## When a step fails

Do not tag the release. Write the step number, what you did, what you saw, the
status line text and the OBS log next to it; the log carries the plugin version,
the device and the failure in its `[Master Audio Mix]` lines.

## Record the result

Commit `docs/hand-pass/<version>.md` before the tag, with the date, the OBS
version, the device, the package and the commit that was tested, and one line
per step, step 10 included. [hand-pass/README.md](hand-pass/README.md) has the
step-by-step checklist (what to start, what to hear, which commit to enter) and
the format to copy. If a check could not be done by ear, say in its note what
you checked instead: the meters, the dock labels, the OBS log, the settings
file.

The release job reads that file. Without it, or when `src/`, `CMakeLists.txt` or
`data/` changed after the commit it names, the tag fails before anything is
built - so the pass is a step in the process, not a note in someone's memory.
A dry run is exempt: it produces the package the pass is done on.
