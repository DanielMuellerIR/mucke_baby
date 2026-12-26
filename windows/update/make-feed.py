#!/usr/bin/env python3
"""Erzeugt einen signierten Windows-Feed aus dem fertigen Setup. Kein Upload."""

import argparse
import base64
import plistlib
import hashlib
import json
import re
import subprocess
import tempfile
from pathlib import Path
from urllib.parse import urlsplit


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--installer", required=True, type=Path)
    parser.add_argument("--url", required=True)
    parser.add_argument("--notes", required=True, type=Path)
    signer = parser.add_mutually_exclusive_group(required=True)
    signer.add_argument("--signing-key", type=Path, help="Ed25519-PEM für lokale Testfeeds")
    signer.add_argument("--sparkle", type=Path, help="Sparkles sign_update auf dem Release-Mac")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--openssl", default="openssl")
    args = parser.parse_args()

    model = Path(__file__).resolve().parents[2] / "Sources" / "Models.swift"
    versions = re.findall(r'static let version = "([0-9]+\.[0-9]+\.[0-9]+)"', model.read_text(encoding="utf-8"))
    if len(versions) != 1:
        parser.error("AppInfo.version fehlt oder ist mehrdeutig.")
    version = versions[0]
    if args.installer.name != f"MuckeBaby-{version}-windows-x64.exe":
        parser.error("Der Setup-Dateiname muss Version und Architektur des Produktbuilds tragen.")
    url = urlsplit(args.url)
    if (url.scheme != "https" or not url.hostname or "@" in url.netloc or "#" in args.url
            or url.port not in (None, 443) or not url.path.startswith("/")
            or any(character.isspace() for character in args.url)):
        parser.error("URL muss eine HTTPS-Paketadresse ohne Zugangsdaten oder Fragment sein.")

    notes = args.notes.read_text(encoding="utf-8")
    if len(notes.encode("utf-16-le")) // 2 > 32768:
        parser.error("Versionshinweise sind zu lang.")
    with args.installer.open("rb") as installer:
        size = args.installer.stat().st_size
        if not 0 < size <= 1024**3:
            parser.error("Setup muss zwischen 1 Byte und 1 GiB groß sein.")
        digest = hashlib.file_digest(installer, "sha256").hexdigest()
    feed = {
        "schema": 1,
        "product": "mucke-baby",
        "channel": "stable",
        "version": version,
        "architecture": "x64",
        "minimumWindowsBuild": 22000,
        "url": args.url,
        "size": size,
        "sha256": digest,
        "notes": notes,
    }
    encoded = (json.dumps(feed, ensure_ascii=False, indent=2) + "\n").encode("utf-8")
    if len(encoded) > 128 * 1024:
        parser.error("UTF-8-Feed überschreitet 128 KiB.")

    target = args.output.resolve()
    if target.exists():
        parser.error("Für den neuen Feed ein freies Ausgabeverzeichnis angeben.")
    prefix = bytes.fromhex("302a300506032b6570032100")
    if args.sparkle:
        expected = f"https://github.com/DanielMuellerIR/mucke_baby/releases/download/v{version}/{args.installer.name}"
        if args.url != expected:
            parser.error("Produktivsignaturen sind auf das zugehörige GitHub-Release beschränkt.")
        plist = plistlib.loads((model.parents[1] / "Resources/Info.plist").read_bytes())
        public_key = prefix + base64.b64decode(plist["SUPublicEDKey"], validate=True)
    else:
        public_key = subprocess.check_output(
            [args.openssl, "pkey", "-in", str(args.signing_key), "-pubout", "-outform", "DER"]
        )
    if not public_key.startswith(prefix) or len(public_key) != len(prefix) + 32:
        parser.error("Der Windows-Feed benötigt einen Ed25519-Schlüssel.")

    with tempfile.TemporaryDirectory(prefix="mucke-feed-", dir=target.parent) as temp:
        staging = Path(temp) / "feed"
        staging.mkdir()
        payload = staging / "windows-x64.json"
        signature = staging / "windows-x64.json.sig"
        payload.write_bytes(encoded)
        if args.sparkle:
            signed = subprocess.check_output(
                [str(args.sparkle), "--account", "io.github.danielmuellerir.muckebaby", "-p", str(payload)]
            )
            signature.write_bytes(base64.b64decode(signed.strip(), validate=True))
        else:
            subprocess.run(
                [args.openssl, "pkeyutl", "-sign", "-rawin", "-inkey", str(args.signing_key),
                 "-in", str(payload), "-out", str(signature)], check=True,
            )
        if signature.stat().st_size != 64 or payload.read_bytes() != encoded:
            parser.error("Signatur oder signierter Inhalt hat ein unerwartetes Format.")
        # Unabhängig vom Signierwerkzeug mit dem in der App erwarteten Schlüssel prüfen.
        keyfile = Path(temp) / "public.der"
        keyfile.write_bytes(public_key)
        subprocess.run(
            [args.openssl, "pkeyutl", "-verify", "-rawin", "-pubin", "-keyform", "DER",
             "-inkey", str(keyfile), "-in", str(payload), "-sigfile", str(signature)], check=True,
        )
        staging.rename(target)
    print(f"Öffentlicher Prüfschlüssel (hex): {public_key[len(prefix):].hex()}")


if __name__ == "__main__":
    main()
