# Mucke, Baby! unter Windows 11 x64

Der Windows-Port verwendet dieselben Qt-Widgets, Themes, Datenmodelle und
Medienfunktionen wie die Linux-App. Die Windows-spezifischen Teile liegen in
`windows/`. Die Produktversion stammt aus `Sources/Models.swift`.

## Lokaler Build

Vorausgesetzt werden Windows 11 x64, PowerShell 7.2 oder neuer, Visual Studio
2022 (Community oder Build Tools) mit C++-Desktopwerkzeugen, Windows SDK, CMake ab 3.24 und
Ninja. Für die Installationsdatei wird Inno Setup ab 6.3 benötigt.
In einer eigenen PowerShell-Sitzung im Projektordner ausführen.

```powershell
.\build-windows.ps1 -Iscc 'C:\Pfad\zu\ISCC.exe'
```

Ohne `-Iscc` entsteht ein eigenständig startbarer Programmordner. Der erste
Lauf lädt die in [dependencies.json](../windows/dependencies.json) genannten
Archive und Lizenztexte über HTTPS und prüft ihre SHA-256-Werte. Die
nächsten Läufe verwenden denselben Cache. `-Offline` verbietet Nachladen.
Bei einem Wechsel der Abhängigkeiten einen neuen Ordner mit `-Root` wählen.
Standardmäßig liegen Prüfbinaries in `build/windows/build`, das Programm
unter `build/windows/runtime-…` und das Setup unter `build/windows/setup`.
Die separate SHA-256-Liste beschreibt den Inhalt des Programmordners.
`-SkipTests` überspringt die CTest-Ziele.

Das Setup installiert für das aktuelle Konto. Der Startmenüeintrag öffnet
`%LOCALAPPDATA%\Programs\MuckeBaby\MuckeBabyLauncher.exe`. Direkt im
Versionsordner liegen die GUI `MuckeBaby.exe` und die
[Kommandozeile](cli.md) `mucke-baby.exe`. Die Konsole steuert die laufende
App über eine lokale, auf die Windows-Anmeldung begrenzte Named Pipe.
Das Setup verändert den Suchpfad nicht.

## Benutzung und Speicherorte

- Strg+K öffnet die Schnellauswahl. Strg+Alt+1 bis 5 starten belegte Sender.
  Strg+Plus und Strg+Minus verändern die Schriftgröße, Strg+0 setzt sie zurück.
  Beim ersten Start ist Black MIDI ausgewählt. Die App merkt sich die letzte
  Auswahl. Die native Titelleiste übernimmt die Farben des Themes. Bei
  aktiviertem Windows-Kontrastdesign haben die Systemfarben Vorrang.
  Alle sieben Themes teilen sich die Bedienung. Unter 780 logischen Pixeln
  gibt der mittlere Visualizer den Platz für Sender und Verlauf frei.
- Windows-Mediensteuerung, Infobereich und Sitzungssignale sind angebunden.
  Für die Visualizer verwendet WASAPI nur die Tonausgabe des App-Prozessbaums.
  Der Player benötigt dafür keinen Mikrofonzugriff.
- Sender, Einstellungen und Verlauf liegen unter `%LOCALAPPDATA%\MuckeBaby`.
  Der Austausch mit anderen Plattformen erfolgt über Bibliotheksexport und
  -import. Die lokalen Arbeitsdateien sind plattformspezifisch.
- „Verlauf löschen“ entfernt nach Bestätigung alle Einträge und die
  automatische Verlaufssicherung. Aufnahmen und Merkliste bleiben erhalten.
  Ist eine der beiden Verlaufsdateien gesperrt, die Sperre aufheben und
  das Löschen erneut versuchen.
- Aufnahmen sind anfangs ausgeschaltet. Nach Zustimmung landen sie unter
  `MuckeBaby\Aufnahmen` im persönlichen Musikordner. Bei weniger als 10 GiB
  freiem Platz stoppt die Aufnahme. Nach 24 Stunden beginnt die nächste
  Datei beim nächsten Titelwechsel. HLS bleibt ohne Mitschnitt.
  Deinstallation lässt Nutzerdaten und Aufnahmen bestehen.
- Daten, Aufnahmen und Exportziele benötigen lokale NTFS-Pfade. Umleitungen
  und mehrfach verlinkte Dateien werden zum Schutz vor Verwechslungen
  abgewiesen. FFprobe und FFmpeg laufen aus dem Programmpaket.
