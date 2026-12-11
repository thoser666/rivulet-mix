# Windows hand pass records

One file per released version, named `docs/hand-pass/<version>.md`, committed
before the tag. The release job requires it: see
[WINDOWS-HAND-PASS.md](../WINDOWS-HAND-PASS.md) for the steps it records and
[check-hand-pass.sh](../../.github/scripts/check-hand-pass.sh) for the rule.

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
```

A result of `failed` belongs in the file only with what you saw and what
happened next; the release does not go out until it says `ok`.

## Why the commit line matters

The check also refuses a tag when `src/`, `CMakeLists.txt` or `data/` changed
after the commit named here: the tested DLL would then not be the shipped one.
A docs-only commit after the pass is fine.

## Proving the gate

Run the "Hand Pass Gate Proof" workflow by hand with a tag that has no record,
`v1.1.0` by default. The tag is older than the gate, so the job checks out the
branch with full history, adds the tag as a second worktree and runs the current
`check-hand-pass.sh` against it. The job fails unless the script exits 1 for the
missing record, so the path the release job takes is seen on a real tag and not
only in the fixtures.

## What is not required

`1.1.0` was published before the gate existed and has no record. From the next
version on, a tag without a file here fails the version job before anything is
built.
