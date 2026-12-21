# Windows hand pass records

One file per released version, named `docs/hand-pass/<version>.md`, committed
before the tag. The release job requires it: see
[WINDOWS-HAND-PASS.md](../WINDOWS-HAND-PASS.md) for the steps it records and
[check-hand-pass.sh](../../.github/scripts/check-hand-pass.sh) for the rule.

## The checklist

Work it top to bottom once per release. Each line says what to start, what to
hear, or what to write down.

1. **Install the package.** Right-click `RivuletMix-<version>-Setup.exe`, *Run as
   administrator*. Write down the version from the file name.
2. **Close every other audio app** that could hold the headset.
3. **Start OBS.** Open **Help -> Log Files -> View Current Log** and keep it
   open; you will read from it.
4. **Open the dock:** **Docks -> Master Audio Mix**.
5. **Play one source** you can hear: a microphone or a music file, routed to a
   track the headset plays.
6. **Choose one listen path:** the **Output Device** combo (your headset) or
   **Monitor Master Bus**. Never both - that plays the master twice and you will
   hear an echo.
7. **Load.** In the log: `[Master Audio Mix] <version>` and `loaded successfully`,
   and no `Failed to load module`. You hear the source.
8. **Meter.** Move the master fader 0 % -> 100 % -> back. You hear the level
   follow, and the meter peak falls back after a moment. Tracks 1-6 move too.
9. **Mute.** Click **Mute** while it plays: silence, meter at zero. Click again:
   sound back. Restart OBS: still muted.
10. **Limiter.** Fader to 150 % and the source up until it is hot. Tick
    **Limiter**: the sound stays clean (no crackle) and the dock shows
    `Limiter -<n> dB`. Untick: the label goes away.
11. **Unplug.** Pull the headset while it plays: sound stops, the status line
    names the device, the combo keeps it. Plug it back: you hear it again
    within a few seconds, without selecting it again.
12. **Switch.** Pick another output device: the sound moves at once, no error.
13. **Monitoring loop.** Set the *Monitoring Device* (Settings -> Audio) to the
    device Desktop Audio records and tick **Monitor Master Bus**: the dock shows
    the red warning naming that source and the device, with **Turn Off
    Monitoring** and **Change Monitoring Device...**. Click **Turn Off
    Monitoring**: **Monitor Master Bus** is unticked and the warning is gone.
    Tick it again and click **Change Monitoring Device...**: OBS Settings opens.
    Pick another monitoring device there and close the settings: the warning goes
    away. Close the dock while the loop is there: the OBS log gets one
    `monitoring loop` line.
14. **Monitoring loop (SteelSeries GG).** With SteelSeries GG running, set a
    *Desktop Audio* source to a Sonar device (for example *SteelSeries Sonar -
    Gaming*) and the *Monitoring Device* (Settings -> Audio) to real headphones
    or speakers, and tick **Monitor Master Bus**: no warning. Set the *Monitoring
    Device* to the same Sonar device: the red warning naming that source appears,
    with **Turn Off Monitoring** and **Change Monitoring Device...**. Click **Turn
    Off Monitoring**: the warning goes away and **Monitor Master Bus** is unticked.
15. **Mixer controls.** Work the eight mixer-control checks of step 9 in
    [WINDOWS-HAND-PASS.md](../WINDOWS-HAND-PASS.md): track faders and mute,
    limiter threshold and release, compressor, auto-ducking, monitor outputs,
    meter mode and loudness warning, presets and hotkeys, then restart OBS and
    check that the new settings and the presets are still there.
16. **Get the commit.** In the folder the package was built from:

    ```bash
    git log -1 --format=%H
    ```

    That full hash is what goes into `- Commit tested:`. For a dry-run package
    from `release.yml`, use the `github.sha` the run printed - the commit you
    dispatched from.
17. **Write the record.** Copy the template below into
    `docs/hand-pass/<version>.md` and fill in every line: date, OBS version,
    Windows version, device, package, commit, and one row per step (1-9; the
    note for step 9 sums up the mixer-control checks 9.1-9.8). Use `ok` or
    `failed` - nothing else. If a check could not be done by ear, say in its
    note what you checked instead: meters, dock labels, OBS log, settings file.
