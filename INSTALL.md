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

- OBS Studio **33 oder neuer** (Installationslayout des Installers und
  Audio-Monitoring; das Modul selbst baut und läuft unter Linux ab OBS 30,
  siehe README)
- Ein MSVC-Build des Plugins (siehe „Mit MSVC bauen")

---

## Mit MSVC bauen (für die offizielle OBS)

1. **Visual Studio 2022 Build Tools** mit Workload
   „Desktopentwicklung mit C++" installieren (liefert `cl.exe`, `cmake`,
   `ninja`).
2. **OBS SDK bereitstellen.** OBS liefert kein eigenes SDK-Zip mehr, und Qt6
   ist nicht im OBS-Installer enthalten. Das Skript des Projekts holt die
   festgeschriebenen OBS-Quellen und `obs-deps` (darin Qt6), prüft ihre
   SHA-256, baut `libobs` und `obs-frontend-api` und legt das SDK unter
   `.ci-deps` ab — danach baut es das Plugin, die Tests und das Zip. Genau
   dieses Skript benutzen die Windows-CI und das Release:

   ```powershell
   pwsh -File .github/scripts/build-windows-msvc.ps1 -Configuration Release
   ```

   Ergebnis: `.ci-deps\` (das SDK) und
   `release\master-audio-mix-<version>-windows-x64.zip`.
3. Nur wenn du selbst konfigurieren willst (in einer **x64 Native Tools**-
   Eingabeaufforderung), mit dem Präfix aus Schritt 2:

   ```bat
   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release ^
         -DCMAKE_PREFIX_PATH=%CD%\.ci-deps
   cmake --build build
   ```

   Das Präfix enthält `cmake\libobsConfig.cmake`,
   `cmake\obs-frontend-apiConfig.cmake` und die Qt6-Pakete aus `obs-deps`.

> **Hinweis für CI/Automation:** Die CMake-Datei dieses Projekts nutzt
> `find_package(ObsSdk)`. Mit dem offiziellen SDK wird automatisch das
> MSVC-`Qt6`-Paket gefunden. Der `-DOBS_SOURCE_DIR`-Fallback ist nur für
> MinGW-Entwicklungs-Builds gedacht.
>
> **Alternativ ohne lokales SDK:** Der GitHub-Actions-Workflow
> `.github/workflows/msvc-build.yml` baut das Plugin mit MSVC gegen das
> offizielle OBS SDK und stellt das fertige Installations-Zip als
> Build-Artefakt bereit (siehe README → „Continuous Integration"). Das Zip
> enthält bereits den Ordner `master-audio-mix\` (DLL, `data\`, `LICENSE`) und
> wird in `C:\ProgramData\obs-studio\plugins\` beziehungsweise
> `<Portable-Root>\plugins\` entpackt — ohne selbst zu bauen.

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

1. legt DLL, `LICENSE` und `data\` mit den Locale-Dateien und der
   `manifest.json` im OBS-33-Layout ab,
2. **entfernt vorhandene Legacy-Kopien** in `obs-plugins\64bit`,
   `data\obs-plugins\master-audio-mix`, dem alten
   `…\plugins\master-audio-mix\bin\64bit` und
   `%APPDATA%\obs-studio\plugins\master-audio-mix`, damit keine veraltete
   Version die neue überdeckt,
3. richtet einen Uninstaller ein („Apps → Rivulet Mix"),
4. bietet am Ende „OBS Studio starten" an (abwählbar, und nur wenn OBS
   gefunden wurde).

Da ProgramData maschinenweit ist, läuft das Setup immer mit Admin-Rechten
(UAC-Abfrage).

Der Installer ist **nicht signiert**: Windows SmartScreen kann beim ersten
Start „Windows protected your PC“ zeigen - *Weitere Informationen → Trotzdem
ausführen*. Die SHA-256-Prüfsummen der Dateien stehen in den Release-Notes
(`Get-FileHash <Datei> -Algorithm SHA256`).

### Manuell

Den gebauten Baum in den OBS-33-Pluginordner installieren:

```powershell
cmake --install build --config Release `
  --prefix C:\ProgramData\obs-studio\plugins\master-audio-mix
```

