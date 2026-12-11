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

`1.1.0` was published before the gate existed and has no record. From the next
version on, a tag without a file here fails the version job before anything is
built.
