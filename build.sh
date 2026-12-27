#!/usr/bin/env bash
# Baut "Mucke, Baby!.app" aus den Swift-Quellen — ohne Xcode-Projekt, nur swiftc.
# Audio-Engine: VLCKit (libVLC) -> spielt ALLE Codecs (mp3/aac/ogg/opus/flac…).
# Das VLCKit-Framework wird einmalig heruntergeladen (nach .vendor/, gitignored)
# und ins .app-Bundle kopiert.
set -euo pipefail
cd "$(dirname "$0")"
if [[ "$(uname -s)" == Linux ]]; then
    exec bash ./build-linux.sh "$@"
fi

# Bundle heisst "Mucke, Baby!" (Anzeigename); Binary/Prozessname "MuckeBaby"
# (sichtbar z.B. im Aktivitaetsmonitor). Bundle-ID bleibt aus Kontinuitaet de.danielmuller.macradio.
EXE="MuckeBaby"
BUNDLE="Mucke, Baby!"
BUILD="build"
APPDIR="$BUILD/$BUNDLE.app"
MODULE_CACHE="$BUILD/module-cache"   # projektlokal: funktioniert auch in Sandbox/Agent-Umgebungen
SDK="$(xcrun --show-sdk-path)"
TARGET="arm64-apple-macos14.2"   # CoreAudio Process-Tap (AudioTap) braucht 14.2+

# --- VLCKit beschaffen (einmalig) ---------------------------------------
VENDOR=".vendor"
XCFW="$VENDOR/VLCKit.xcframework"
FWDIR="$XCFW/macos-arm64_x86_64"          # -F zeigt hierauf (enthaelt VLCKit.framework)
VLCKIT_URL="https://download.videolan.org/pub/cocoapods/prod/VLCKit-3.7.3-319ed2c0-79128878.tar.xz"
# Bekannter guter SHA-256 des Artefakts (per `shasum -a 256` ermittelt). Wird vor dem
# Entpacken/Linken/Signieren geprueft: Das Framework laeuft in-process mit allen App-
# Rechten (Audio-Capture, Dateisystem, Netz) und wird im Release mit der Developer-ID
# signiert — ein manipulierter Mirror/MITM wuerde sonst fremden Code mitgeliefert.
# Bei einem bewussten VLCKit-Upgrade URL UND Hash gemeinsam aktualisieren.
VLCKIT_SHA256="019afdae4e2e2d0f3ac325fac8f7ba0af25dca70b9d157df7d60db88e0be8e5d"

if [ ! -d "$FWDIR/VLCKit.framework" ] || [ ! -f "$VENDOR/VLCKit-COPYING.txt" ]; then
  echo "Lade VLCKit (einmalig, ~84 MB) …"
  mkdir -p "$VENDOR"
  ( cd "$VENDOR"
    curl -L --fail -o vlckit.tar.xz "$VLCKIT_URL"
    echo "$VLCKIT_SHA256  vlckit.tar.xz" | shasum -a 256 -c - \
      || { echo "VLCKit-Pruefsumme falsch — Abbruch!" >&2; rm -f vlckit.tar.xz; exit 1; }
    tar -xJf vlckit.tar.xz
    cp "VLCKit - binary package/COPYING.txt" VLCKit-COPYING.txt
    if [ ! -d "VLCKit.xcframework/macos-arm64_x86_64/VLCKit.framework" ]; then
      mv "VLCKit - binary package/VLCKit.xcframework" ./VLCKit.xcframework
    fi
    rm -rf "VLCKit - binary package" vlckit.tar.xz )
fi

# --- Sparkle beschaffen (einmalig, Selbst-Update) ----------------------
# Offizielle Binaerdistribution des Sparkle-Projekts, exakt gepinnt und wie
# VLCKit vor dem Entpacken gegen einen festen SHA-256 geprueft: Der Updater
# laeuft spaeter mit Schreibrechten im Installationspfad — manipulierter
# Updater-Code waere der schlimmste Fall. Bei einem bewussten Upgrade URL
# UND Hash gemeinsam aktualisieren (Release-Seite des Sparkle-Projekts).
SPARKLE_VERSION="2.9.4"
SPARKLE_DIR="$VENDOR/Sparkle-$SPARKLE_VERSION"
SPARKLE_URL="https://github.com/sparkle-project/Sparkle/releases/download/$SPARKLE_VERSION/Sparkle-$SPARKLE_VERSION.tar.xz"
SPARKLE_SHA256="ce89daf967db1e1893ed3ebd67575ed82d3902563e3191ca92aaec9164fbdef9"

