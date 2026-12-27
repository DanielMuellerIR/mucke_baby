# Mucke, Baby!

**🌐 Sprache / Language:** [English](README.md) · [Deutsch](README.de.md)

![Mucke, Baby!](icons/social-s123.png)

Mucke, Baby! ist ein nativer Internetradio-Player für macOS, Linux und Windows mit sieben Themes, audio-reaktiven Visualizern, Titelverlauf und optionaler Stream-Aufnahme samt songweisem Export.

Die Oberfläche ist auf Deutsch und Englisch verfügbar. Der iPhone-Ableger heißt [Baby, Mucke!](https://github.com/DanielMuellerIR/baby_mucke).

## Download

- **Windows 11 x64:** [Setup 1.10.27](https://github.com/DanielMuellerIR/mucke_baby/releases/download/v1.10.27/MuckeBaby-1.10.27-windows-x64.exe) für das aktuelle Konto. Das Zertifikat ist selbstsigniert. Windows kann beim ersten Start warnen. [Prüfsummen und Quellarchive](https://github.com/DanielMuellerIR/mucke_baby/releases/tag/v1.10.27)
- **Linux x86-64:** [Version 1.10.27 herunterladen](https://github.com/DanielMuellerIR/mucke_baby/releases/tag/v1.10.27). Das TAR.GZ-Archiv enthält einen Installer für das eigene Benutzerkonto; Qt, libVLC 3 und FFmpeg kommen aus den Systempaketen. Die [Linux-Anleitung](docs/linux.md) beschreibt Prüfsumme, Abhängigkeiten und Installation mit `./install.sh`.
- **macOS 14.2+, Apple Silicon:** [Signiertes und notarisiertes DMG, v1.10.27](https://github.com/DanielMuellerIR/mucke_baby/releases/tag/v1.10.27). Öffnen und *Mucke, Baby!* in den Programme-Ordner ziehen.

## Windows 11 x64

Der [Windows-Port](docs/windows.md) lässt sich aus dem Quellcode mit
`./build-windows.ps1` bauen. Er umfasst die sieben Themes, Visualizer,
Sender und Verlauf, Aufnahme und Export, Zeitversatz für geprüfte Formate,
Mediensteuerung und eine Konsole. Die [Release-Version](windows/packaging/README.md)
prüft beim Start und alle 24 Stunden den signierten Updatefeed. Du kannst
die automatische Suche abschalten oder unter **Hilfe → Nach Updates suchen**
selbst starten. Die Installation beginnt erst nach deiner Bestätigung.

![Windows 11 mit Black MIDI und Beispieldaten für Sender und Verlauf](assets/screenshots/windows-black-midi.png)

## Linux

Die native Qt-6-Anwendung ist unter Linux Mint 22 und CachyOS auf x86-64 geprüft. Enthalten sind Radiowiedergabe, ICY-Verlauf, Sender und Gruppen, Katalogsuche, Merkliste, Aufnahme, songweiser M4A-Export, begrenzter MP3-/AAC-Zeitversatz, sieben Themes, Miniplayer, Equalizer, Einschlaftimer und MPRIS-Desktopsteuerung.

Unter **Hilfe → Nach Updates suchen** lassen sich Updates prüfen und installieren; die automatische Suche beim Start ist in den Einstellungen zuschaltbar. Qt, libVLC 3 und FFmpeg kommen aus den Systempaketen. ShazamKit-Erkennung, Apple-Kurzbefehle und Sparkle-Updates bleiben macOS-spezifisch. Aus dem Quellcode bauen und installieren: `./build.sh` und `./install.sh`. Einrichtung, Datenpfade, Codecgrenzen und Tests stehen in der [Linux-Anleitung](docs/linux.md).

Unter 780 Pixeln Fensterbreite verschwindet der mittlere Visualizer. Ist kein weiteres Visualizer-Fenster sichtbar, pausiert seine Analyse; die Radiowiedergabe läuft weiter.

![Linux-App mit Beispieldaten für Sender und Verlauf](assets/screenshots/linux-black-midi.png)

## Screenshots

Auf allen drei Plattformen ist Black MIDI voreingestellt. Eine gespeicherte Theme-Auswahl bleibt erhalten.

Die folgenden Bilder zeigen die sieben Themes der macOS-App mit Beispieldaten. Unter Windows und Linux sind dieselben Themes verfügbar.

<p align="center"><img src="assets/screenshots/retro.png" width="860" alt="Retro mit zwei analogen Pegelanzeigen"></p>

| Standard | Acid Rave | Fanzine |
|:--:|:--:|:--:|
| ![Standard](assets/screenshots/standard.png) | ![Acid Rave](assets/screenshots/acid.png) | ![Fanzine](assets/screenshots/fanzine.png) |
| **GuitarAmp** | **Danish** | **Black MIDI** |
| ![GuitarAmp](assets/screenshots/guitaramp.png) | ![Danish](assets/screenshots/danish.png) | ![Black MIDI](assets/screenshots/midi.png) |

## Steuerung über die Kommandozeile

Bei laufender Desktop-App ab Version 1.10.20 durchsuchen
`mucke-baby find --name 'Jazz'` und `mucke-baby find --group 'Nachtsender'` die
Senderliste. `mucke-baby play STATION_ID` startet einen gespeicherten Sender,
`mucke-baby current-title` fragt den aktuellen Titel ab. Unter macOS liegt das
Programm im App-Bundle unter `Contents/MacOS/mucke-baby`, unter Windows heißt es
`mucke-baby.exe`. JSON-Felder und Exitcodes
stehen in der [Kommandozeilenreferenz](docs/cli.md).

## Unter macOS starten (Kommandozeile / headless-tauglich)

Das Buildskript kompiliert das App-Bundle mit `swiftc`. Verwende Xcode 26.3 oder neuer mit den Werkzeugen für App-Intents-Metadaten.

```bash
./build.sh                                       # baut "build/Mucke, Baby!.app" (lädt beim ersten Build VLCKit und Sparkle)
./run.sh                                         # bauen + starten
open "build/Mucke, Baby!.app"                    # starten
"build/Mucke, Baby!.app/Contents/MacOS/MuckeBaby" # starten mit Logs (Debug)
```

### Headless / Automatisierung

- **Headless-Regressionstests:** `bash Tests/run-tests.sh` führt die vorhandenen Harnesses auf Apple-Silicon-macOS aus, ohne App-Start oder VLCKit-Download. HTTP-Fixtures nutzen ausschließlich Loopback. Der macOS-CI-Job führt denselben Befehl aus und baut und prüft das App-Bundle mit den festgelegten Framework-Versionen.
- **Exportcodecs und Schnittpositionen:** `python3 Tests/export-codecs.py` und `python3 Tests/export-positions.py` erzeugen temporäre Audiofixtures und dekodieren Exporte unabhängig mit FFmpeg. Die Positionsprüfung vergleicht markierte Schnitte mit und ohne Fade und prüft bytegleiche Vorhör- und Speicherdateien. Beide Befehle benötigen FFmpeg; lesbare Quellcodecs hängen von der macOS-Version ab.
- **Equalizer-Signalprüfung:** `python3 Tests/audio-effects.py` misst den gepinnten VLCKit-Equalizer über seinen PCM-Dateiausgang, unabhängig mit FFmpeg dekodiert. Geprüft werden neutraler Pegel, eine gezielte Bandabsenkung und Headroom. Der Dateiausgang besitzt keinen Lautstärkeregler; er ersetzt keine CoreAudio-, Stumm- oder Hörprüfung.
- **Automatische Theme-Screenshots:** `MUCKE_SHOTS=<verzeichnis>` setzen — die App schaltet durch alle Themes, schreibt je ein PNG und beendet sich. `MUCKE_SHOT_W=<punkte>` überschreibt die Fensterbreite; die Layoutbaseline nutzt 940 und 660 macOS-Punkte.
  ```bash
  MUCKE_SHOTS=/tmp/shots "build/Mucke, Baby!.app/Contents/MacOS/MuckeBaby"
  ```
  Dafür einen Testbenutzer verwenden oder vorher App-Preferences sichern und danach wiederherstellen: Der Screenshotlauf verändert das gewählte Theme. `CFFIXED_USER_HOME` isoliert Dateien, aber nicht zuverlässig den Preferences-Daemon.
- **Installieren oder Release bauen** — drei Einstiegspunkte, bewusst getrennt:
  ```bash
  ./build.sh                        # baut nur, bleibt in build/
  ./install.sh                      # baut, notarisiert, installiert nach /Applications
  ./release.sh                      # baut, notarisiert, packt das DMG — installiert nie
  ./release.sh --no-finder-layout   # ohne Finder-Fensterlayout (für headless Läufe)
  ```
  `install.sh` und `release.sh` notarisieren zuerst die **App selbst** und heften ihr das
  Ticket an. Das zählt hier doppelt: Eine aus dem Disk-Image herausgezogene App hätte sonst
  kein eigenes Ticket, und Sparkle entpackt die neue Version beim Update selbst.
  Der notarytool-Profilname kommt aus `NOTARY_PROFILE` oder
  `git config --local muckeBaby.notaryProfile <profil>` — Keychain-Profile sind pro Mac
  lokal und werden nie synchronisiert.

## macOS-Funktionen

### Wiedergabe und Darstellung

- **Internetradio** spielt MP3, AAC, Ogg/Vorbis, Opus, FLAC und weitere Formate über VLCKit. Die App löst PLS-, M3U-, ASX-, XSPF- und Tune.ashx-Playlists auf. Starte von Hand, mit dem letzten oder mit einem fest gewählten Sender. Nach Verbindungsfehlern versuchen Wiedergabe und Metadatenverbindung unabhängig voneinander einen Neustart.
- **Zeitversatz** nutzt die vorhandene Stream-Verbindung für einen optionalen MP3-/AAC-ADTS-Puffer. Hauptfenster und Miniplayer teilen Pause, Sprünge, Titelzeitleiste und Rückkehr zu Live. Der Puffer hält bis zu fünf Minuten und 32 MiB komprimiertes Audio, stoppt unter 10 GiB freiem Speicher und leert sich bei Senderwechsel oder beim Beenden. HLS spielt live. Siehe [Puffer und Formatgrenzen](docs/timeshift-buffer.md).
- **Sieben Themes** stehen für Hauptfenster, Miniplayer und Vollbild-Visualizer bereit. Der Miniplayer lässt sich im Vordergrund halten. Zehnband-Equalizer, Senderpegel und Einschlaftimer wirken auf die Wiedergabe. Aufnahmen behalten die ursprünglichen Audiobytes.

### Sender, Verlauf und Merkliste

- **Eigene Sender** lassen sich sortieren, gruppieren, suchen und als Favoriten markieren. ⌘K öffnet die Schnellauswahl. Fünf Tastenkürzel sind frei belegbar. Importiere kuratierte Genre-Listen oder filtere und höre Vorschläge aus [Radio Browser](https://www.radio-browser.info) vor. Bei Katalogsendern kannst du eine vorgeschlagene Ersatzadresse vergleichen und ausdrücklich übernehmen.
- **Der Verlauf** zeigt ICY-Titel mit Sender und Zeit. Suche nach Titel oder Zeitraum, öffne Musiklinks zu Apple Music und Spotify oder speichere Titel in der unabhängigen Merkliste. Die Merkliste exportiert sichtbare Treffer als UTF-8-Text oder CSV.
- **Bibliotheksaustausch** zeigt Importe vor dem Speichern in einer Vorschau und fragt bei Konflikten nach. Sender, Gruppen und gemerkte Titel lassen sich als JSON austauschen. Aufnahmen, Verlauf und Geräteeinstellungen bleiben lokal. Siehe [Austauschformate](docs/library-exchange.md).

### Aufnahme und Export

- **Stream-Aufnahme** ist standardmäßig aus. Aktiviert schreibt sie über die bestehende Metadatenverbindung nach `~/Music/MuckeBaby/Aufnahmen/`, stoppt unter 10 GiB freiem Speicher und zeigt Warte-, Aufnahme- und Fehlerzustände. Die Bibliothek listet Dateien unabhängig vom Verlauf und kann abgeschlossene Aufnahmen vorhören.
- **M4A-Export** bietet Start- und Endkorrektur, optionale Blenden und Vorhören der vorbereiteten Datei. Interpret, Titel und Sender bleiben als Metadaten erhalten. Stapel mit bis zu 100 Titeln zeigen jedes Ergebnis und erlauben Abbruch.
- **Löschen** erfordert eine Bestätigung, wenn der gesamte Verlauf geleert wird. Die Aufnahmen bleiben dabei erhalten. Eine eigene Aktion löscht alle abgeschlossenen Aufnahmen und erhält Verlauf sowie laufende Aufnahme.

### macOS-Integration

- **Mediensteuerung und Kurzbefehle** zeigen Sender und Titel im Kontrollzentrum. [Apple-Kurzbefehle](docs/shortcuts.md) können gespeicherte Sender starten, stoppen, die Lautstärke setzen, Titel abfragen und merken.
- **Musik erkennen** öffnest du über die Wellenform-Suche. Shazam bekommt einen Fingerabdruck von bis zu zwölf Sekunden gehörter Musik. Du kannst abbrechen, den Treffer für die Anzeige übernehmen oder mit seiner Herkunft merken. Die Erkennung benötigt Audiofreigabe und Internet. Bei eigenen Builds muss ShazamKit für die signierte App-ID aktiviert sein.
- **Updates** nutzen den signierten Sparkle-Feed und werden nach Bestätigung installiert. Die App benötigt kein Konto. Siehe [Netzwerkzugriffe und lokale Daten](#daten).

### Audiofreigabe

Visualizer und Musikerkennung analysieren die eigene Ausgabe über einen CoreAudio-Process-Tap. macOS kann beim ersten Start des Taps um Freigabe bitten. Mit derselben Developer-ID-Signatur und Bundle-ID erkennt macOS die App über Builds hinweg. Radio spielt auch ohne Freigabe weiter. Bei Lautstärke null gibt es kein Signal für die Visualizer.

## Daten

Unter macOS liegen die Sender in einer editierbaren JSON-Datei:

```
~/Library/Application Support/MuckeBaby/stations.json
```

Beim ersten Start übernimmt die App die Startliste aus dem Bundle. Bei einem lokalen macOS-Build verwendet `build.sh` die Datei `Resources/seed-stations.json`, wenn du sie angelegt hast. Sonst bindet es `Resources/seed-stations.example.json` ein, die allgemeine Liste für die Weitergabe. Linux und Windows verwenden immer die allgemeine Liste.

Die App verbindet sich für die Wiedergabe und Live-Titel mit dem gewählten Sender. Katalogsuchen gehen an Radio Browser und Musiklinks öffnen Apple Music oder Spotify. Auf Wunsch fragt die App Interpret und Titel bei lyrics.ovh ab, um den Songtext zu suchen. Die Updatesuche prüft den jeweiligen Veröffentlichungsfeed. Unter macOS sendet die Musikerkennung auf Wunsch einen Audio-Fingerabdruck an Shazam.

## Fremdbestandteile und Lizenzen

Das macOS-Bundle enthält VLCKit und Sparkle. Die Windows-Pakete enthalten Qt, libVLC, FFmpeg-Werkzeuge und die Microsoft-C++-Laufzeit. Linux verwendet Systembibliotheken und ein separat installiertes FFmpeg. Im Quellbaum für Linux und Windows liegen Zilla Slab, Geist und Geist Mono unter der SIL Open Font License 1.1. Bestandteile, Versionen, Lizenzhinweise und Quelllinks stehen in [THIRD-PARTY.md](THIRD-PARTY.md).

Für den eigenen Quellcode gilt die [MIT-Lizenz](LICENSE).

## Voraussetzungen

- **macOS-Quellcodebau:** Apple Silicon und eine macOS-Version, die Xcode 26.3 oder neuer unterstützt. Die fertige App läuft ab macOS 14.2.
- **Windows 11 x64:** Das Setup enthält die Laufzeitbibliotheken. Für den [Eigenbau](docs/windows.md) werden Visual Studio 2022 mit C++ und Windows SDK, PowerShell 7.2+, CMake und Ninja benötigt.
- **Linux:** x86-64, Qt ab 6.4, libVLC 3 und PulseAudio oder PipeWire-Pulse. FFmpeg wird für den Export benötigt. Siehe [Laufzeit- und Buildabhängigkeiten](docs/linux.md).


Vom Linux-Mint-Applet Radio++ inspiriert; es wurde kein Code und kein Asset von Radio++ übernommen.
