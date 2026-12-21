## What and why

<!-- What changes, and what problem it solves. Link the issue if there is one. -->

## Checks

`develop` takes every change through a pull request only. All seven required
checks must be green before the merge button works:

- [ ] `Tests (plain)`, `Tests (tsan)`, `Tests (asan-ubsan)`
- [ ] `Build (MSVC x64, OBS SDK)`, `Build (GCC, libobs-dev, PulseAudio)`
- [ ] `Analyze (C/C++)` (CodeQL)
- [ ] `Locale keys and docs` (run `perl .github/scripts/check-locale.pl` and
      `perl .github/scripts/check-docs.pl` locally first)

## Notes for the reviewer

<!-- Anything that is not obvious from the diff. -->