- Der optionale Zeitversatz hält höchstens fünf Minuten bzw. 32 MiB Audiodaten
  im Arbeitsspeicher. Geprüft sind MP3 mit konstanter Bitrate bei 16, 22,05,
  24, 32, 44,1 und 48 kHz sowie AAC-LC bei 32, 44,1 und 48 kHz.
  Andere Formate bleiben live. Die Freigabe setzt die beim Build geprüften
  libVLC-Bibliotheken und Plugins voraus.
- Apple-Kurzbefehle und die ShazamKit-Erkennung sind macOS-Funktionen.
  Importierte Erkennungsergebnisse bleiben erhalten. Die Windows-App
  verwendet dafür keinen zusätzlichen Onlinedienst.

## Updates

Der [Release-Build](../windows/packaging/README.md) verwendet denselben
öffentlichen Ed25519-Schlüssel wie Sparkle unter macOS. Als Adresse des Windows-Feeds
ist `https://danielmuellerir.github.io/mucke_baby/windows-x64.json` vorgesehen.
Wer eine ältere Version ohne Kanal installiert hat, muss das erste
konfigurierte Setup einmal von Hand ausführen.

Für einen eigenen Windows-Kanal beim Build `-FeedUrl`, `-FeedPublicKey`
und bei Bedarf `-DownloadHosts` angeben. Ohne Konfiguration bleibt der
Kanal aus. Bei aktivierter Suche prüft die App beim Start und alle
24 Stunden im laufenden Betrieb. Der manuelle Aufruf liegt im Hilfemenü. Der Dialog prüft die
Ed25519-Signatur des Feeds, Produkt, Plattform, Version, Downloadziel, Größe
und SHA-256. Erst nach Zustimmung lädt er das Setup. Die neue Version wird
beim nächsten regulären Start aktiviert. Über **Jetzt neu starten** kannst
du direkt wechseln, sobald Aufnahmen, Exporte, Vorschauen, zeitversetzte
Wiedergabe und offene Bearbeitungsdialoge abgeschlossen sind. Bei einem fehlgeschlagenen Start
bleibt eine zuvor bestätigte Version verfügbar. Der Windows-Kanal ist vom
macOS-Appcast unabhängig. Details zu [Setup und Feed](../windows/packaging/README.md)
sowie [Lizenzen](../THIRD-PARTY.md).

## Prüfungen

Der Standardbuild führt CTest aus. Für die folgenden zusätzlichen Tests
`$runtime` auf das ausgegebene Laufzeitverzeichnis setzen. Die Tests
verwenden temporäre Profile. Der Audiotest spielt synthetische Töne.

```powershell
.\windows\integration\tests\app-cli.ps1 -AppExe "$runtime\MuckeBaby.exe" -CliExe "$runtime\mucke-baby.exe"
python .\windows\integration\tests\radio_runtime.py --app "$runtime\MuckeBaby.exe" --ffmpeg ".\build\windows\deps\ffmpeg\bin\ffmpeg.exe" --hls --timeshift
python .\windows\integration\tests\recording_update.py --runtime "$runtime" --launcher .\build\windows\build\MuckeBabyLauncher.exe --ffmpeg ".\build\windows\deps\ffmpeg\bin\ffmpeg.exe"
.\windows\visual\capture.ps1 -Application "$runtime\MuckeBaby.exe" -Output C:\Pruefung\Bilder
```

Das FFmpeg aus dem Entwicklungsordner erzeugt die MP3-Testdaten. Der Player
verwendet für eigene Exporte die Werkzeuge aus dem getesteten Paket.
Die Aufnahmeprobe startet den Player mit einem lokalen ICY-Sender. Zwei
Kopien desselben Laufzeitpakets erhalten getrennte Versionsordner. Die
Probe kontrolliert den fortlaufenden Mitschnitt beim Vorbereiten der
zweiten Kopie und vergleicht die Audiodaten nach dem Neustart bytegenau.
Die Datenmigration zwischen verschiedenen Produktversionen bleibt eine
eigene Releaseprüfung.

Die [Audioprüfung](../windows/audio/tests/README.md), [Bild- und Bedienprüfung](../windows/visual/README.md)
und der [lokale HTTPS-Test](../windows/update/tests/README.md) beschreiben die
weiteren Voraussetzungen. `windows/tests/installed-app.ps1 -Setup <Datei>`
prüft auf einem eigenen Testkonto ohne bestehende Installation den ersten
Start mit reduziertem Suchpfad, Direktstart ohne Fenster, Versionsausgabe,
geladene Bibliotheken, öffentliche Sender,
Konsole und Deinstallation. Die Probe verändert vorübergehend Startmenü
und Installationsregistrierung dieses Kontos.
