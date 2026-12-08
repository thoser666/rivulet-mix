Rivulet Mix OBS Plugin - User Guide (English)
==========================================

Installation
------------
1. Run `RivuletMix-<version>-Setup.exe` (built with Inno Setup from
   `RivuletMixInstaller.iss`, see below).
2. Choose the installation mode:
   * **All users** (admin required) - installs into the OBS program folder.
   * **Current user** (no admin required) - installs into the per-user plugin
     folder `%APPDATA%\obs-studio\plugins\master-audio-mix`, which OBS 28+
     scans automatically.
3. The installer shows a **Select Destination Location** page where you choose
   the target directory. Defaults:
   * All users: auto-detected OBS Studio installation, fallback
     `C:\Program Files\obs-studio`.
   * Current user: `%APPDATA%\obs-studio\plugins\master-audio-mix`.
   Change it if your OBS is installed elsewhere (portable version, custom
   directory, etc.).
4. The installer copies the plugin DLL and data files into the appropriate
   OBS plugin directories and optionally launches OBS.

The mode can also be preset on the command line:
`RivuletMix-<version>-Setup.exe /CURRENTUSER` or `/ALLUSERS`.

Using the Plugin
----------------
1. Open OBS Studio.
2. Add an audio source (e.g., **Audio Input Capture** or **Audio Output Capture**).
3. Right‑click the source in the *Sources* list and choose **Filters**.
4. Click the **+** button, select **Audio Filter**, and choose **Rivulet Mix**.
5. The Rivulet Mix filter UI appears. Adjust the mixing parameters as needed:
   * **Mix Mode** – select the desired mixing algorithm.
   * **Gain** – control the output level.
   * **Bypass** – enable to temporarily disable processing.
6. Click **Close** to apply the filter.

Uninstalling
------------
Use *Settings → Apps → Installed apps → Rivulet Mix*, or run `unins000.exe`
from the chosen installation folder (OBS program folder for all-users
installs, `%APPDATA%\obs-studio\plugins\master-audio-mix` for per-user
installs). It will delete the plugin files and data.

Building the Installer
----------------------
Requires [Inno Setup 6](https://innosetup.com) and an MSVC plugin build at
`build-msvc\Release\master-audio-mix.dll`:

```bat
"C:\Program Files (x86)\Inno Setup 6\ISCC.exe" installer\RivuletMixInstaller.iss
```

The result is written to `release\RivuletMix-<version>-Setup.exe`.

Support & Feedback
------------------
For issues or feature requests, please open an issue on the project's GitHub
repository.
