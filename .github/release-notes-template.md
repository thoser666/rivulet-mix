Master bus, master fader and master level meter for OBS Studio 33+ on Windows.

### Downloads

| File | What it is |
| --- | --- |
| `RivuletMix-{{VERSION}}-Setup.exe` | Installer for OBS 33. Installs to `C:\ProgramData\obs-studio\plugins\master-audio-mix` and needs administrator rights. |
| `master-audio-mix-{{VERSION}}-windows-x64.zip` | Portable plugin folder. Unzip so that `plugins\master-audio-mix\` contains `master-audio-mix.dll` and `data\`. |

### Requirements

- Windows 10 or 11, 64-bit
- OBS Studio 33.0 or newer

### Install

1. Close OBS Studio.
2. Run the installer, or unzip the portable package into
   `C:\ProgramData\obs-studio\plugins\`.
3. Start OBS Studio and open **Docks → Master Audio Mix**.

To hear the mix, enable **Monitor Master Bus** (playback through OBS' monitoring
device) or select a device in the **Output Device** list. Use one or the other,
not both.

### What changed in {{VERSION}}

{{CHANGELOG}}

### Notes

- The fader controls the plugin's master bus. OBS exposes no post-mix gain
  stage to plugins, so the stream/record level only changes with
  *Trim All Sources* enabled.
- The binaries are not code-signed, so Windows SmartScreen may show a warning.

### Checksums

```
SHA-256  RivuletMix-{{VERSION}}-Setup.exe
{{SHA256_SETUP}}

SHA-256  master-audio-mix-{{VERSION}}-windows-x64.zip
{{SHA256_ZIP}}
```

Full changelog: [CHANGELOG.md](https://github.com/thoser666/rivulet-mix/blob/{{TAG}}/CHANGELOG.md)
