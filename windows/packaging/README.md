# Windows-Paket und Updates

Das Windows-Setup installiert für das aktuelle Konto. Es legt den dauerhaften
Starter unter `%LOCALAPPDATA%\Programs\MuckeBaby` und jedes Programmpaket unter
`versions\<Version>` ab. Der Eintrag im Startmenü startet den Starter. So kann
das Setup die nächste Version bereitstellen, während die App läuft und
aufzeichnet. Der Windows-Startprozess enthält keine Qt- oder VLC-Abhängigkeiten.

## Setup bauen

Die Skripte erwarten einen vollständigen Windows-x64-Build mit
`MuckeBaby.exe`, DLLs, Plugins, FFmpeg, FFprobe, Lizenzen und öffentlicher
Senderliste. Für das Setup wird Inno Setup ab 6.3 mit `ISCC.exe` verwendet.

```powershell
pwsh -NoProfile -File windows/packaging/build-installer.ps1 `
    -RuntimeDir C:\build\mucke-runtime `
    -LauncherExe C:\build\MuckeBabyLauncher.exe `
    -OutputDir C:\build\setup `
    -Iscc 'C:\Pfad\zu\ISCC.exe'
```

Der Build übernimmt die Produktversion aus `Sources/Models.swift`. Das Setup
hat einen eigenen Windows-Entfernungseintrag. Die Deinstallation löscht die
durch Setup installierten Dateien und den Installationszustand. Dazu
muss die App regulär beendet sein. Bibliothek, Verlauf, Aufnahmen
und fremde Dateien bleiben erhalten. Wiederholt das Setup einen abgebrochenen
Versuch, installiert es in einem frischen Ordner `versions\<Version>-retry-<n>`.
Vorhandene Ordner bleiben bei der Installation unangetastet. Der Starter
öffnet den im Zustand registrierten Ordner. Ein vorbereiteter, laufender
oder älterer Stand kann nicht erneut installiert werden. Das Setup ersetzt
den Starter atomar, wenn er frei ist. Bei laufender App schreibt der bisherige
Starter den Installationszustand selbst. Erkennt er einen neuen Ordnernamen
nicht, bleibt die bisherige Version unverändert. Neue Starter müssen den
bisherigen Installationszustand weiterhin lesen können.

Das Setup schaltet B erst nach vollständiger Installation für den nächsten
Start frei. Dann hält der Starter eine unter Windows vererbte Dateisperre,
bis die App beendet ist. Ein weiterer Aufruf aktiviert über die laufende App
das Hauptfenster. Eine neue Version wird aktiv, sobald sie den normalen
Appstart bestätigt. Wird ein Startversuch unterbrochen oder bleibt dessen
Bestätigung aus, bleibt die letzte bestätigte Version verfügbar. Für die
Rückmeldung sind 45 Sekunden vorgesehen. Eine weiterhin laufende App wird
auch nach Ablauf der Frist weder beendet noch durch eine zweite Version
ergänzt. Dann greift der Rückfall beim nächsten regulären Start. Direktstarts
der installierten App, etwa von der Taskleiste, verwenden ebenfalls den Starter.
Eine Versionsabfrage verbraucht keinen Teststart.
Gemeinsame Nutzerdaten werden nicht zurückgesetzt. Vor einem Release mit
neuem Datenformat muss dessen Verträglichkeit mit der Vorversion geprüft
werden.

## Feed bauen

Die App benötigt den absoluten HTTPS-Feed unter
`MUCKE_WINDOWS_FEED_URL` und den 32 Byte langen öffentlichen Ed25519-Schlüssel
als 64 Hexzeichen unter `MUCKE_WINDOWS_FEED_PUBLIC_KEY_HEX`. Wenn das
Paket oder eine seiner HTTPS-Weiterleitungen auf einem anderen Host liegt,
setzt `MUCKE_WINDOWS_DOWNLOAD_HOSTS` die exakten Hostnamen, durch Kommas
getrennt. Ohne diese Liste gilt der Host des Feeds. Ohne vollständige
Konfiguration bleibt die Suche aus.

Nach Fertigstellung des Setups und gegebenenfalls Authenticode-Signierung
erzeugt Python 3.11+ mit OpenSSL 3 die zwei Feed-Dateien in einem neuen lokalen
Verzeichnis. Das Schlüsselmaterial bleibt außerhalb des Repositorys.
Für Versuche kommt ein eigener kurzlebiger Testschlüssel zum Einsatz.

```sh
python3 windows/update/make-feed.py \
    --installer MuckeBaby-1.10.23-windows-x64.exe \
    --url https://downloads.example.org/windows/MuckeBaby-1.10.23-windows-x64.exe \
    --notes release-notes.txt --signing-key /geschuetzt/windows-ed25519.pem \
    --output windows-feed
```

Der Feed `windows-x64.json` und die binäre Signatur
`windows-x64.json.sig` gehören zusammen. Die Signatur umfasst die exakten
UTF-8-Bytes des Feeds. Die App akzeptiert Windows 11 x64, Kanal `stable`,
strikt neuere Versionen, erlaubte HTTPS-Hosts und die bestätigte
SHA-256-Prüfsumme der fertigen Installationsdatei. Sie lädt nach Zustimmung
herunter und prüft die gespeicherten Bytes vor dem Aufruf des Setups.
Die Update-Signatur ersetzt keinen Windows-Herausgebernachweis für den
Erstdownload. Einen späteren Schlüsselwechsel über eine mit dem früheren
Schlüssel abgesicherte Übergangsversion vorbereiten.

Der Dialog bietet die Installation zum nächsten regulären Appstart an.
Beim Beenden der App darf ein gestartetes Setup fertig arbeiten. Ein späterer
Updatecheck entfernt den zurückgelassenen Download, sobald der Setup-Prozess
beendet ist. Ein direkter Neustart aus dem Dialog setzt eine gemeinsame Sperrabfrage für
laufende Aufnahmen, Exporte und ungespeicherte Eingaben voraus.

## Prüfen

`tests/installstate_test.cpp` prüft das Zustandsmodell und
`../update/tests/updatefeed_test.cpp` die Feed-Verifikation mit flüchtig
generierten Ed25519-Schlüsseln. Beide kommen ohne Netzwerk aus. Für den
vollständigen Windows-Paketwechsel in einer x64-MSVC-Entwicklerkonsole
ausführen

```powershell
pwsh -NoProfile -File windows/packaging/tests/probe.ps1 `
    -LauncherExe C:\build\MuckeBabyLauncher.exe -Iscc 'C:\Pfad\zu\ISCC.exe'
```

Die Probe verwendet eine eigene Produktkennung und temporäre Daten.
Sie prüft die Installation von A, einen fehlgeschlagenen und erfolgreichen
Versuch mit B während einer simulierten Aufnahme mit gesperrter DLL,
Zweitstart, Wechsel nach B, Rückfall nach fehlerhaftem C und Deinstallation.
Sie prüft auch den Schutz aktiver und vorbereiteter Versionen, Downgrades
und fremde Dateien in einem unvollständigen Versionsordner. Für die Abnahme zusätzlich
den Dialog mit einem separat signierten HTTPS-Testfeed, einem echten
App-Profil mit Testsender und den finalen Setup-Build auf Windows prüfen.
