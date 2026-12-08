# Installation — Master Audio Mix für OBS Studio

Diese Anleitung beschreibt, wie das Plugin in eine **installierte OBS Studio
Version** (Windows) eingebaut wird, und klärt die eine entscheidende
Voraussetzung, ohne die das Plugin dort nicht lädt.

---

## Wichtig: Toolchain muss zu OBS passen (C++ ABI)

OBS Studio für Windows wird offiziell mit **MSVC** gebaut. Das gilt auch für
die mitgelieferten Qt6-DLLs (`Qt6Core.dll` etc.): Sie exportieren C++-Symbole
im **MSVC-Mangling** (`??0QTimer@@QEAA@...`).

Dieses Plugin hat ein Qt-Dock, das gegen Qt6 gelinkt ist. Ein mit **MinGW /
GCC** gebautes Plugin importiert dieselben Symbole im **GCC-Mangling**
(`_ZN6QTimer5startEv...`). Windows löst DLL-Importe nach Modulname auf — OBS
lädt sein eigenes (MSVC-)Qt, die GCC-Symbole des Plugins existieren darin
nicht, und der Plugin-Loader wirft das Plugin ab (Fehler 126/127 im
OBS-Log: `Failed to load module 'master-audio-mix.dll'`).

**Konsequenz:**

| Build-Toolchain | Lädt in offizieller OBS (Windows)? |
| --- | --- |
| MSVC (wie OBS selbst) | ✅ Ja |
| MinGW/GCC | ❌ Nein (C++-ABI-Inkompatibilität bei Qt) |

Diese Einschränkung betrifft **nur Windows**. Auf **Linux** baut OBS
üblicherweise mit GCC/Clang, und das Plugin wird mit derselben Toolchain
gebaut — dort gibt es keinen ABI-Konflikt.

Der MinGW-Build ist damit ein **Entwicklungs-Build** (kompilieren, Unit-Tests,
Smoke-Test gegen OBS-DLLs) und kein Installations-Build für die offizielle
OBS. Für die Installation in einer offiziellen OBS-Installation wird das
Plugin mit MSVC gebaut (siehe unten).

---

## Voraussetzungen

- OBS Studio **28 oder neuer** (getestet mit 32.2.1)
- Ein MSVC-Build des Plugins (siehe „Mit MSVC bauen")

---

## Mit MSVC bauen (für die offizielle OBS)

1. **Visual Studio 2022 Build Tools** mit Workload
   „Desktopentwicklung mit C++" installieren (liefert `cl.exe`, `cmake`,
   `ninja`).
