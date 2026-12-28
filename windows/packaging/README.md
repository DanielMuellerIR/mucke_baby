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
oder älterer Stand kann nicht erneut installiert werden. Das Setup registriert
das neue Paket und ersetzt den freien Starter atomar unter derselben Sperre.
Bei laufender App wartet ein Helfer auf das Ende des Starters und ersetzt ihn
unter der Sperre, sofern sein Paket noch aktuell ist.
Neue Starter müssen den bisherigen Installationszustand weiterhin lesen können.

Das Setup schaltet B erst nach vollständiger Installation für den nächsten
Start frei. Dann hält der Starter eine unter Windows vererbte Dateisperre,
bis die App beendet ist. Ein weiterer Aufruf ohne Befehl aktiviert das
Hauptfenster des angegebenen Profils. Steuerbefehle liefern die Antwort
und den Exitcode der laufenden App zurück. Eine neue Version wird aktiv, sobald sie den normalen
Appstart bestätigt. Wird ein Startversuch unterbrochen oder bleibt dessen
Bestätigung aus, bleibt die letzte bestätigte Version verfügbar. Für die
Rückmeldung sind 45 Sekunden vorgesehen. Eine weiterhin laufende App wird
auch nach Ablauf der Frist weder beendet noch durch eine zweite Version
ergänzt. Dann greift der Rückfall beim nächsten regulären Start. Direktstarts
der installierten App, etwa von der Taskleiste, verwenden ebenfalls den Starter.
Fehlt beim ersten Start noch eine bestätigte Version, bleibt das einzige
Paket für einen erneuten Versuch verfügbar. Nach einem fehlgeschlagenen
Erststart darf dasselbe Setup außerdem ein Ersatzpaket in einem neuen Ordner
installieren. Eine Versionsabfrage oder
ungültige Startparameter verbrauchen keinen Teststart.
Gemeinsame Nutzerdaten werden nicht zurückgesetzt. Vor einem Release mit
neuem Datenformat muss dessen Verträglichkeit mit der Vorversion geprüft
werden.

Sobald der Starter die bestätigte Version gespeichert hat, räumt er ältere
Paketordner auf, deren Dateien das jeweilige Setup mit Prüfsummen erfasst hat.
Er prüft die Inhalte und hält die Dateien während der Prüfung exklusiv geöffnet.
Belegte Pakete werden bei einem späteren regulären Start erneut geprüft.
Vorbereitete und im Teststart befindliche Versionen bleiben verfügbar. Pakete
ohne Inventar sowie Ordner mit zusätzlichen oder geänderten Dateien oder mit
Verknüpfungen bleiben zur manuellen Prüfung liegen. Dieselbe Inventarprüfung
gilt bei der Deinstallation. Sie sperrt Starts und Starterwechsel und wartet
auf laufende Starterhelfer, bevor sie Pakete entfernt.

## Windows-Release erstellen

Die drei eigenen Programme und das Setup verwenden Authenticode. Für lokale
Builds kann ein kostenloses selbstsigniertes Zertifikat verwendet werden.
Windows vertraut diesem Herausgeber nicht automatisch und kann den Start
warnend unterbrechen oder blockieren. Auf den Zielrechnern wird kein
Stammzertifikat installiert. Der unabhängige Schutz für Updates ist die
Ed25519-Signatur des Feeds.

