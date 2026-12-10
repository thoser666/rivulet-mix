# Security policy

## Report a vulnerability

Do not open a public issue. Use GitHub's private vulnerability report on this
repository:

<https://github.com/thoser666/rivulet-mix/security/advisories/new>

That form is visible only to you and the maintainer. It needs a GitHub account.
If you cannot use it, open an issue that says only that you have a security
report and no details, and I will reply with another way to send it.

There is no bug bounty.

## What counts as a vulnerability

The plugin runs inside OBS Studio, on OBS' audio thread, and its installer runs
with administrator rights. These are in scope:

- **Memory safety in the audio path**: out-of-bounds access, use after free, or
  an overflow in the mix, gain, limiter or timestamp arithmetic.
- **A crafted input that harms OBS**: a scene collection, a profile file
  (`master-audio-mix.json`) or a device that makes the plugin crash OBS or
  corrupt the output.
- **Writing outside its own place**: the plugin touches files outside its
  plugin folder, or the installer writes outside
  `C:\ProgramData\obs-studio\plugins\master-audio-mix` without asking.
- **The release pipeline**: a way to make a release publish bytes that the
  attestation does not cover, to move a pinned action, or to read a secret from
  a workflow log.

## What is not a vulnerability here

- **Unsigned packages.** There is no code-signing certificate, and the
  installer can trigger SmartScreen. That is intended, not a report. What a
  download can prove instead is in [INSTALL.md](INSTALL.md): `SHA256SUMS` and
  the build provenance attestation.
- **Bugs in OBS Studio itself.** Report those to
  [obsproject/obs-studio](https://github.com/obsproject/obs-studio/issues).
- **OBS versions below the supported floor.** See the requirements in
  [README.md](README.md).
- **Crashes from another plugin**, a modified OBS binary or a patched system
  library.
- **Feature requests, UI wording, translation mistakes.** Those are normal
  issues.
- **Anything that needs an attacker who already has administrator rights** on
  the machine.

## Versions that get fixes

The latest release and the `develop` branch. Older releases are not patched; a
fix ships as a new version, with a note in `CHANGELOG.md`.

## What you can expect

| Step | Time |
| --- | --- |
| I confirm that I received the report | within 3 days |
| First assessment: in scope or not, and a rough plan | within 10 days |
| Fix or a workaround | target 30 days for a memory-safety issue, 90 days for anything else |
| Public advisory and credit | with the release that fixes it, or 90 days after the report, whichever comes first |

These are targets, not promises - this is a spare-time project. If a date
cannot be kept, I write to you before it passes.

A public advisory is published once the fix is out. You are named in it unless
you ask to stay anonymous.
