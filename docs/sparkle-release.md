# Sparkle-Updates veröffentlichen

Mucke, Baby! bindet Sparkle 2.9.4 als gepinnte Binärdistribution ein (`build.sh`
lädt sie SHA-256-geprüft nach `.vendor/`, kein SwiftPM). Die App prüft den Feed
unter `https://danielmuellerir.github.io/mucke_baby/appcast.xml`, lädt das DMG
aus dem zugehörigen GitHub Release und installiert ausschließlich nach
Zustimmung des Nutzers.

Die erste Sparkle-fähige Version ist der einmalige Bootstrap: Vorgängerversionen
enthalten keinen Updater und können sie nicht selbst finden. Bestehende
Installationen müssen diese Version einmal manuell per DMG installieren; erst
danach greifen automatische Updates.

Zwei voneinander unabhängige Prüfungen bleiben Pflicht:

- Developer-ID-Signatur und Apple-Notarisierung für App und DMG.
- Sparkle-Ed25519-Signatur für das Update-Archiv sowie den Feed.

Der private Sparkle-Schlüssel gehört weder in Git noch in Logs oder Argumente.
Der projektspezifische Schlüssel liegt lokal im Login-Schlüsselbund des
Release-Rechners unter dem Sparkle-Account
`io.github.danielmuellerir.muckebaby`. Nur sein
öffentlicher Gegenpart steht als `SUPublicEDKey` in `Resources/Info.plist`.
Der [Windows-Kanal](../windows/packaging/README.md) derselben App nutzt
dieses Schlüsselpaar ebenfalls. Er signiert seine JSON-Datei lokal.
Ein Schlüsselwechsel betrifft beide Plattformen. Andere Projekte verwenden
eigene Schlüssel.

## Einmalige GitHub-Einrichtung (erledigt 2026-07-17)

1. Pages-Quelle des Repos auf **GitHub Actions** gestellt
   (`gh api -X POST repos/DanielMuellerIR/mucke_baby/pages -f build_type=workflow`).
2. Privater Schlüssel als Actions-Secret `SPARKLE_PRIVATE_KEY` hinterlegt
   (`generate_keys -x <datei>` → `gh secret set … < datei` → Datei mit `rm -P`
   entfernt; der Schlüssel stand nie in argv oder Logs).
3. Verschlüsseltes Schlüsselbackup am 2026-09-30 erstellt und zusätzlich
   gesichert. Die Wiederherstellung wurde ohne Klartextdatei geprüft: Eine
   Testsignatur mit dem restaurierten Schlüssel passt zum öffentlichen
   App-Schlüssel. Der Login-Schlüsselbund synct nicht über iCloud; gehen
   Schlüssel und Backup verloren, ist eine kontrollierte Schlüsselrotation
   über ein Developer-ID-signiertes DMG nötig.

## Ablauf pro Release

1. `AppInfo.version` in `Sources/Models.swift` erhöhen (einzige Versionsquelle;
   `build.sh` spiegelt sie in `CFBundleShortVersionString` UND `CFBundleVersion`
   — Sparkle vergleicht nur `CFBundleVersion`, sie muss monoton steigen) und
   `CHANGELOG.md` aktualisieren.
2. `bash wrappers/sign-and-release.sh` — signiert Sparkles Helfer
   (`Autoupdate`, `Updater.app`) und beide Frameworks von innen nach außen mit
   derselben Developer-ID wie die App, erzeugt das DMG, notarisiert und stapelt.
3. Nur nach ausdrücklicher Freigabe: `--publish` setzt das Tag, erstellt das
   GitHub Release und lädt genau ein DMG hoch. Existiert das Release zu diesem
   Tag bereits, bricht der Lauf ab: Veröffentlichte Dateien werden nicht
   ersetzt. Ein ausgetauschtes DMG hätte eine andere Länge und Ed25519-Signatur
   als die im schon veröffentlichten Feed genannten Werte, und Sparkle lehnt das
   Update ab. In dem Fall die Version erhöhen und neu veröffentlichen.
   Für ein gemeinsames Release auf macOS `./release.sh --publish --draft`
   ausführen. Der Befehl erzeugt den GitHub-Entwurf mit dem DMG. Auf Linux
   `./release.sh` ausführen, um das Archiv und `SHA256SUMS` lokal zu bauen.
   Beide geprüften Linux-Dateien zum Entwurf hinzufügen. Erst veröffentlichen,
   wenn alle vorgesehenen Plattformen vollständig sind. Bei einem bereits
   vorhandenen Entwurf den Quellstand
   des Tags und die hochgeladenen Dateien prüfen, fehlende Dateien ergänzen
   und den bestehenden Entwurf fertigstellen.
