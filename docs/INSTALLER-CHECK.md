# Installer check

`docs/WINDOWS-HAND-PASS.md` tests the plugin. This tests the package around it:
what the installer writes, what it removes, and what uninstall leaves behind.
Do it once per release, on Windows, with OBS 33 installed.

Write down the installer version, the OBS version and the result of each step.
A failed step stops the release, the same as a failed hand pass.

CI runs the mechanical part on every Windows build: `msvc-build.yml` and the
Windows job of `release.yml` call `.github/scripts/installer-check.ps1` after
the package is built (see "What CI automates" below). The steps below stay for
the parts that need a real OBS session and the *Apps & features* page.

## Setup

1. Keep a copy of the previous release's installer, so the upgrade case has
   something to upgrade from.
2. Note the OBS install folder (`C:\Program Files\obs-studio` for a normal
   install) - three steps look inside it.
3. Close OBS.

## The steps

| # | Step | What to do | Passes when |
| --- | --- | --- | --- |
| 1 | Fresh install | Run `RivuletMix-<version>-Setup.exe` as administrator on a machine with no copy of the plugin. | `C:\ProgramData\obs-studio\plugins\master-audio-mix\` holds `master-audio-mix.dll` and `data\locale\en-US.ini` + `de-DE.ini`. OBS starts and lists **Docks -> Master Audio Mix**. |
| 2 | Upgrade | Install the previous version first, start OBS once, close it, then install the new one over it. | The folder holds the new DLL only - no second copy, no `master-audio-mix (1).dll`, no stale `data\` next to a new one. The dock shows the new version in the log. |
| 3 | Legacy copy | Before installing, put a dummy `master-audio-mix.dll` into `<OBS>\obs-plugins\64bit\` and a folder `<OBS>\data\obs-plugins\master-audio-mix\` with a file in it. Then install. | Both are gone afterwards. OBS loads the plugin from `C:\ProgramData\obs-studio\plugins\` and not from the legacy path. |
| 4 | Uninstall | Uninstall through *Apps & features*. | The plugin folder is gone, `<OBS>\obs-plugins\64bit\master-audio-mix.dll` is gone, OBS starts without the dock and without a load error in the log. Other plugins in the same folders are untouched. |
| 5 | Portable | Do not run the installer. The zip already carries the folder `master-audio-mix\` (DLL, `data\`, `LICENSE`), so unzip it into `<portable root>\plugins\` - not into `plugins\master-audio-mix\`, or the tree ends up one level too deep. | OBS started from that folder lists the dock; nothing was written to `C:\ProgramData`. |

Step 3 is the one that matters most: OBS 33 still accepts the old
`obs-plugins\64bit` layout, so a leftover copy there wins over the new one and
the user runs an old DLL without noticing.

## What CI automates

`.github/scripts/installer-check.ps1` runs on a clean Windows runner with
administrator rights on every `msvc-build.yml` run and every release build. It
refuses to run when the plugin is already installed or an OBS uninstall key
exists, uses a temporary fake OBS install (via an `HKCU` uninstall key) and
uninstalls what it installed in a `finally` block. It checks:

- **Fresh install (step 1):** silent setup; the installed plugin folder matches
  the zip tree byte for byte (DLL, `LICENSE`, `data\manifest.json`,
  `data\locale\en-US.ini` and `de-DE.ini`), the manifest version matches the
  expected version, and the setup's own `ProductVersion` matches it too. Exactly
  one `master-audio-mix.dll` and one `data` folder exist - no second copy, no
  stale `data\` left from before.
- **Upgrade (step 2):** the latest published release installer is downloaded
  with the workflow's GitHub token and installed first; then the new setup is
  installed over it. The result has to match the new zip tree byte for byte. If there is no
  published release yet, the check falls back to a reinstall over the same
  version and says so.
- **Legacy copy (step 3):** dummy files are put into
  `<OBS>\obs-plugins\64bit\master-audio-mix.dll`,
  `<OBS>\data\obs-plugins\master-audio-mix\`, the nested
  `plugins\master-audio-mix\bin\64bit\` and the per-user
  `%APPDATA%\obs-studio\plugins\master-audio-mix\`. An unrelated `other-plugin`
  is added to the same folders. Installing over them has to remove every
  plugin copy and leave `other-plugin` untouched.
- **Uninstall (step 4):** `unins000.exe /VERYSILENT` runs from the installed
  plugin folder; the folder and all legacy plugin copies have to be gone, and
  `other-plugin` has to stay in ProgramData, AppData and the fake OBS folder.
- **Portable zip (step 5):** the zip is extracted into
  `<portable root>\plugins\`; its `master-audio-mix\` folder has to hold the
  DLL, `LICENSE`, `data\manifest.json` and both locales, must not carry
  `manifest.json.in`, and unpacking it must not write to `C:\ProgramData`. The
  DLL is byte-identical to the one the smoke test loads in portable OBS
  (`obs-smoke-test.ps1`), so the installed and portable copies share the
  loaded-and-tested bytes.

What stays manual: starting OBS with the installed package and seeing **Docks
-> Master Audio Mix** (and no load error), checking the *Apps & features* entry
and uninstalling through it, and starting portable OBS from the unzipped
folder. The CI runner has no audio device and no interactive desktop, so those
three checks stay in the pass above.

## What the installer does, so the steps make sense

- It writes the machine-wide plugin folder, one folder per plugin, with the
  locales next to the module.
- It removes the legacy copies on install *and* on uninstall
  (`RemoveLegacyCopies()` in `installer/RivuletMixInstaller.iss`).
- Uninstall deletes the DLL and `data\` inside the plugin folder, then the
  folder itself - never the whole `{app}` tree, so a file someone put there by
  hand is not taken along silently.

## When a step fails

Do not tag. Note the step, the path that was wrong, and the OBS log; the
installer's own log is in `%TEMP%\Setup Log <date>.txt`.