18. **Check it before the tag:**

    ```bash
    bash .github/scripts/check-hand-pass.sh <version>
    ```

    It has to print `Hand pass recorded for <version>: tested at <sha>, no source
    change since.` If it names changed files, the record names an older commit -
    do the pass again on the new package.
19. **After the pass:** docs commits only. Any change under `src/`,
    `CMakeLists.txt`, `cmake/`, `data/` or `installer/` makes the record stale
    and the tag fails.

If a step fails: stop, write down the step number, the status line text and the
log lines, and do not tag. Repeat the whole pass after the fix - one failed step
makes the pass invalid, not just that row.

## The record

Copy this into `docs/hand-pass/<version>.md` and fill it in. Keep the
`- Commit tested:` line exactly as it is - the check reads it.

```markdown
# 1.1.1 - Windows hand pass

- Tested: 2026-12-11, OBS Studio 33.0.3, Windows 11 24H2, USB headset <name>
- Package: RivuletMix-1.1.1-Setup.exe from run <run id>
- Commit tested: <full sha of the commit the package was built from>

| Step | Result | Note |
| --- | --- | --- |
| 1 Load | ok | `loading version 1.1.1`, `loaded successfully` |
| 2 Meter | ok | master meter and tracks 1-6 follow the fader |
| 3 Mute | ok | silent, `muted yes` after the OBS restart |
| 4 Limiter | ok | `Limiter -3.2 dB`, no crackle at 150 % |
| 5 Unplug | ok | `stopped working`, then reopened itself after the re-plug |
| 6 Switch | ok | new `device output started` line, sound followed |
| 7 Monitoring loop | ok | warning named "Desktop Audio" and the device; Turn Off Monitoring cleared it; Change Monitoring Device opened OBS Settings; one log line with the dock closed |
| 8 Monitoring loop (SteelSeries GG) | ok | no warning with real headphones; warning named "Desktop Audio" and the Sonar device on the Sonar device; Turn Off Monitoring cleared it |
| 9 Mixer controls | ok | 9.1 track faders and mute; 9.2 limiter threshold and release; 9.3 compressor; 9.4 auto-ducking; 9.5 monitor outputs; 9.6 meter mode and loudness warning; 9.7 presets and hotkeys; 9.8 settings and presets after the restart |
```

`docs/hand-pass/1.1.1.md` is the first record written this way, step 9
included.

A result of `failed` belongs in the file only with what you saw and what
happened next; the release does not go out until it says `ok`.

## Why the commit line matters

The check also refuses a tag when `src/`, `CMakeLists.txt`, `cmake/`, `data/`
or `installer/` changed after the commit named here: the tested package would
then not be the shipped one. A docs-only commit after the pass is fine.

## Proving the gate

Run the "Hand Pass Gate Proof" workflow by hand. Its two jobs prove the two
rules on real history and fail when the gate does not reject.

- `reject` uses `tag` (`v1.1.0` by default), a published tag without a record.
  The tag is older than the gate, so the job checks out the branch with full
  history, adds the tag as a second worktree and runs the current
  `check-hand-pass.sh` against it. The script has to exit 1 for the missing
  record.
- `older-record` uses `tested_tag` (`v1.0.0` by default). It commits a record
  that names that tag's commit, then the real changes between that tag and the
  branch have to make the gate reject the tag. `v1.1.0` is no use here: nothing
  in the binaries changed after it, and the job says so instead of rejecting.
- `accept-record` also uses `tag` (`v1.1.0` by default). It commits a record
  that names that tag's commit; nothing in the binaries changed since, so the
  gate has to accept it. A gate that rejects every tag would be as bad as one
  that accepts every tag. Once a source change lands after that tag, the job
  stops and points at a newer tag.

All jobs run the script from the branch, not from the tag.

## What is not required

`1.1.0` was published before the gate existed and has no record. `1.1.1` is
the first version with a record, in `docs/hand-pass/1.1.1.md`; a tag without a
file here fails the version job before anything is built.
