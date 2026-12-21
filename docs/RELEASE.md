# Getting a change into `develop`

`develop` takes every change through a pull request. A direct push is rejected
by the server. You do not need to remember this file, but you do need a branch.

## The rule

- **Pull requests only.** `develop` is covered by the ruleset
  *develop: CI checks before merge* (id 29019194). It requires seven checks on
  the pull request head and has **no bypass** — not for the owner either.
- A direct push fails before anything is written:
  `GH013 … - 7 of 7 required status checks are expected`. The checks cannot run
  for a commit that the remote does not have yet, so the push can never pass.
- The ruleset *develop: no force push, no deletion* (id 29019193) blocks
  `git push --force` to `develop` and deleting the branch.
- **Tags are not affected.** Pushing a new `v*` tag still starts `release.yml`
  and publishes the release. Existing release tags cannot be moved or deleted
  (*v\* release tags* ruleset, id 29018726).
- The pull request does not have to be up to date with `develop` before the
  merge (`strict_required_status_checks_policy: false`), so no rebase loop.

## The seven required checks

| Check | Workflow | What a red run means |
| --- | --- | --- |
| `Build (MSVC x64, OBS SDK)` | `msvc-build.yml` | The Windows plugin no longer builds against OBS 33, a test fails, or the built DLL does not load in portable OBS |
| `Analyze (C/C++)` | `codeql.yml` | CodeQL reports a C/C++ finding that has to be judged and fixed or dismissed with a reason |
| `Build (GCC, libobs-dev, PulseAudio)` | `linux-plugin-build.yml` | The Linux plugin or the PulseAudio backend no longer builds (`-Werror`, `-Wl,--no-undefined`) |
| `Tests (plain)` | `linux-tests.yml` | A unit test fails, with `-Werror` |
| `Tests (tsan)` | `linux-tests.yml` | ThreadSanitizer reports a race |
| `Tests (asan-ubsan)` | `linux-tests.yml` | ASan or UBSan reports a memory error or undefined behaviour |
| `Locale keys and docs` | `linux-tests.yml` | A `MasterAudioMix.*` key is missing, unused or unquoted, or the OBS versions in the docs disagree with what ships |

`Documented OBS versions` also runs, but only when a `.md` file or
`check-docs.pl` changed, and it is **not** required. `Locale keys and docs`
runs `check-docs.pl` as well, so the check happens either way.

**A documentation-only change runs all seven checks too.** Until 2026-12-10 the
three code workflows ignored `**.md` on `pull_request`. A pull request that
touched only markdown therefore started just one check and stayed unmergeable
for good ("5 of 6 required status checks are expected"). The `pull_request`
trigger now has no path filter in the build, test and CodeQL workflows; the
`push` trigger of the build and test workflows still has one, CodeQL has none.

## The flow

```bash
git switch -c fix/what-i-change   # from the current develop state
# ... edit, then run the checks locally (below) ...
git add paths/you/changed          # never `git add -A` in this repository
git commit
git push -u <your-remote> fix/what-i-change
gh pr create --base develop --fill   # uses .github/PULL_REQUEST_TEMPLATE.md
gh pr checks --watch
gh pr merge --squash --delete-branch
```

`gh pr merge --auto --squash` queues the merge instead: GitHub merges the pull
request by itself as soon as all seven checks are green. That saves a wait.

The merge commit is created on the server and needs no checks of its own. Only
the pull request head is measured.

## Running the checks before you push

The Linux side needs Docker only. `bash docker/run.sh` builds the image once and
runs everything; each step can also run alone:

```bash
bash docker/run.sh            # locale, docs, plugin build, tests, tsan, asan, pulse
bash docker/run.sh plugin     # the GCC build against the distribution OBS
bash docker/run.sh tests      # ctest, plain and with -Werror
bash docker/run.sh tsan       # ThreadSanitizer
bash docker/run.sh asan        # AddressSanitizer + UndefinedBehaviorSanitizer
bash docker/run.sh locale      # .github/scripts/check-locale.pl
bash docker/run.sh docs        # .github/scripts/check-docs.pl
```

The Windows build without a full SDK:

```powershell
.github/scripts/build-windows-msvc.ps1
```

## Before you tag a release

CI reports most of this, but two things cannot run themselves and one is a run
to read, so they are written down here:

- All seven checks are green on `develop`, and `CHANGELOG.md` has a section
  for the version - the publish job stops without it.
- **Look at the newest `OBS Next` run** (Actions -> OBS Next (weekly)). It
  builds against the newest OBS Studio, a beta included. Green means the next
  OBS release compiles this module unchanged. Red means find out first whether
  OBS changed its plugin API or the build here broke - a red run is no blocker
  by itself, an unexplained one is.
