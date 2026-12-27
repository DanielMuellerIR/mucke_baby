# Fremdbestandteile und Lizenzen

Der eigene Swift- und C++-Quellcode von Mucke, Baby! steht
unter der [MIT-Lizenz](LICENSE). Für Fremdbestandteile gelten deren eigene
Lizenztexte. Je nach Betriebssystem kommen unterschiedliche Bibliotheken zum Einsatz. Die Liste beschreibt den Quellstand und die zugehörigen Paketierungsskripte. Bei einem veröffentlichten Paket gelten die Angaben und Lizenzdateien der ausgelieferten Version. Relative Links beziehen sich auf den Quellbaum.

## macOS: VLCKit / libVLC

- Dynamisch eingebundenes **VLCKit 3.7.3**, LGPL-2.1-or-later. Das Framework liegt
  im App-Bundle unter `Contents/Frameworks/` und bleibt austauschbar.
- `build.sh` lädt das gepinnte Archiv von VideoLAN und prüft dessen SHA-256.
  Es liefert den vollständigen Lizenztext aus dem Archiv unter
  `Contents/Resources/Licenses/VLCKit.txt` mit.
- [VLCKit-Quellcode](https://code.videolan.org/videolan/VLCKit) und
  [VLC-Quellcode](https://code.videolan.org/videolan/vlc).
  Bei eigenen Framework-Builds müssen auch die Lizenzen der eingebundenen
  Codec-Plugins berücksichtigt werden.

## macOS: Sparkle

- Dynamisch eingebundenes **Sparkle 2.9.4**, MIT mit weiteren permissiven
  Hinweisen einzelner Bestandteile.
- `build.sh` lädt die offizielle, SHA-256-geprüfte Binärdistribution. Deren
  vollständige Lizenzdatei liegt in der App unter
  `Contents/Resources/Licenses/Sparkle.txt`.
- [Sparkle-Quellcode und Lizenz](https://github.com/sparkle-project/Sparkle).

## Linux: Systembibliotheken und Exportwerkzeug

Das Linux-Archiv enthält keine Kopien von Qt, libVLC, VLC-Plugins, libpulse oder
FFmpeg. Die App verwendet dynamische Bibliotheken und das FFmpeg-Programm aus
Distributionspaketen. Diese Bestandteile bleiben unabhängig austauschbar.

| Bestandteil | Lizenz und Bezug |
| --- | --- |
| Qt 6 Core, Gui, Widgets, Network, DBus | Die verwendeten Module sind unter LGPL-3.0 verfügbar; Qt bietet außerdem GPL- und kommerzielle Lizenzen. [Lizenzübersicht](https://doc.qt.io/qt-6/licensing.html), [Qt-Base-Quellcode](https://code.qt.io/cgit/qt/qtbase.git/). |
| libVLC 3 | LGPL-2.1-or-later. [Quellcode](https://code.videolan.org/videolan/vlc). Die Plugins haben zusätzliche, vom jeweiligen Distributionspaket dokumentierte Lizenzen. |
| libpulse | LGPL-2.1-or-later. [PulseAudio-Quellcode](https://gitlab.freedesktop.org/pulseaudio/pulseaudio). |
| nlohmann/json | MIT; als Header beim Kompilieren eingebunden. [Quellcode](https://github.com/nlohmann/json). Der vollständige [Lizenztext](linux/packaging/nlohmann-json-LICENSE.MIT) liegt auch im Archiv und in der Benutzerinstallation. |
| FFmpeg | Separates Programm für lokale Exporte. Je nach Distributionsbuild gelten LGPL- oder GPL-Bedingungen. [Quellcode und Lizenzübersicht](https://ffmpeg.org/legal.html). |

Qt Test wird nur für Regressionstests verwendet und nicht in das ausgelieferte
Programm eingebunden. Für eigene Distributionspakete gelten zusätzlich die
Lizenz- und Quellcodepflichten der darin tatsächlich mitgelieferten Komponenten.

## Windows 11 x64

Das Installationspaket enthält die folgenden Fremdkomponenten.
[Bezugsadressen und SHA-256-Werte](windows/dependencies.json) sowie die
[Laufzeitdateien](windows/packaging/runtime.ps1) sind im Build festgelegt.
Die Lizenztexte liegen im Unterordner `licenses` jeder Version.

- Qt 6.12.1 Core, Gui, Widgets, Network und Plugins werden als austauschbare
  DLLs verwendet. [Qt Base](https://code.qt.io/cgit/qt/qtbase.git/?h=v6.12.1)
  und [Übersetzungen](https://code.qt.io/cgit/qt/qttranslations.git/?h=v6.12.1)
  stehen unter anderem unter der LGPL-3.0 zur Verfügung.
  Der Ordner `licenses` enthält die CycloneDX-Komponentenlisten des Qt-Builds
  mit Hinweisen zu Drittbibliotheken. Die DLLs können durch kompatible eigene
  Versionen ersetzt werden.
- [libVLC 3.0.24](https://download.videolan.org/pub/videolan/vlc/3.0.24/)
  und libvlccore bleiben dynamisch austauschbar. Das VideoLAN-Paket enthält
  auch Plugins mit eigenen Lizenzbedingungen, darunter GPL-Komponenten.
  [Quellarchiv und Signaturen](https://download.videolan.org/pub/videolan/vlc/3.0.24/).
  Das Setup enthält auch die Autorenliste und Danksagungen von VideoLAN.
- FFmpeg und FFprobe laufen als eigenständige Programme unter LGPL-2.1
  oder später. Das [Buildskript](windows/packaging/build-audio.sh) baut
  [FFmpeg](https://github.com/FFmpeg/FFmpeg/commit/aa9f7a5289e6f597d472ac07999080a699975ce7)
  ohne externe Codec-Bibliotheken und ohne Netzwerkzugriff für diese Werkzeuge.
  Die Optionen stehen in `licenses/FFmpeg-buildconf.txt`. Für den Windows-Build
  nutzt das Skript die LLVM-MinGW-Toolchain vom 2026-12-15. `licenses/LLVM-MinGW.txt`
  und die mitgelieferten `COPYING.*.txt` enthalten die dazugehörigen Lizenzhinweise,
  darunter die für die MinGW-w64-Laufzeit. Das abweichende
  FFmpeg-Archiv in `dependencies.json` dient lokalen Entwicklungsbuilds und
  der Erzeugung von Testdateien.
- [libsodium 1.0.23](https://github.com/jedisct1/libsodium/tree/1.0.23-RELEASE)
  wird für die Ed25519-Prüfung statisch eingebunden (ISC).
  [nlohmann/json 3.12.0](https://github.com/nlohmann/json/tree/v3.12.0)
  wird als Header eingebunden (MIT).
- Die unveränderten x64-Laufzeitdateien aus Microsoft.VC143.CRT gehören
  zu [Visual Studio 2022](https://learn.microsoft.com/en-us/visualstudio/releases/2022/redistribution).
  Für sie gelten die [gesonderten Bedingungen](windows/packaging/VC-Runtime-de.txt).
  DirectX-Systemcompiler werden nicht mitgeliefert.
- [Inno Setup](https://jrsoftware.org/isinfo.php) ab 6.3 erzeugt das
  Installationsprogramm. Die [Paketierungsanleitung](windows/packaging/README.md)
  nennt die Voraussetzungen für einen eigenen Build.

Die [Windows-Releases](https://github.com/DanielMuellerIR/mucke_baby/releases)
enthalten die zugehörigen Quellarchive von Qt Base, den Qt-Übersetzungen,
VLC einschließlich Plugin-Abhängigkeiten und FFmpeg. Im jeweiligen Git-Tag
liegen die Buildskripte für App und Installation. Im Verzeichnis
`versions/<Version>` der Installation können kompatible eigene Bibliotheken
eingesetzt und Änderungen daran untersucht werden. Die Lizenz der Anwendung
schränkt die Rechte aus den jeweiligen Komponentenlizenzen nicht ein.

## Schriften und Bilder

macOS verwendet seine Systemschriften. Linux verwendet unter anderem DejaVu
und die Desktop-Standardschrift. Diese Systemschriften werden nicht mitgeliefert.
Windows verwendet lokale Systemschriften.
Für das Fanzine-Theme unter Linux und Windows sind unveränderte Regular- und Bold-Dateien von
**Zilla Slab** eingebettet, Copyright 2017 The Mozilla Foundation, unter der
**SIL Open Font License 1.1**. [Quelle, Commit und Prüfsummen](linux/resources/fonts/README.md)
sowie der [vollständige Lizenztext](linux/resources/fonts/OFL.txt) liegen im Repo.
Das Linux-Archiv enthält zusätzlich `ZillaSlab-OFL.txt`, das Windows-Paket `licenses/OFL.txt`.

**Geist** und **Geist Mono** 1.10.0 von Vercel sind im aktuellen Quellstand
für Linux und Windows unter der SIL Open Font License 1.1 eingebettet. [Herkunft, Version und Prüfsummen](linux/resources/fonts/geist/SOURCE.json)
und der [Lizenztext](linux/resources/fonts/geist/OFL.txt) liegen im Quellbaum.
Beide Pakete liefern den Lizenztext als `Geist-OFL.txt` mit.

App-Icon und Theme-Texturen wurden lokal mit mflux und Z-Image-Turbo erzeugt.
Das [Modell Z-Image-Turbo](https://huggingface.co/Tongyi-MAI/Z-Image-Turbo)
steht laut Modellkarte unter Apache-2.0. Diese Modelllizenz ist keine gesonderte
Lizenzzuweisung für generierte Bilder. Das Projekt enthält keine Modellgewichte.
Fehlende Hintergrundtexturen können durch die Darstellung im Code ersetzt werden.

## Sender, Katalog und externe Dienste

Die generische Startliste steht in `Resources/seed-stations.example.json`.
Eine optionale persönliche lokale Startliste ist gitignored und wird nicht
veröffentlicht. Linux und Windows binden ausschließlich die generische Liste ein.
Die Genre-Listen enthalten handkuratierte Streamadressen und Anzeigenamen.
Streams und Musikinhalte bleiben Sache ihrer jeweiligen Rechteinhaber.

Die Katalogsuche nutzt [radio-browser.info](https://www.radio-browser.info)
zur Laufzeit mit einem versionsbezogenen User-Agent. Die
[API-Dokumentation](https://docs.radio-browser.info/) beschreibt die Nutzung;
ein Katalogdatenbestand wird nicht mitgeliefert.

Musiklinks öffnen Apple Music beziehungsweise Spotify. Songtextabfragen nutzen
nach einer ausdrücklichen Aktion lyrics.ovh. Die macOS-Erkennung nutzt Apple ShazamKit. Es werden keine SDKs dieser Musik- oder Songtextdienste
unter Linux oder Windows mitgeliefert.

Aufnahme ist standardmäßig aus. Die App erteilt keine Rechte an fremden Streams
oder exportierter Musik.

## Herkunft des eigenen Codes

Die Idee wurde vom Linux-Mint-Applet Radio++ angeregt. Es wurden weder Code noch
Assets von Radio++ übernommen. macOS verwendet eine eigene SwiftUI-Oberfläche;
Linux und Windows teilen sich eine eigene C++-/Qt-Widgets-Oberfläche.