4. Für Windows die geprüften drei Dateien nach der [Paket-Anleitung](../windows/packaging/README.md)
   vor Veröffentlichung zum Release-Entwurf hinzufügen. Bei jedem stabilen
   Release wählt `.github/workflows/publish-appcast.yml` unabhängig die
   jeweils höchste veröffentlichte Version mit DMG und mit Windows-Setup.
   Der Workflow verifiziert das signierte Windows-Dateipaar und die EXE,
   erzeugt den Sparkle-Appcast mit dem gepinnten `generate_appcast` und dem
   vorhandenen Actions-Secret über stdin und stellt beide Kanäle gemeinsam
   auf Pages bereit. Ein unvollständiges neues Windows-Paket stoppt den Lauf.
5. Workflow und anschließend
   `https://danielmuellerir.github.io/mucke_baby/appcast.xml` prüfen. Im
   App-Menü **„Nach Updates suchen …"** muss eine ältere, signiert installierte
   und bereits Sparkle-fähige Testversion das neue Release finden, installieren
   und neu starten. Für den Bootstrap-Test: einen signierten Test-Build mit
   kleinerer `CFBundleVersion` und demselben Schlüssel verwenden — echte
   Vorgängerversionen ohne Sparkle taugen nicht als Testkandidat.

Der Workflow kann für ein bereits veröffentlichtes Tag manuell gestartet werden
(`workflow_dispatch`, Input `tag`). Das Tag bestätigt den Anlass des Laufs.
Auch bei einem älteren Tag wird die höchste stabile Version je Plattform gewählt.
Das ist der bewusste Ausnahmeweg, wenn das hochgeladene DMG unverändert bleibt
und allein der Feed fehlt oder veraltet ist — etwa weil der automatische Lauf
beim Veröffentlichen fehlgeschlagen ist. Er ersetzt nicht den Versions-Bump für
ein neues Artefakt.
Der Feed führt nur das aktuelle Vollupdate; Delta-Updates sind bewusst
deaktiviert (`--maximum-deltas 0`), bis der Pages-Workflow mehrere historische
Archive mit ihren jeweiligen Download-URLs verwaltet.

## Verifizierter Update-Lauf

Am 2026-09-30 wurde eine separate Testkopie aus dem Quellstand von v1.8.1
frisch gebaut, mit Developer ID signiert, notarisiert und mit Ticket versehen.
Sie fand v1.8.4 über den bestehenden signierten Feed, installierte das Update
nach Bestätigung und startete neu. Das Zielbinary war bytegleich mit dem
signierten Release-DMG; Signatur, angeheftetes Ticket und Gatekeeper wurden
nach der Installation erneut geprüft. Sender, Verlauf und Aufnahmen blieben
unverändert. Die für den Test geänderten Preferences wurden zurückgesetzt.

Vor weiteren Tests alte App und Nutzerdaten als Rückbauziel erhalten sowie
Preferences vor dem ersten Start sichern. Sparkles automatischer Neustart
öffnet die App über LaunchServices ohne Übernahme der expliziten
Test-Startumgebung. `CFFIXED_USER_HOME` ist deshalb kein verlässlicher Schutz
für diesen Ablauf und isoliert auch den Preferences-Daemon nicht zuverlässig.

Hinweis für Screenshot-/Testläufe: Mit gesetztem `MUCKE_SHOTS` startet der
Updater nicht (kein Netz-Check, kein Dialog in den Theme-Fotos) — siehe
`Sources/UpdaterController.swift`.

Für ein Windows-Update bei unverändertem macOS-Release kann der manuelle
Lauf den bestehenden Appcast auf Linux übernehmen. Dazu vorab Version,
Downloadziel, Länge und Sparkle-Signatur des DMG gegen den öffentlichen
App-Schlüssel prüfen. Den SHA-256-Wert der geprüften `appcast.xml` als
`appcast_sha256` angeben. Der Lauf bricht bei geänderten Bytes, einem
fehlenden Kanal oder einer abweichenden macOS-Version ab. Er übernimmt
den Appcast unverändert und prüft das Windows-Paket wie im automatischen
Lauf. Der Signierschritt für macOS entfällt.