2. **OBS SDK** herunterladen — es enthält MSVC-`libobs`/`obs-frontend-api`
   CMake-Pakete **und die passende MSVC-Qt6**. Auf
   <https://obsproject.com/wiki/Install-Instructions> gibt es den Link auf die
   neueste SDK-Version („Windows SDK"). Alternativ den Download-Link aus den
   OBS-Release-Notes einer Version nehmen.
3. Konfigurieren (in einer **x64 Native Tools**-Eingabeaufforderung):

   ```bat
   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release ^
         -DCMAKE_PREFIX_PATH=C:\obs-sdk
   cmake --build build
   ```

   `C:\obs-sdk` ist der Ordner, in dem das SDK entpackt wurde (enthält
   `lib/cmake/libobs`, `lib/cmake/obs-frontend-api` und die Qt6-Pakete).

> **Hinweis für CI/Automation:** Die CMake-Datei dieses Projekts nutzt
> `find_package(ObsSdk)`. Mit dem offiziellen SDK wird automatisch das
> MSVC-`Qt6`-Paket gefunden. Der `-DOBS_SOURCE_DIR`-Fallback ist nur für
> MinGW-Entwicklungs-Builds gedacht.
>
> **Alternativ ohne lokales SDK:** Der GitHub-Actions-Workflow
> `.github/workflows/msvc-build.yml` baut das Plugin mit MSVC gegen das
> offizielle OBS SDK und stellt das fertige Installations-Zip als
> Build-Artefakt bereit (siehe README → „Continuous Integration"). Das kann
> direkt entpackt werden (User-Plugin-Ordner unten), ohne selbst zu bauen.

---

## Installieren

### Wohin OBS 33 Plugins lädt

OBS 33 hat den Plugin-Speicherort vereinheitlicht
([Legacy Plugin Developer Info](https://obsproject.com/kb/legacy-plugin-developer-info)).
Drittplugins liegen jetzt in **einem** Ordner pro Plugin, mit den
Übersetzungen direkt daneben:

```
C:\ProgramData\obs-studio\plugins\master-audio-mix\
├── master-audio-mix.dll
└── data\
    └── locale\
        ├── en-US.ini
        └── de-DE.ini
```

Im Portable-Modus entsprechend `<Portable-Root>\plugins\master-audio-mix\`.
Die alten Orte (`<OBS>\obs-plugins\64bit\…`, `…\plugins\<name>\bin\64bit\…`)
liest OBS 33 noch, markiert sie aber als **Legacy** und lädt sie ab OBS 34.0
nicht mehr.

### Per Setup.exe (empfohlen)

`release\RivuletMix-<version>-Setup.exe` (gebaut mit Inno Setup, siehe
`installer/`) installiert nach
`C:\ProgramData\obs-studio\plugins\master-audio-mix` und

1. legt DLL und Locale-Dateien im OBS-33-Layout ab,
2. **entfernt vorhandene Legacy-Kopien** in `obs-plugins\64bit`,
   `data\obs-plugins\master-audio-mix`, dem alten
   `…\plugins\master-audio-mix\bin\64bit` und
   `%APPDATA%\obs-studio\plugins\master-audio-mix`, damit keine veraltete
   Version die neue überdeckt,
3. richtet einen Uninstaller ein („Apps → Rivulet Mix").

Da ProgramData maschinenweit ist, läuft das Setup immer mit Admin-Rechten
(UAC-Abfrage).

### Manuell

DLL und `data`-Ordner in den OBS-33-Pluginordner kopieren:

```powershell
$dest = "C:\ProgramData\obs-studio\plugins\master-audio-mix"
New-Item -ItemType Directory -Force -Path "$dest\data\locale" | Out-Null
Copy-Item build\master-audio-mix.dll $dest
Copy-Item data\locale\*.ini "$dest\data\locale"
```

Für Portable-OBS denselben Baum unter `<Portable-Root>\plugins\` anlegen.

---

## Nach dem Start

1. OBS starten.
2. Menü **Docks → Master Audio Mix** aktivieren.
3. **Monitor Master Bus** anklicken, um den Mix auf dem OBS-Monitoring-Gerät
   zu hören (Einstellungen → Audio → Monitoring-Gerät), oder im Dropdown
   **Output Device** direkt ein Gerät wählen (nicht beides gleichzeitig —
   sonst hört man den Mix doppelt).
4. Optional **Trim All Sources** aktivieren, damit der Master-Fader zusätzlich
   alle Quellen-Lautstärken relativ skaliert (Warnhinweis im Dock beachten).

---

## Profil-Einstellungen

Fader, Mute, Ausgabegerät und Monitoring werden **pro OBS-Profil** in einer
JSON-Datei gespeichert:

```
<Profil-Ordner>\master-audio-mix.json
```

Gespeichert wird beim Ändern eines Reglers (gebündelt, ~400 ms nach der
letzten Änderung), beim Profilwechsel und beim Beenden von OBS. Beim Start
und bei jedem Profilwechsel wird der Zustand wiederhergestellt. Fehlende
Werte fallen auf die Standardwerte zurück (Fader 100 %, nicht stumm,
Monitoring aus, kein Gerät).

## Problembehandlung

**„Failed to load module 'master-audio-mix.dll'"** im OBS-Log
(`%APPDATA%\obs-studio\logs\`):

- Plugin wurde mit MinGW gebaut → mit MSVC neu bauen (siehe oben).
- OBS ist älter als 28 → Qt5/obs-frontend-api fehlen; OBS aktualisieren.

**Plugin ist im Dock-Menü nicht sichtbar:**

- Stimmt der Installationspfad? Beide Varianten oben prüfen.
- Ist `data\locale\en-US.ini` vorhanden? Ohne Locale-Datei bricht OBS das
  Laden der UI-Texte ab.

**Doppelter Ton / Rückkopplung:**

- Output Device **und** Monitor Master Bus gleichzeitig aktiv? Nur eines
  verwenden.
- Ein Feedback-Loop ist ausgeschlossen: Die interne „Master Audio Mix"-
  Quelle ist eine private Quelle ohne Track-Routing und taucht daher nicht
  in den Advanced Audio Properties auf (siehe README → „Feedback warning").

---

## Windows-Gerätepfade prüfen (manuell)

Der Gerätepfad des WASAPI-Backends ist auf Windows noch **nie ausgeführt**
worden: Die Windows-CI kompiliert und linkt ihn, aber nichts öffnet dort ein
Gerät. Der Headless-Test im Container deckt Öffnen, Warten und Wiederöffnen nur
für PulseAudio ab — ein Runner ohne Audio-Endgerät kann keines verlieren. Diese
drei Fälle deshalb vor einem Release einmal von Hand durchspielen.

Vorbereitung: OBS mit `obs64.exe --verbose` starten (die Wiederholungen stehen
auf Debug-Level), **Docks → Master Audio Mix** öffnen, in **Output Device** ein
USB-Gerät wählen und den Master darüber hörbar machen. Jede Aktion steht im Log
(`%APPDATA%\obs-studio\logs\`) unter `[Master Audio Mix]`; die Statuszeile im
Dock nennt dieselbe Ursache in der Oberflächensprache.

### 1. USB-Gerät im Betrieb ziehen

- Gerät abziehen, während der Master darüber läuft.
- **Erwartet:** Der Ton stoppt sofort, die Statuszeile meldet, dass das Gerät
  nicht mehr funktioniert (mit Gerätenamen), die Auswahl bleibt im Dropdown.
  Nach dem Wiederanstecken öffnet sich das Gerät von selbst, der Ton ist wieder
  da, die Meldung verschwindet.
- **Im Log:** `output device '<id>' stopped working`, beim Wiederanstecken
  `is connected again; opening it`.

### 2. Gerät im Exklusivmodus belegen

- Das Gerät in einer anderen Anwendung exklusiv belegen (z. B. Audacity mit
  Host **Windows WASAPI** und gesetztem **Exclusive Mode**, oder eine DAW),
  dann im Dock dasselbe Gerät wählen.
- **Erwartet:** Kein Ton, die Statuszeile meldet, dass das Gerät nicht geöffnet
  werden konnte, und der Versuch wird von selbst wiederholt: nach 1 s, 2 s, 5 s,
  10 s, 20 s, 30 s, dann im Minutenabstand. Nach dem Freigeben öffnet sich das
  Gerät selbst; sofort erneut im Dock gewählt, öffnet es ohne Wartezeit.
- **Im Log:** `failed to create device output`, je Versuch
  `still cannot be opened (attempt N)`, beim Erfolg
  `opened after N failed attempt(s)`.

### 3. Dock geschlossen lassen

- Fall 1 oder 2 wiederholen, aber vorher **Docks → Master Audio Mix** abwählen
  (Dock zu, OBS läuft weiter).
- **Erwartet:** Das Gerät wird trotzdem wieder geöffnet — die Wartung hängt am
  eigenen Timer des Plugins, nicht an der Meter-Aktualisierung des Docks. Nur
  die Statuszeile ist unsichtbar, solange das Dock zu ist.
- Das ist der Fall, in dem eine Regression auffällt, die die Wiederholung wieder
  an das offene Dock bindet.

**Als Fehler zählen:** ein steckengebliebener Zustand (Meldung bleibt nach dem
Wiederanstecken, kein Ton), ein stiller Ausfall ohne Logzeile, ein Gerät, das
nach dem Freigeben erst durch erneutes Auswählen öffnet, oder eine Wiederholung,
die ohne offenes Dock ausbleibt.

---

## Tests ausführen

Zwei Einheiten sind bewusst OBS-frei und lassen sich daher ohne
OBS-Installation testen:

- `src/master-mix-dsp.c` — der DSP-Kern (Mixdown, Gain/Clamp, Peak-Hold)
- `src/master-mix-ts.h` — die Timestamp-Arithmetik, mit der der gemischte Bus
  an OBS zurückgegeben wird (die Invarianten der libobs-Uhren)

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

`ctest` führt drei Suites aus:

| Test | Inhalt |
| --- | --- |
| `master-mix-dsp-tests` | Mehrspur-Mixdown, ungeclampter Pre-Fader-Peak (echte Clipping-Erkennung), Gain/Clamp, Mute, planares Mehrkanal-Layout, stille Mixe, Peak-Hold-Anstieg/Abfall |
| `master-mix-dsp-edge-tests` | Null Kanäle, Null Frames, null Source-Pointer, null Mixes, extremes Gain |
| `master-mix-ts-tests` | Trunkierung wie in libobs, Monotonie der Zyklusuhr, Einhaltung des 70-ms-Smoothing-Fensters von OBS, Regressionsschutz gegen die alte Formel |

Ein Smoke-Test, der die gebaute DLL mit allen OBS-Runtime-DLLs lädt, findet
sich unter `deps/load-test/` (Entwicklungs-Hilfe, nicht Teil des Installs).