Das schreibt die DLL, `LICENSE`, `data\locale\*.ini` und die beim Bauen
erzeugte `data\manifest.json`. Wer von Hand kopiert, muss die
`manifest.json` aus `build\data\` mitnehmen — ohne sie kennt OBS die Version
des Plugins nicht.

Für Portable-OBS dasselbe mit `--prefix <Portable-Root>\plugins\master-audio-mix`.

---

## Downloads prüfen

Auf der Release-Seite liegen neben den Paketen `SHA256SUMS`, `LICENSE`, die
SBOM-Datei `master-audio-mix-<version>.cdx.json` und das Messwerkzeug
`echo-scan-<version>-windows-x64.exe`. Alle sieben Dateien in einen Ordner
legen, dann die Prüfsummen vergleichen:

```bash
# Linux
sha256sum -c SHA256SUMS
```

```bash
# Windows: Git Bash (ist bei Git für Windows dabei), im Download-Ordner
sha256sum -c SHA256SUMS
```

Danach die Herkunft einer Datei:

```bash
gh attestation verify RivuletMix-<version>-Setup.exe --repo thoser666/rivulet-mix
```

`gh` ist die GitHub CLI (`winget install --id GitHub.cli` unter Windows,
`sudo apt install gh` unter Debian/Ubuntu). Die Attestation bestätigt, dass
genau diese Bytes im Release-Lauf dieses Repos gebaut wurden. Signiert sind die
Pakete nicht.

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

Fader, Mute, Limiter, Monitor-Lautstärke, Ausgabegerät und Monitoring werden
**pro OBS-Profil** in einer JSON-Datei gespeichert; dazu kommt das Journal von
*Trim All Sources*:

```
<Profil-Ordner>\master-audio-mix.json
```

Gespeichert wird beim Ändern eines Reglers (gebündelt, ~400 ms nach der
letzten Änderung), beim Profilwechsel und beim Beenden von OBS. Beim Start
und bei jedem Profilwechsel wird der Zustand wiederhergestellt. Fehlende
Werte fallen auf die Standardwerte zurück (Fader 100 %, nicht stumm, Limiter
aus, Monitor-Lautstärke 100 %, Monitoring aus, kein Gerät).

## Problembehandlung

**„Failed to load module 'master-audio-mix.dll'"** im OBS-Log
(`%APPDATA%\obs-studio\logs\`):

- Plugin wurde mit MinGW gebaut → mit MSVC neu bauen (siehe oben).
- OBS ist älter als 33 → die Plugin-Schnittstelle der Version 33 und das
  Audio-Monitoring fehlen; OBS aktualisieren.

**Plugin ist im Dock-Menü nicht sichtbar:**

- Stimmt der Installationspfad? Beide Varianten oben prüfen.
- Ist `data\locale\en-US.ini` vorhanden? Ohne Locale-Datei bricht OBS das
  Laden der UI-Texte ab.

**Doppelter Ton / Rückkopplung:**

- Output Device **und** Monitor Master Bus gleichzeitig aktiv? Nur eines
  verwenden.
- Ein **direkter** Loop ist ausgeschlossen: Die interne „Master Audio Mix"-
  Quelle ist privat, hat kein Track-Routing und taucht nicht in den Advanced
  Audio Properties auf.
- **Über das Betriebssystem ist ein Loop möglich, und er klingt wie Hall.**
  „Monitor Master Bus" spielt den Bus auf dem Monitoring-Gerät, und Desktop
  Audio nimmt genau dieses Gerät ab. Sind beide dasselbe Gerät (Standard: beide
  „Standard"), landet der Bus wieder im Mix — mit der Monitoring-Verzögerung als
  späte Kopie. Das Plugin warnt rot im Dock, solange Monitoring- oder Ausgabegerät das
  Gerät einer aktiven Desktop-Audio-Quelle ist; der Timer des Plugins prüft auch
  bei geschlossenem Dock und schreibt einmal je Auftreten eine Warnzeile ins
  OBS-Log. Steht eine Seite auf „Standard“,
  fragt der Timer beim Audio-System nach dem aktuellen Standard-Endpunkt
  (WASAPI bzw. PulseAudio) — ohne ein Gerät zu öffnen. Schließt das Monitoring den Loop,
  bietet die Warnung im Dock zwei Knöpfe: „Überwachung ausschalten“ deaktiviert
  „Monitor Master Bus“, „Monitoring-Gerät ändern…“ öffnet die OBS-Einstellungen.
  Prüfen: Einstellungen → Audio,
  Monitoring-Gerät und Desktop-Audio-Gerät müssen verschieden sein. Messen
  statt hören: 10 s aufnehmen, nach WAV wandeln, `echo-scan` laufen lassen
  (siehe „Hall in einer Aufnahme messen"). Siehe README → „Feedback warning".

---

## Windows-Gerätepfade prüfen (manuell)

Der Gerätepfad des WASAPI-Backends ist auf Windows noch **nie ausgeführt**
worden: Die Windows-CI kompiliert und linkt ihn und lädt das Plugin in einem
portablen OBS (Smoke-Test), aber nichts öffnet dort ein Gerät. Der Headless-Test im Container deckt Öffnen, Warten und Wiederöffnen nur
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

Die folgenden Einheiten sind bewusst OBS-frei; sie ergeben sieben Suiten und
lassen sich ohne OBS-Installation bauen und ausführen:

- `src/master-mix-dsp.c` — der DSP-Kern (Mixdown, Gain/Clamp, Peak-Hold,
  Limiter, Monitor-Lautstärke)
- `src/master-mix-ts.h` — die Timestamp-Arithmetik, mit der der gemischte Bus
  an OBS zurückgegeben wird (die Invarianten der libobs-Uhren)
- `src/master-mix-cycle.c` — wann eine Reihe von Block-Timestamps einen
  vollständigen OBS-Zyklus bildet und wann ein Mix als still gilt
- `src/master-mix-trim.c` — die Buchführung von *Trim All Sources*:
  Basis-Lautstärken, das Journal und die Reparatur nach einem Lauf, der im
  Trim-Modus endete
- `src/master-mix-device.c` — die Geräteauswahl: was eine gespeicherte Auswahl
  beim Laden tut, wann eine erneute Prüfung fällig ist und wie lange ein
  fehlgeschlagenes Öffnen wartet

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

`ctest` führt fünfzehn Suites aus:

| Test | Inhalt |
| --- | --- |
| `master-mix-dsp-tests` | Mehrspur-Mixdown, ungeclampter Pre-Fader-Peak, Gain/Clamp, Mute, planares Mehrkanal-Layout, stille Mixe, Peak-Hold-Anstieg/Abfall, Limiter (Durchlass unter der Schwelle, sofortiger Attack pro Sample, Stereobild, Release-Erholung, ungültige Argumente), Monitor-Lautstärke |
| `master-mix-dsp-edge-tests` | Null Kanäle, Null Frames, null Source-Pointer, null Mixes, extremes Gain |
| `master-mix-ts-tests` | Trunkierung wie in libobs, Monotonie der Zyklusuhr, Einhaltung des 70-ms-Smoothing-Fensters von OBS, Regressionsschutz gegen die alte Formel |
| `master-mix-cycle-tests` | Zyklusabschluss unabhängig von der Blockreihenfolge, ein Zyklus pro Timestamp, der erste Zyklus wartet nie auf Stille, Stille nach zwei verpassten Zyklen, ein später Block ersetzt die Stille, Mixes außerhalb des gültigen Bereichs |
| `master-mix-trim-tests` | Hinzufügen/Suchen/Entfernen, Rebase relativ zum Gain, Ziel-Lautstärken, Journal (unbenannte Quellen übersprungen, doppelte Namen zusammengefasst, UUIDs erfasst), ein Eintrag pro UUID und pro Name, umbenannte Quelle über die UUID gefunden, ein wiederverwendeter Name erbt die alte Lautstärke nicht, Format-v1-Einträge fallen auf den Namen zurück, eine reine Namensquelle läuft nach drei Starts ab, Ablösung angewandter Einträge, Ladepolitik beim Profilwechsel und beim Fortsetzen des Modus, Szenensammlungs-Wechsel |
| `master-mix-device-tests` | Ladepolitik für eine gespeicherte Auswahl (keine Auswahl, `default`, vorhandenes Gerät, fehlendes Gerät in einer nutzbaren Liste, noch keine Liste), Prüfintervall (sofort fällig, nicht vor Ablauf, nicht durch eine rückwärts laufende Uhr verschoben) und die Wartezeit vor einem erneuten Öffnen (1–2 s zu Beginn, mit jedem Fehlschlag wachsend, gedeckelt) |
| `master-mix-loudness-tests` | Loudness- und Peak-Messung: Initialisierung und Stille, RMS und Peak von Konstante und Sinus, True-Peak-Schätzung zwischen Samples, K-gewichtete Kalibrierung in LUFS, Warnflags und dB-Umrechnung |
| `master-mix-compress-tests` | Master-Kompressor: Durchlass unter der Schwelle, Reduktion darüber, ein Gain für alle Kanäle, Release-Erholung, Reset, Parametersanitisierung und degenerierte Eingaben |
| `master-mix-duck-tests` | Auto-Ducking-Hüllkurve: ruhiger Trigger bleibt inaktiv, anhaltender Trigger erreicht die Menge, Release kehrt zur Einheit zurück, NaN und Grenzwerte |
| `master-mix-preset-tests` | Preset-Speicher: Voreinstellungen, Sanitisierung, NaN-Fallback, Hinzufügen/Suchen/Ersetzen, Namensregeln und Entfernen |
| `master-mix-track-tests` | Track-Fader und Mute: Gain-Klemme, Gain und Peak, Mute nullt Puffer und Peak, planares Stereolayout, NULL-Fallbacks, ungültige Werte |
| `master-mix-ring-tests` | Ringpuffer des Bus-Recorders: Initialisierung, planare zu interleaved Kopie, kurze und lange Blöcke, Umlauf über viele kleine Blöcke, Überlauf mit Drop-Zähler, fehlende Ebenen als Stille |
| `master-mix-wav-tests` | WAV-Writer mit echten Temp-Dateien: Float32 (mit fact-Chunk), PCM16 und PCM24, Header und Längen, kurze und lange Blöcke, Klemmen/NaN, Header-Aktualisierung während der Aufnahme, Finalisieren, ungültige Argumente und fehlgeschlagener Schreibstrom (inklusive `/dev/full` auf POSIX) |
| `master-mix-integration-tests` | Die echte `master-mix.c` gegen die OBS-Stubs: Presets, Trim-Wiederherstellung, Monitor-Ausgänge, Loop-Erkennung, Einstellungs-Roundtrip (inklusive Recorder-Ordner/-Format und ungültiger Werte), Clipping-Anzeige und Bus-Recorder (Start/Stop, WAV-Inhalt passend zum Master-Meter nach dem Limiter, PCM16, fehlender Ordner bei weiterlaufendem Audio, Finalisieren beim Herunterfahren) |
| `master-mix-echo-tests` | Selbsttest von `echo-scan` (ein Werkzeug, keine Suite des Plugins): erzeugt Rauschen mit und ohne verzögerte Kopie, schreibt es als 16-Bit- und Float-WAV, mono und stereo, und prüft, dass der Scanner die richtige Verzögerung meldet (40 ms, 90 ms) und eine saubere oder stille Aufnahme in Ruhe lässt; Kopien bei −6 dB und −12 dB liegen unter der Standardschwelle und über einer abgesenkten; eine Schleife bei 0.9 Verstärkung wird gemeldet, eine bei 0.5 braucht die abgesenkte Schwelle; ein Takt Musik mit wechselnden Noten wird nicht gemeldet – der Fall, gegen den die Standardschwelle kalibriert ist; und `--compare` gibt nur dann dem Monitoring die Schuld, wenn die Kopie in einer der beiden Aufnahmen liegt |

### Hall in einer Aufnahme messen

`echo-scan` ist kein ffmpeg-Filter – ffmpeg hat keinen. Es ist ein kleines
C-Werkzeug aus diesem Repo (`tests/echo-scan.c`), und cmake baut es. In den
Schritten unten macht ffmpeg nur eine Sache: es wandelt die OBS-Aufnahme in
die WAV-Datei, die das Werkzeug liest. Die Messung macht das Werkzeug.

Das Werkzeug sucht in einer Aufnahme die späte Kopie des Tons: es vergleicht
das Signal mit sich selbst über 10 bis 200 ms in bis zu acht Fenstern, die
über die Aufnahme verteilt sind, und nennt Verzögerung und Stärke. Damit wird
der Hall messbar statt nur hörbar.

Einmal bauen. Ein OBS-SDK ist nicht nötig: ohne SDK baut cmake nur die Tests
und dieses Werkzeug. Wer das veröffentlichte Windows-Paket nutzt, muss nichts
bauen: das Werkzeug liegt als `echo-scan-<version>-windows-x64.exe` im
Release.

```powershell
cmake -S . -B build
cmake --build build --target echo-scan
```

Dann wandeln und messen:

```bash
# ffmpeg wandelt nur: OBS schreibt MKV/MP4, das Werkzeug liest nur WAV
ffmpeg -i aufnahme.mkv -ac 1 -ar 48000 aufnahme.wav

