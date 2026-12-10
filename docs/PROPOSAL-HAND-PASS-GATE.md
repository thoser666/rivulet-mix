# Proposal: make an open Windows hand pass block the release

Status: implemented. Option A below is what was built:
`.github/scripts/check-hand-pass.sh` in the version job of `release.yml`, with
the file format in [hand-pass/README.md](hand-pass/README.md) and fixture tests
in `.github/scripts/test-check-hand-pass.sh`. A dry run is exempt, since it
produces the package the pass is done on. Options B-D stay unbuilt.

## The problem

`docs/WINDOWS-HAND-PASS.md` is the only release step CI cannot do, and nothing
checks it. Today it lives in `docs/RELEASE.md` as a sentence ("a failed step
stops the release") and in the maintainer's head. `v1.1.0` shipped before the
pass was done, which is exactly the situation this is meant to prevent.

"Enforced" has to mean: a tag pushed with an open hand pass ends in a **red**
run, without anyone remembering to check.

## What a check can and cannot do

The pass is a person with OBS, a headset and a log file. No workflow can watch
that. So the gate cannot test the DLL - it can only require **recorded
evidence**, and make skipping it an error instead of a habit.

That leaves the question of what evidence is cheap to write, hard to fake by
accident, and readable later.

## Option A: a sign-off file per version (recommended)

Before tagging, commit `docs/hand-pass/<version>.md`:

```markdown
# 1.1.0 - Windows hand pass

- Tested: 2026-12-11, OBS Studio 33.0.3, Windows 11 24H2, USB headset <name>
- Package: RivuletMix-1.1.0-Setup.exe from run 48509713137
- Commit tested: c8c9414

| Step | Result | Note |
| --- | --- | --- |
| 1 Load | ok | `loading version 1.1.0`, `loaded successfully` |
| 2 Meter | ok | master and tracks 1-6 follow the fader |
| 3 Mute | ok | silent, `muted yes` after restart |
| 4 Limiter | ok | `Limiter -3.2 dB`, no crackle |
| 5 Unplug | ok | `stopped working`, `connected again`, reopened itself |
| 6 Switch | ok | new `device output started` |
```

The version job then checks two things before anything is built:

1. `docs/hand-pass/<version>.md` exists in the tagged commit;
2. nothing that ends up in the binaries changed since the commit named in the
   file - `git diff --name-only <commit>..HEAD` must not touch `src/`,
   `CMakeLists.txt` or `data/`.

**Cost:** one `git cat-file` and one `git diff` in a job that already runs two
Perl checks. **Strength:** the evidence is dated, versioned and reviewed in a
pull request, and a tag without it fails on its own. **Limit:** it proves a file
exists, not that the steps happened - but a wrong file is now a lie in a
reviewed diff rather than a sentence in a chat.

Why the commit check: a docs-only commit after the pass changes nothing in the
DLL, so it stays valid. A code change after the pass invalidates it, which is
the part a plain "file exists" check would miss.

## Option B: create the release as a draft

`gh release create --draft`, and publishing it stays a manual click. The tag
still starts the build, but nothing becomes public until someone has the package
in OBS.

**Cost:** one flag, plus a manual step in `docs/RELEASE.md`. **Strength:** the
release cannot appear without a human action. **Limit:** it records nothing -
"publish draft" is also just a click, and an immutable release makes the click
final.

## Option C: a closed issue as the sign-off

The publish job asks GitHub for an issue with the label `hand-pass` whose title
starts with the version, and requires it to be closed.

**Cost:** one `gh api` call, no new files. **Strength:** the result and the log
attachment live where a reader looks. **Limit:** weakest of the three - closing
an issue is one click, and it is not part of any diff.

## Option D: an environment with a required reviewer

`environment: release` on the publish job, with a required reviewer. This is
the only option that puts a second pair of eyes on it, and the project does not
have a second maintainer. Skip until that changes.

## Recommendation

A now, B as the second half if the draft step does not get in the way, C only if
a file in the tree is unwanted.

A is the smallest change that turns "I forgot" into a red run, and it leaves a
record that can be read a year later without the chat history.

## What none of these prove

That the DLL loads, that the meter moves, that the headset comes back. The gate
makes the pass impossible to skip *silently*; it cannot make it true.