1. Einmalig auf dem Windows-Buildrechner ein Zertifikat im persönlichen
   Speicher des Computers anlegen. Dafür ist eine administrative PowerShell
   nötig. Den angezeigten öffentlichen Fingerabdruck für Folgebuilds verwenden.
   Der private Schlüssel bleibt auf dem Rechner.

   ```powershell
   $cert = New-SelfSignedCertificate -Subject 'CN=Mucke Baby Open Source' `
       -FriendlyName 'Mucke Baby Windows Authenticode' -Type CodeSigningCert `
       -CertStoreLocation Cert:\LocalMachine\My -KeyAlgorithm RSA -KeyLength 3072 `
       -HashAlgorithm SHA256 -KeyExportPolicy NonExportable -NotAfter (Get-Date).AddYears(5)
   $cert.Thumbprint
   ```

2. Auf einem Mac mit GNU Make und den Kommandozeilenwerkzeugen
   `./windows/packaging/build-audio.sh` ausführen. Das Skript prüft den
   FFmpeg-Quellstand und LLVM-MinGW vor dem Entpacken. Den Inhalt von
   `build/windows-audio` nach `build/windows/audio` auf dem Windows-Rechner
   übertragen (bei eigenem `-Root` nach `<Root>\audio`). Der Release-Build
   vergleicht alle Programm- und Lizenzdateien mit [audio.json](audio.json).
   Bei einem Wechsel von FFmpeg oder der Toolchain beide Programme neu
   prüfen und die Hashes zusammen mit dem Rezept aktualisieren.

   In einer x64-Entwicklerkonsole von Visual Studio 2022 mit Berechtigung
   zur Weitergabe der C++-Laufzeit aus dem geprüften Quellstand bauen.
   Das Windows SDK
   liefert SignTool. Der Release-Build übernimmt die Basisadresse und den
   öffentlichen Schlüssel aus `Resources/Info.plist`. Die Tests müssen bestehen.
   Das Setup liegt anschließend unter `build/windows/setup`. Die letzte Zeile
   nennt seinen SHA-256-Wert. Bei einem Fehler keine teilweise signierten
   Dateien weiterverwenden.

   ```powershell
   .\release-windows.ps1 -Iscc 'C:\Pfad\zu\ISCC.exe' -CertificateThumbprint $cert.Thumbprint
   ```

3. Das Setup auf den Release-Mac übertragen. Dort aus demselben Quellstand
   mit Python 3.11+, OpenSSL 3 und dem von `build.sh` geprüften Sparkle 2.9.4
   das lokale Paket erstellen. Den SHA-256-Wert vom Buildrechner übergeben.

   ```sh
   ./release-windows.sh "$setup" "$sha256" "$notes"
   ```

   `sign_update` signiert die JSON-Bytes über den [Sparkle-Schlüssel im
   Schlüsselbund](../../docs/sparkle-release.md). Der private Schlüssel muss
   dafür weder exportiert noch nach Windows übertragen werden. Das Skript
   prüft die Signatur mit dem öffentlichen Schlüssel der App und legt die
   drei Dateien in `build/windows-release/v<VERSION>` ab. Vor der Weitergabe
   das Verzeichnis auf dem Windows-Buildrechner mit
   `build\windows\build\updatefeed_test.exe --release <Verzeichnis>` prüfen.
   Dafür müssen die Qt-DLLs im Suchpfad liegen.

4. Vor der öffentlichen Freigabe den ersten Start ohne Entwicklungsumgebung,
   die öffentliche Senderliste, Lizenztexte und korrespondierenden Quellen
   prüfen. Im Downloadhinweis auf die Selbstsignatur hinweisen. Erst nach
   Freigabe `./release-windows.sh --upload-draft` für einen vorhandenen,
   zum lokalen Commit passenden GitHub-Entwurf mit Tag `v<VERSION>` verwenden.
   Der Befehl überprüft das Paket erneut, überschreibt keine Assets und
   veröffentlicht den Entwurf nicht. Zum selben Entwurf die unveränderten
   Quellarchive von Qt Base und Qt Translations in der Paketversion,
   den FFmpeg-Quellstand aus dem Buildskript sowie das VLC-Quellpaket
   mit den passenden Plugin-Abhängigkeiten und Baurezepten hochladen.
   SHA-256-Werte aller Dateien im Entwurf mit den lokalen Dateien abgleichen.
   Bei einem Teilfehler die Dateien im
   Entwurf einzeln abgleichen und nur fehlende Assets ergänzen.

5. Nach Veröffentlichung des vollständigen Entwurfs stellt der
   [Pages-Workflow](../../.github/workflows/publish-appcast.yml) beide Feeds
   gemeinsam bereit. Ein reines Windows-Release behält die höchste stabile
   DMG-Version im macOS-Feed. Die EXE muss einschließlich aller Umleitungen
   über die im Release-Build erlaubten GitHub-Hosts erreichbar sein.
   Die automatische Suche mit einer älteren konfigurierten Installation
   sowie den Wechsel während einer Aufnahme prüfen.

## Eigener Testfeed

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
Updatecheck entfernt abgebrochene Downloads und zurückgelassene Pakete,
sobald der zugehörige App- oder Setup-Prozess beendet ist. **Jetzt neu starten** prüft laufende Aufnahmen, Exporte,
Vorschauen, zeitversetzte Wiedergabe und offene modale Dialoge. Der Helfer
wartet auf das Ende von App und Starter und öffnet dasselbe Datenprofil.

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
Zweitstart, Startertausch bei zwei laufenden Versionen, Rückfall nach
fehlerhaftem C und Deinstallation. Ein absichtlich fehlgeschlagener
Signierversuch prüft, dass ein erneuter Build möglich bleibt.
Sie prüft auch den Schutz aktiver und vorbereiteter Versionen, Downgrades
und fremde Dateien in einem unvollständigen Versionsordner. Bei der automatischen
Bereinigung prüft sie einen erneuten Versuch nach einer Dateisperre sowie den
Schutz von Altinstallationen ohne Inventar, geänderten Dateien und Inventaren,
zusätzlichen Dateien, Hardlinks und Junctions. Für die Abnahme zusätzlich
den Dialog mit einem separat signierten HTTPS-Testfeed, einem echten
App-Profil mit Testsender und den finalen Setup-Build auf Windows prüfen.