- **Windows hand pass in OBS 33.** CI compiles the DLL and smoke-loads it in
  portable OBS without an audio device; it cannot hear the bus or move the
  fader. The steps and what counts as passed are in
  [WINDOWS-HAND-PASS.md](WINDOWS-HAND-PASS.md): load the DLL, meter, mute,
  limiter, device change, the mixer controls of step 9. The result goes into
  `docs/hand-pass/<version>.md`; a tag without that file, or with `src/`,
  `CMakeLists.txt`, `cmake/`, `data/` or `installer/` changed after the commit
  it names, fails the version job before anything is built.
  A dry run is exempt, because it produces the package the pass is done on.
- **Listen to the monitor volume.** Set it to 100 %, 50 % and 0 %. The
  headphones have to follow while the master meter and the clipping
  indicator stay where they were. The percentage mapping is unit-tested;
  the level in your ears is not.
- **Installer check.** [INSTALLER-CHECK.md](INSTALLER-CHECK.md) tests the
  package around the DLL: fresh install, upgrade over the previous version,
  the legacy `obs-plugins\64bit` copy, uninstall and the portable zip. CI
  automates the mechanical part on every Windows build and on the tagged build
  (`.github/scripts/installer-check.ps1`): fresh install, upgrade over the
  latest published release, legacy cleanup, silent uninstall with another
  plugin left in place, and the portable zip layout. What stays by hand is
  what needs a real OBS session: start OBS with the installed package and see
  the dock in **Docks**, check the *Apps & features* entry, and start portable
  OBS from the unzipped folder.

Run the dry run below before the tag, so the workflow itself is known to work.

Then, from `develop`:

```bash
git tag -a v1.1.0 -m "RivuletMix 1.1.0"
git push origin v1.1.0
```

The tag starts `release.yml`: it builds both platforms, writes
`SHA256SUMS`, and creates the release. A suffix in the tag (`v1.1.0-rc1`)
makes it a pre-release. A release tag cannot be moved or deleted
afterwards, and the release is public the moment the job finishes - so the
hand pass comes first.

Which names are accepted, which `CHANGELOG.md` section a tag documents and
whether it counts as a pre-release is decided in one place,
`.github/scripts/version-from-tag.sh`. The "Locale keys and docs" job tests it
against a table of tags, so a dry run is the backstop and not the only check.

## Try the release without a tag (dry run)

A published tag cannot be taken back: an immutable release locks the tag name
for good, so a typo costs that version number. Run the workflow by hand first.
It builds both platforms, writes `SHA256SUMS`, attests the files and stops
before the release - no release, no tag, no tag name used up.

No rule has to be opened for this. The tag ruleset guards tags, and a dry run
creates none.

GitHub UI: **Actions -> Release -> Run workflow**, choose the branch (normally
`develop`), enter the version and start. From the command line:

```bash
gh workflow run Release --ref develop -f version=1.1.0
gh run list --workflow Release --limit 1
gh run watch <run-id>
```

- `version` is what lands in the file names and in `data/manifest.json`. The
  release notes come from the `## <version>` section of `CHANGELOG.md`; a
  version without a section stops the run, exactly as a real tag would.
- The step *Create the GitHub release* is skipped. Everything before it runs,
  the attestation included, so a broken workflow file or a missing licence
  shows up here instead of on the first real tag.
- The packages stay as workflow artifacts (`windows-release`,
  `linux-release`) and expire after the repository's retention period.
- To check the attestation of a dry run, download the artifact and run
  `gh attestation verify <file> --repo thoser666/rivulet-mix`. The builder
  then names the branch (`release.yml@refs/heads/develop`), not a tag.

What a dry run does not cover: the release page, the published notes and the
immutable-release rules. Those run for the first time with the first real tag.

## Emergency: turn the rule off

There is no bypass, so a check that hangs or a broken runner can block every
change. Disable the ruleset for the one push that has to happen, then enable it
again at once:

```bash
gh api repos/thoser666/rivulet-mix/rulesets --jq '.[] | "\(.id) \(.name) \(.enforcement)"'

gh api -X PATCH repos/thoser666/rivulet-mix/rulesets/29019194 -F enforcement=disabled
git push <your-remote> HEAD:develop
gh api -X PATCH repos/thoser666/rivulet-mix/rulesets/29019194 -F enforcement=active
```

Rules:

- Use it for infrastructure only — a check that cannot start, or a merge that
  has to go out while a runner is down. Never to skip a red check: fix the
  failure, or restart the job (`gh run rerun <id> --failed`).
- Check afterwards that the ruleset is `active` again:
  `gh api repos/thoser666/rivulet-mix/rulesets/29019194 --jq .enforcement`.
- The change is logged in the ruleset's history (Settings → Rules → the
  ruleset → History), with your account and the time.

## If a pull request stays "expected" forever

The required check names must match what the workflow reports. If a job is
renamed in a workflow file, the ruleset still waits for the old name and every
pull request hangs. Read the names the ruleset wants:

```bash
gh api repos/thoser666/rivulet-mix/rulesets/29019194 \
  --jq '.rules[].parameters.required_status_checks[].context'
```

and update them in the same pull request that renames the job — set the ruleset
to `disabled` while that pull request is open, then `active` again.
