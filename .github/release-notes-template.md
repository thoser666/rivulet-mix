Master bus, master fader and master level meter for OBS Studio 33+.
Windows and Linux x86_64 builds; macOS is not supported.

### Downloads

| File | Platform | What it is |
| --- | --- | --- |
| `RivuletMix-{{VERSION}}-Setup.exe` | Windows | Installer for OBS 33. Installs to `C:\ProgramData\obs-studio\plugins\master-audio-mix` and needs administrator rights. |
| `master-audio-mix-{{VERSION}}-windows-x64.zip` | Windows | Portable plugin folder. Unzip so that `plugins\master-audio-mix\` contains `master-audio-mix.dll`, `LICENSE` and `data\`. |
| `echo-scan-{{VERSION}}-windows-x64.exe` | Windows | The `echo-scan` measurement tool on its own. It looks for a late copy of the audio in a recording, so reverb becomes a number. It is not part of the plugin and not needed to run one. |
| `master-audio-mix-{{VERSION}}-linux-x86_64.tar.gz` | Linux | Plugin folder for `~/.local/share/obs-studio/plugins/`. Built against OBS 33 and run in a headless OBS before publishing. |
| `master-audio-mix-{{VERSION}}.cdx.json` | all | CycloneDX SBOM: the OBS SDK and obs-deps release this build uses, plus the SHA-256 of every file here. That is what to read when a CVE is published for a library OBS ships. |
| `SHA256SUMS` | all | SHA-256 of the four packages, the SBOM and `LICENSE`. Put all seven files in one directory and run `sha256sum -c SHA256SUMS`. |

### Requirements

| Platform | Needs |
| --- | --- |
| Windows | Windows 10 or 11, 64-bit; OBS Studio 33.0 or newer (the installer writes OBS 33's plugin layout) |
| Linux | x86_64; OBS Studio 33.0 or newer for the full feature set - the module also builds and runs on 30 (CI tests it there), but audio monitoring needs 33; Qt 6 and libpulse (the module links both) |

### Install

**Windows**

1. Close OBS Studio.
2. Run the installer, or unzip the portable package into
   `C:\ProgramData\obs-studio\plugins\`.
3. Start OBS Studio and open **Docks → Master Audio Mix**.

**Linux**

1. Close OBS Studio.
2. Unpack the tarball into the OBS 33 user plugin folder:

   ```bash
   mkdir -p ~/.local/share/obs-studio/plugins
   tar -xzf master-audio-mix-{{VERSION}}-linux-x86_64.tar.gz \
     -C ~/.local/share/obs-studio/plugins
   ```

3. Start OBS Studio and open **Docks → Master Audio Mix**.

For a system-wide install, put `master-audio-mix.so` into
`/usr/lib/obs-modules/plugins/` and its `data/` into
`/usr/share/obs/obs-modules/plugins/master-audio-mix/`.

To hear the mix, enable **Monitor Master Bus** (playback through OBS' monitoring
device) or select a device in the **Output Device** list. Use one or the other,
not both.

### What changed in {{VERSION}}

{{CHANGELOG}}

### Notes

- The fader controls the plugin's master bus. OBS exposes no post-mix gain
  stage to plugins, so the stream/record level only changes with
  *Trim All Sources* enabled.
- Direct playback uses WASAPI on Windows and PulseAudio (or its PipeWire
  compatibility layer) on Linux.
- macOS is not supported: there is no macOS build, so no file is published for
  it.
- The binaries are not code-signed, so Windows SmartScreen may show a warning.
  Each file does carry a build provenance attestation instead:
  `gh attestation verify <file> --repo thoser666/rivulet-mix` shows that it
  was built by this repository's release workflow, from the tag, and
  compares the digest with the file you have.
- **Source code.** The plugin and `echo-scan` are GPL-2.0-or-later; the full
  licence text ships as `LICENSE`. The source of this release is the
  repository at the tag:
  [`{{TAG}}`](https://github.com/thoser666/rivulet-mix/tree/{{TAG}}). That is
  the exact code these files were built from, so no separate source archive
  is needed - this link is the source the licence asks for.

### Checksums

```
SHA-256  RivuletMix-{{VERSION}}-Setup.exe
{{SHA256_SETUP}}

SHA-256  master-audio-mix-{{VERSION}}-windows-x64.zip
{{SHA256_ZIP}}

SHA-256  echo-scan-{{VERSION}}-windows-x64.exe
{{SHA256_ECHOSCAN}}

SHA-256  master-audio-mix-{{VERSION}}-linux-x86_64.tar.gz
{{SHA256_LINUX}}

SHA-256  LICENSE
{{SHA256_LICENSE}}

SHA-256  master-audio-mix-{{VERSION}}.cdx.json
{{SHA256_SBOM}}
```

Full changelog: [CHANGELOG.md](https://github.com/thoser666/rivulet-mix/blob/{{TAG}}/CHANGELOG.md)
