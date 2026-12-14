# Installer check

`docs/WINDOWS-HAND-PASS.md` tests the plugin. This tests the package around it:
what the installer writes, what it removes, and what uninstall leaves behind.
Do it once per release, on Windows, with OBS 33 installed.

Write down the installer version, the OBS version and the result of each step.
A failed step stops the release, the same as a failed hand pass.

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