# Pfad zum Werkzeug: Ninja oder MinGW: build\echo-scan.exe
#                    Visual Studio:    build\Release\echo-scan.exe
build\echo-scan.exe aufnahme.wav
```

Das Werkzeug korreliert die **erste Differenz** des Signals, nicht das Signal
selbst. Eine verzögerte Kopie übersteht das – der Filter ist linear –, ein
gleichmäßiger Bass oder ein Kick verliert aber fast seine ganze Energie und
damit die Periode, die sonst wie eine Verzögerung aussieht. Ohne den Filter
erreichten laute Drums 0.74 bei 18 ms und galten als Kopie.

Eine Kopie mit Verstärkung g ergibt `g / (1 + g^2)`, also 0.4 bei −6 dB und
0.5 bei gleicher Lautstärke. Beide Signale stecken in der Normierung,
deshalb ist 0.5 die Obergrenze für eine einzelne Kopie.

| Wert | Was er ist |
| --- | --- |
| 0.0 | nichts wiederholt sich |
| 0.1 bis 0.2 | Musik, Sprache oder Drums: ein Rhythmus, aber keine Kopie |
| 0.3 bis 0.45 | eine Kopie bei etwa −6 dB |
| 0.5 | eine Kopie bei gleicher Lautstärke; ab hier `FAIL` |
| 0.8 | eine Monitorschleife bei 0.9 Verstärkung |

Gemessen auf diesem Rechner, mono, 48 kHz: 40 Abschnitte einer
119-Minuten-Musikaufnahme liegen bei 0.19 oder darunter – ein Abschnitt
erreicht 0.67 bei einer Verzögerung, die nur 1 von 8 Fenstern teilt, und geht
deshalb durch; 68 s Sprache ergeben 0.05; 30 s laute Drums 0.02. Eine stille
Aufnahme endet mit `error: nothing to analyse` (Exit 2).

`FAIL` braucht beides: 0.50 oder mehr **und** dieselbe Verzögerung in den
meisten Fenstern. Eine Kopie bei gleicher Lautstärke erfüllt das, eine
Schleife, die fast abhebt, auch.

Eine leise Kopie findet man mit zwei Aufnahmen: 30 s mit **Monitor Master
Bus** aus, 30 s mit an, sonst alles gleich. Das Werkzeug vergleicht sie selbst:

```powershell
build\echo-scan.exe --threshold 0.30 --compare mit-monitoring.wav ohne.wav
```

Es scannt beide Aufnahmen, nimmt die Verzögerung aus der Datei mit Monitoring
und fragt die andere Datei nach derselben Verzögerung. `FAIL` (Exit 1) heißt:
die Schleife fügt eine Kopie hinzu, die die andere Aufnahme nicht hat. Haben
beide die Kopie, wiederholt sich etwas anderes. Eine Kopie bei 30 ms und −6 dB
erreichte 0.42 in Sprache (8 von 8 Fenstern), 0.33 in lauten Drums (5 von 8)
und 0.39 in Musik (8 von 8), alle drei unter `--threshold 0.30`. Der Exit-Code
sagt dasselbe für ein Skript (0 sauber, 1 späte Kopie, 2 falsche Eingabe).
`build\echo-scan.exe --selftest` prüft das Werkzeug selbst, ohne Aufnahme.
Siehe README → „Measuring the echo in a recording".

### ThreadSanitizer und AddressSanitizer

Dieselben Suiten laufen zusätzlich unter Sanitizern. Das braucht GCC oder
Clang, aber weiterhin kein OBS; jeder Lauf bekommt sein eigenes Build-
Verzeichnis, weil die Flags beim Konfigurieren festgeschrieben werden:

```bash
cmake -S . -B build-tsan -DMASTER_MIX_TESTS_SANITIZE=thread
cmake --build build-tsan
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-tsan --output-on-failure

