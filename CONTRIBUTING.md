# Contributing

Every change reaches `develop` through a pull request. A direct push is
rejected by the server, and seven required checks block the merge button until
they are green. The rule in full - the seven checks, the emergency switch, and
what to do when a check hangs - is in [docs/RELEASE.md](docs/RELEASE.md).

## The short version

```bash
git switch -c fix/what-i-change     # from the current develop state
# ... edit ...
git add paths/you/changed           # explicit paths, not 'git add -A'
git commit
git push -u origin fix/what-i-change
gh pr create --base develop --fill  # fills in .github/PULL_REQUEST_TEMPLATE.md
```

- **Use the pull request template.** It is the file
  [`.github/PULL_REQUEST_TEMPLATE.md`](.github/PULL_REQUEST_TEMPLATE.md): what
  changes and why, then the seven checks. Fill it in, do not delete it.
- **Say what you tested.** Green CI is not the whole story for anything that
  touches the audio path. Name the OBS version and the device you tried.

## The checks, before you push

The Linux side needs Docker only:

```bash
bash docker/run.sh          # locale, docs, build, tests, tsan, asan, pulse
bash docker/run.sh tests    # just the unit tests
```

Each step also runs alone; `README.md` lists them and the Windows build
without a full SDK.

The release guards need no Docker - Bash, Perl and git only:

```bash
perl .github/scripts/check-obs-versions.pl      # the pinned OBS versions agree
perl .github/scripts/check-issue-forms.pl       # the issue forms GitHub parses
perl .github/scripts/check-docker-pin.pl        # one pinned Docker base
bash .github/scripts/test-check-hand-pass.sh    # the hand-pass gate, on fixtures
bash .github/scripts/test-check-obs-versions.sh
bash .github/scripts/test-check-docker-pin.sh
bash .github/scripts/test-check-docs.sh         # the docs-vs-code rules
bash .github/scripts/test-check-issue-forms.sh
```

`check-docs.pl` also compares `docs/ARCHITECTURE.md` with `src/` and
`docs/INSTALLER-CHECK.md` with the installer script, so a new module or a
removed legacy-copy step fails the text checks.

## How this repository is written

- C11 and C++17. Warnings are errors: `/W4 /WX` with MSVC, `-Werror` with GCC.
- Logic belongs in a `src/master-mix-*.c` module that does not depend on OBS,
  with a suite in `tests/`. The OBS-facing code stays thin.
- UI strings go through the OBS locale system: a `MasterAudioMix.*` key in
  every file in `data/locale/`, values with a space in quotes.
  `perl .github/scripts/check-locale.pl` checks both.
- Documentation is English (`README.md`, `docs/`), `INSTALL.md` is German.
  The OBS version statements have to agree; `check-docs.pl` enforces that.
- A commit message says why the change is needed. The diff already says what.
- CodeQL runs over the C and C++ sources (`.github/workflows/codeql.yml`) with
  the Linux build as its build step. `Analyze (C/C++)` is a required check on
  `develop`; a finding has to be fixed or dismissed with a reason. The buffer
  and length path - ring buffer, DSP edges, timestamp arithmetic - is what it
  is there for, because no test reaches all of those paths.

## Releases

Only the maintainer tags. A tag starts `release.yml`, which builds, checks,
attests and publishes; an immutable release cannot be taken back. How that
works, and the dry run that tests the workflow without a tag, is in
[docs/RELEASE.md](docs/RELEASE.md).