if [ ! -d "$SPARKLE_DIR/Sparkle.framework" ] || [ ! -f "$SPARKLE_DIR/LICENSE" ]; then
  echo "Lade Sparkle $SPARKLE_VERSION (einmalig, ~7 MB) …"
  mkdir -p "$SPARKLE_DIR"
  ( cd "$VENDOR"
    curl -L --fail -o sparkle.tar.xz "$SPARKLE_URL"
    echo "$SPARKLE_SHA256  sparkle.tar.xz" | shasum -a 256 -c - \
      || { echo "Sparkle-Pruefsumme falsch — Abbruch!" >&2; rm -f sparkle.tar.xz; exit 1; }
    tar -xJf sparkle.tar.xz -C "Sparkle-$SPARKLE_VERSION"
    rm -f sparkle.tar.xz )
fi

# --- Bundle-Geruest -----------------------------------------------------
rm -rf "$BUILD"/*.app          # alte Bundles (auch frueheres MacRadio.app) weg
mkdir -p "$APPDIR/Contents/MacOS" "$APPDIR/Contents/Resources" "$APPDIR/Contents/Frameworks" "$MODULE_CACHE"

# AppIntents benötigt Compiler-Konstanten und extrahierte Bundle-Metadaten.
xcrun --find appintentsmetadataprocessor >/dev/null
TOOLCHAIN="$(xcrun --find swiftc)"
TOOLCHAIN="${TOOLCHAIN%/usr/bin/swiftc}"
python3 - "$TOOLCHAIN" "$BUILD" <<'PYMETA'
import json,sys
from pathlib import Path
root,build=map(Path,sys.argv[1:])
protocols=json.loads((root/'usr/share/swift/SwiftConstantValues/AppIntents.json').read_text())
if isinstance(protocols,dict): protocols=protocols['constValueProtocols']
(build/'intent-protocols.json').write_text(json.dumps(protocols))
PYMETA

echo "Kompiliere …"
swiftc -O -whole-module-optimization -parse-as-library -strict-concurrency=complete \
  -module-name MuckeBaby \
  -Xfrontend -const-gather-protocols-file -Xfrontend "$BUILD/intent-protocols.json" \
  -emit-const-values-path "$BUILD/MuckeBaby.swiftconstvalues" \
  -file-prefix-map "$PWD"=. \
  -target "$TARGET" -sdk "$SDK" \
  -module-cache-path "$MODULE_CACHE" \
  -I Sources/AudioTapPCM \
  -F "$FWDIR" -framework VLCKit \
  -F "$SPARKLE_DIR" -framework Sparkle \
  -framework SwiftUI -framework AppKit -framework CoreAudio \
  -Xlinker -rpath -Xlinker @executable_path/../Frameworks \
  Sources/*.swift \
  -o "$APPDIR/Contents/MacOS/$EXE"

swiftc -O -strict-concurrency=complete -file-prefix-map "$PWD"=. \
  -target "$TARGET" -sdk "$SDK" -module-cache-path "$MODULE_CACHE" \
  Sources/CLIProtocol.swift CLI/main.swift -o "$APPDIR/Contents/MacOS/mucke-baby"

python3 - "$BUILD" <<'PYMETA'
from pathlib import Path
import sys
build=Path(sys.argv[1])
(build/'intent-sources.list').write_text(''.join(str(p.resolve())+'\n' for p in sorted(Path('Sources').glob('*.swift'))))
(build/'intent-values.list').write_text(str((build/'MuckeBaby.swiftconstvalues').resolve())+'\n')
PYMETA
xcrun appintentsmetadataprocessor --module-name MuckeBaby \
  --toolchain-dir "$TOOLCHAIN" --sdk-root "$SDK" \
  --xcode-version "$(xcodebuild -version | awk '/Build version/ {print $3}')" \
  --platform-family macOS --deployment-target 14.2 --target-triple "$TARGET" \
  --source-file-list "$BUILD/intent-sources.list" --swift-const-vals-list "$BUILD/intent-values.list" \
  --output "$APPDIR/Contents/Resources"
test -s "$APPDIR/Contents/Resources/Metadata.appintents/extract.actionsdata"

cp Resources/Info.plist "$APPDIR/Contents/Info.plist"
mkdir -p "$APPDIR/Contents/Resources/Licenses"
install -m 0644 LICENSE "$APPDIR/Contents/Resources/Licenses/LICENSE"
cmp LICENSE "$APPDIR/Contents/Resources/Licenses/LICENSE"
cp "$VENDOR/VLCKit-COPYING.txt" "$APPDIR/Contents/Resources/Licenses/VLCKit.txt"
cp "$SPARKLE_DIR/LICENSE" "$APPDIR/Contents/Resources/Licenses/Sparkle.txt"
cp THIRD-PARTY.md "$APPDIR/Contents/Resources/Licenses/THIRD-PARTY.md"

# Versionsnummer aus Models.swift (AppInfo.version = einzige Quelle) in die
# Bundle-Info.plist spiegeln, damit Finder/„Über"-Dialog dieselbe Version zeigen.
# CFBundleVersion ebenfalls: Sparkle vergleicht Updates NUR ueber dieses Feld,
# es muss deshalb mit jeder Release-Version monoton steigen.
VERSION=$(grep -Eo 'static let version = "[0-9]+\.[0-9]+\.[0-9]+"' Sources/Models.swift | grep -Eo '[0-9]+\.[0-9]+\.[0-9]+')
if [ -n "$VERSION" ]; then
  /usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString $VERSION" \
    "$APPDIR/Contents/Info.plist" >/dev/null 2>&1
  /usr/libexec/PlistBuddy -c "Set :CFBundleVersion $VERSION" \
    "$APPDIR/Contents/Info.plist" >/dev/null 2>&1
fi

# App-Icon (Squircle, speaker-cone). Default s123; tauschbar via Resources/AppIcon.icns.
if [ -f Resources/AppIcon.icns ]; then
  cp Resources/AppIcon.icns "$APPDIR/Contents/Resources/AppIcon.icns"
fi

# Kuratierte Genre-Listen ins Bundle.
if [ -d Resources/genre-lists ]; then
  cp -R Resources/genre-lists "$APPDIR/Contents/Resources/"
fi

# Theme-Texturen (Theme-System) ins Bundle — falls vorhanden.
# Loader: Theme.image() sucht in Contents/Resources/themes/<id>/<datei>.png.
if [ -d Resources/themes ]; then
  cp -R Resources/themes "$APPDIR/Contents/Resources/"
fi

# Persoenliche Seed-Liste verwenden, falls vorhanden — sonst generisches Beispiel.
if [ -f Resources/seed-stations.json ]; then
  cp Resources/seed-stations.json "$APPDIR/Contents/Resources/seed-stations.json"
elif [ -f Resources/seed-stations.example.json ]; then
  cp Resources/seed-stations.example.json "$APPDIR/Contents/Resources/seed-stations.json"
fi

# Lokalisierungen ins Bundle (de = Entwicklungssprache, en = Englisch). SwiftUI lokalisiert
# String-Literale automatisch ueber Localizable.strings; InfoPlist.strings lokalisiert die
# Berechtigungstexte (z.B. NSAudioCaptureUsageDescription).
for lang in de en; do
  if [ -d "Resources/$lang.lproj" ]; then
    mkdir -p "$APPDIR/Contents/Resources/$lang.lproj"
    cp Resources/"$lang".lproj/*.strings "$APPDIR/Contents/Resources/$lang.lproj/"
  fi
done

# VLCKit-Framework ins Bundle (Install-Name nutzt @loader_path/../Frameworks).
echo "Bündle VLCKit …"
cp -R "$FWDIR/VLCKit.framework" "$APPDIR/Contents/Frameworks/"

# Sparkle-Framework ins Bundle. ditto erhaelt die Versions/-Symlink-Struktur
# (cp -R wuerde reichen, ditto ist die kanonische Framework-Kopie).
echo "Bündle Sparkle …"
ditto "$SPARKLE_DIR/Sparkle.framework" "$APPDIR/Contents/Frameworks/Sparkle.framework"

# Signieren inside-out (erst Framework, dann App). Wenn ein Developer-ID-Zertifikat da ist,
# damit + Hardened Runtime signieren: dann bleibt die einmal erteilte Audio-Aufnahme-Erlaubnis
# (TCC) ueber REBUILDS erhalten — TCC schluesselt auf Team-ID + Bundle-ID, nicht auf den bei
# jedem ad-hoc-Build wechselnden cdhash (sonst fragt macOS staendig neu). Kein --timestamp
# (braucht Netz, fuer lokale Builds unnoetig; die Release-Signatur in wrappers/ stempelt). Sonst
# ad-hoc-Fallback. VLCKit wird mit derselben Identitaet signiert (Library-Validation).
# Signier-Identitaet ueberschreibbar (CI/anderer Account); Team-ID = Default-Fallback.
DEVID="${CODESIGN_IDENTITY:-Developer ID Application: Daniel Mueller (${APPLE_TEAM_ID:-9QSWKSR4NQ})}"
# Kein `|| true`: ein echter Signier-Fehler soll den Build abbrechen (sonst meldet er
# „Fertig", liefert aber unter Hardened Runtime eine nicht startfaehige App). stdout
# bleibt unterdrueckt (codesign ist gespraechig), stderr + Exit-Code laufen via set -e.
# Sparkle bringt eigene innere Binaries mit (Autoupdate, Updater.app). Sie muessen
# dieselbe Identitaet wie die App tragen und VON INNEN NACH AUSSEN signiert werden
# (kein --deep: verschachtelte Ziele haben eigene Regeln).
# Die XPC-Services (Downloader/Installer) stecken nur in der Binaerdistribution
# und brauchen eigene Signaturen (Notarisierung lehnt sonst ab). Downloader.xpc
# ist gesandboxt -> Entitlements erhalten (--preserve-metadata).
SPARKLE_FW="$APPDIR/Contents/Frameworks/Sparkle.framework"
if security find-identity -v -p codesigning 2>/dev/null | grep -q "$DEVID"; then
  codesign --force --options runtime --preserve-metadata=entitlements --sign "$DEVID" "$SPARKLE_FW/Versions/B/XPCServices/Downloader.xpc" >/dev/null
  codesign --force --options runtime --sign "$DEVID" "$SPARKLE_FW/Versions/B/XPCServices/Installer.xpc" >/dev/null
  codesign --force --options runtime --sign "$DEVID" "$SPARKLE_FW/Versions/B/Autoupdate" >/dev/null
  codesign --force --options runtime --sign "$DEVID" "$SPARKLE_FW/Versions/B/Updater.app" >/dev/null
  codesign --force --options runtime --sign "$DEVID" "$SPARKLE_FW" >/dev/null
  codesign --force --options runtime --sign "$DEVID" "$APPDIR/Contents/Frameworks/VLCKit.framework" >/dev/null
  codesign --force --options runtime --sign "$DEVID" "$APPDIR/Contents/MacOS/mucke-baby" >/dev/null
  codesign --force --options runtime --sign "$DEVID" "$APPDIR" >/dev/null
else
  codesign --force --preserve-metadata=entitlements --sign - "$SPARKLE_FW/Versions/B/XPCServices/Downloader.xpc" >/dev/null
  codesign --force --sign - "$SPARKLE_FW/Versions/B/XPCServices/Installer.xpc" >/dev/null
  codesign --force --sign - "$SPARKLE_FW/Versions/B/Autoupdate" >/dev/null
  codesign --force --sign - "$SPARKLE_FW/Versions/B/Updater.app" >/dev/null
  codesign --force --sign - "$SPARKLE_FW" >/dev/null
  codesign --force --sign - "$APPDIR/Contents/Frameworks/VLCKit.framework" >/dev/null
  codesign --force --sign - "$APPDIR/Contents/MacOS/mucke-baby" >/dev/null
  codesign --force --sign - "$APPDIR" >/dev/null
fi

echo "Fertig: $APPDIR"