cmake -S . -B build-asan -DMASTER_MIX_TESTS_SANITIZE=address,undefined
cmake --build build-asan
ASAN_OPTIONS=halt_on_error=1:detect_leaks=1 \
UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
ctest --test-dir build-asan --output-on-failure
```

Die `halt_on_error`-Variablen sind der Punkt: ohne sie meldet ein Sanitizer
den Fund nur und der Lauf bleibt grün. Wer Warnungen als Fehler will, ergänzt
`-DMASTER_MIX_TESTS_WERROR=ON`.

### PulseAudio im laufenden OBS (Linux)

Die Suiten oben testen Code ohne OBS. Der Ausgang über PulseAudio braucht
einen echten Server und ein echtes OBS; `.github/scripts/pulse-headless-test.sh`
startet beides ohne Desktop (privater PulseAudio-Daemon mit Null-Sink, OBS
unter Xvfb) und prüft vier Szenarien:

1. **Gerät vorhanden** — der Plugin-Stream „Master Audio Mix“ erscheint auf dem
   Null-Sink und ist entcorkt, es fließen also wirklich Audiodaten.
2. **Gerät nicht angeschlossen** (`MM_TEST_DEVICE=mm_no_such_sink`,
   `MM_TEST_EXPECT_FAILURE=1`) — die Auswahl bleibt erhalten, die Statuszeile
   nennt das Gerät, und es wird kein Stream geöffnet, statt in ein Gerät zu
   öffnen, das nur scheitern kann.
3. **Gerät erscheint im Betrieb** (`MM_TEST_LATE_DEVICE=mm_late_sink`) — der
   eigene Timer des Plugins bemerkt den neuen Sink und öffnet ihn ohne Zutun;
   Audio fließt.
4. **Gerät verschwindet im Betrieb** (`MM_TEST_LOST_DEVICE=mm_lost_sink`) — der
   Verlust wird erkannt, die Statuszeile nennt das Gerät, die Auswahl bleibt
   (kein Ausweichen auf einen anderen Sink). Nach dem Neuanlegen des Sinks
   öffnet das Plugin ihn wieder, belegt durch eine neue
   `Started output in 'mm_lost_sink'`-Zeile im Log, und Audio fließt erneut.

Am einfachsten laufen alle vier im Container, wo Server, OBS und Xvfb schon
installiert sind:

```bash
bash docker/run.sh pulse
```

Ohne Container braucht der Test `obs`, `pulseaudio`, `pulseaudio-utils`,
`xvfb`, `xauth` und einen GL-Treiber, der ohne GPU funktioniert (mesa
llvmpipe).
