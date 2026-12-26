#!/usr/bin/env python3
"""Bereitet ein GitHub-Pages-Artefakt für die stabilen Updatekanäle vor."""

import argparse
import base64
import hashlib
import json
import plistlib
import re
import subprocess
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path
from urllib.error import HTTPError
from urllib.parse import urlsplit
from urllib.request import Request, urlopen
from uuid import uuid4


FEED = "windows-x64.json"
SIGNATURE = f"{FEED}.sig"
APPCAST = "appcast.xml"
MAX_FEED = 128 * 1024
MAX_INSTALLER = 1024**3
SEMVER = re.compile(r"(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)")
SPARKLE_VERSION = "{http://www.andymatuschak.org/xml-namespaces/sparkle}version"
ED25519_SPKI = bytes.fromhex("302a300506032b6570032100")
INFO_PLIST = Path(__file__).resolve().parents[2] / "Resources" / "Info.plist"


def version(value):
    if not isinstance(value, str) or not SEMVER.fullmatch(value):
        raise ValueError(f"Ungültige stabile Version: {value!r}.")
    return tuple(map(int, value.split(".")))


def installer_name(tag):
    return f"MuckeBaby-{tag[1:]}-windows-x64.exe"


def windows_assets(release):
    tag = release["tag_name"]
    expected = {installer_name(tag): MAX_INSTALLER, FEED: MAX_FEED, SIGNATURE: 64}
    found = [asset for asset in release["assets"] if asset["name"].lower() in (FEED, SIGNATURE)
             or re.fullmatch(r"muckebaby-.*-windows-.*\.exe", asset["name"], re.IGNORECASE)]
    if not found:
        return False
    if (len(found) != len(expected) or {asset["name"] for asset in found} != expected.keys()
            or any(asset["state"] != "uploaded" or not 0 < asset["size"] <= expected[asset["name"]]
                   for asset in found)
            or next(asset["size"] for asset in found if asset["name"] == SIGNATURE) != 64):
        raise ValueError(f"{tag}: Windows-Setup, Feed und binäre Signatur müssen vollständig vorliegen.")
    return True


def dmg_name(release):
    dmgs = [asset for asset in release["assets"] if asset["name"].endswith(".dmg")]
    if not dmgs:
        return ""
    if len(dmgs) != 1 or dmgs[0]["state"] != "uploaded" or dmgs[0]["size"] <= 0:
        raise ValueError(f"{release['tag_name']}: Genau ein vollständig hochgeladenes DMG wird erwartet.")
    name = dmgs[0]["name"]
    if name != Path(name).name or any(character in name for character in "\r\n\\"):
        raise ValueError(f"{release['tag_name']}: Ungültiger DMG-Dateiname.")
    return name


def select_releases(pages, trigger):
    stable = {
        release["tag_name"]: release for page in pages for release in page
        if not release["draft"] and not release["prerelease"] and release["published_at"]
        and release["tag_name"].startswith("v") and SEMVER.fullmatch(release["tag_name"][1:])
    }
    if trigger not in stable:
        raise ValueError(f"{trigger}: Ein veröffentlichtes stabiles Tag vMAJOR.MINOR.PATCH wird erwartet.")
    # Auch ein manuell gewähltes oder verspätet gemeldetes Release muss für
    # jeden durch seine Assets angekündigten Kanal vollständig sein.
    windows_assets(stable[trigger])
    dmg_name(stable[trigger])
    releases = sorted(stable.values(), key=lambda release: version(release["tag_name"][1:]), reverse=True)
    mac = next((release for release in releases if dmg_name(release)), None)
    windows = next((release for release in releases if windows_assets(release)), None)
    return mac, windows


def unique_fields(pairs):
    fields = dict(pairs)
    if len(fields) != len(pairs):
        raise ValueError("Der Windows-Feed enthält doppelte JSON-Schlüssel.")
    return fields


def windows_manifest(payload, signature, public_key, openssl, repository, directory):
    if not 0 < len(payload) <= MAX_FEED or len(signature) != 64:
        raise ValueError("Ungültige Länge des Windows-Feeds oder seiner binären Signatur.")
    if len(public_key) != 32:
        raise ValueError("SUPublicEDKey muss genau 32 Ed25519-Schlüsselbytes enthalten.")

    with tempfile.TemporaryDirectory(dir=directory) as work:
        work = Path(work)
        (work / "key.der").write_bytes(ED25519_SPKI + public_key)
        (work / FEED).write_bytes(payload)
        (work / SIGNATURE).write_bytes(signature)
        try:
            subprocess.run(
                [openssl, "pkeyutl", "-verify", "-rawin", "-pubin", "-keyform", "DER", "-inkey", "key.der",
                 "-in", FEED, "-sigfile", SIGNATURE],
                cwd=work, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
            )
        except subprocess.CalledProcessError as error:
            raise ValueError("Die Ed25519-Signatur des Windows-Feeds konnte nicht verifiziert werden.") from error

    feed = json.loads(payload.decode("utf-8"), object_pairs_hook=unique_fields)
    identity = {"schema": 1, "product": "mucke-baby", "channel": "stable", "architecture": "x64"}
    required = identity.keys() | {"version", "minimumWindowsBuild", "url", "size", "sha256", "notes"}
    if (not isinstance(feed, dict) or feed.keys() != required or type(feed["schema"]) is not int
            or any(feed[field] != expected for field, expected in identity.items())):
        raise ValueError("Ungültige Identität des Windows-Feeds.")

    tag = f"v{feed['version']}"
    if max(version(feed["version"])) > 65535:
        raise ValueError(f"{tag}: Höchstens 65535 pro Versionskomponente werden unterstützt.")
    if (type(feed["size"]) is not int or not 0 < feed["size"] <= MAX_INSTALLER
            or type(feed["minimumWindowsBuild"]) is not int or not 22000 <= feed["minimumWindowsBuild"] <= 999999
            or not isinstance(feed["notes"], str) or len(feed["notes"].encode("utf-16-le")) // 2 > 32768
            or not isinstance(feed["sha256"], str) or not re.fullmatch(r"[0-9a-fA-F]{64}", feed["sha256"])):
        raise ValueError(f"{tag}: Ungültige Paketmetadaten im Windows-Feed.")
    url = feed["url"]
    prefix, _, asset = url.partition("/releases/download/") if isinstance(url, str) else ("", "", "")
    if prefix.lower() != f"https://github.com/{repository.lower()}" or asset != f"{tag}/{installer_name(tag)}":
        raise ValueError(f"{tag}: Die Setup-URL muss auf die passende Datei im GitHub Release zeigen.")
    return feed


def bounded_read(stream, limit):
    data = stream.read(limit + 1)
    if len(data) > limit:
        raise ValueError("Updatefeed überschreitet das Größenlimit.")
    return data


def existing_file(url, limit):
    # Eine neue Abfrage mit eigener URL umgeht zwischengespeicherte Pages-Antworten.
    request = Request(f"{url}?check={uuid4().hex}", headers={"Cache-Control": "no-cache"})
    try:
        with urlopen(request, timeout=30) as response:
            if response.geturl() != request.full_url:
                raise ValueError(f"Unerwartete Weiterleitung für {url}.")
            return bounded_read(response, limit)
    except HTTPError as error:
        with error:
            if error.code == 404 and error.url == request.full_url:
                return None
        raise


def appcast_versions(payload):
    root = ET.fromstring(payload)
    items = root.findall("./channel/item")
    if root.tag != "rss" or not items:
        raise ValueError("Der Sparkle-Appcast enthält keine Version.")
    versions = set()
    for item in items:
        enclosure = item.find("enclosure")
        legacy_version = enclosure.get(SPARKLE_VERSION) if enclosure is not None else None
        versions.add(version(item.findtext(SPARKLE_VERSION) or legacy_version))
    return versions


def ensure_forward(release, deployed, platform):
    if deployed is not None and (not release or version(release["tag_name"][1:]) < deployed):
        raise ValueError(f"{platform}: Auswahl würde den bereits veröffentlichten Feed zurücksetzen oder entfernen.")


def check_deployed(appcast_url, mac, windows, public_key, openssl, repository, directory):
    url = urlsplit(appcast_url)
    if url.scheme != "https" or not url.netloc or not url.path.endswith(f"/{APPCAST}") or url.query or url.fragment:
        raise ValueError("SUFeedURL muss die HTTPS-Adresse des Sparkle-Appcasts enthalten.")
    pages_url = appcast_url.rsplit("/", 1)[0]
    appcast = existing_file(appcast_url, 2 * 1024 * 1024)
    if appcast is not None:
        ensure_forward(mac, max(appcast_versions(appcast)), "macOS")
    payload = existing_file(f"{pages_url}/{FEED}", MAX_FEED)
    signature = existing_file(f"{pages_url}/{SIGNATURE}", 64)
    if (payload is None) != (signature is None):
        raise ValueError("GitHub Pages liefert nur einen Teil des bisherigen Windows-Feeds.")
    if payload is not None:
        feed = windows_manifest(payload, signature, public_key, openssl, repository, directory)
        ensure_forward(windows, version(feed["version"]), "Windows")
    return appcast


def keep_appcast(site, appcast, digest, mac, windows):
    # Nur die bereits geprüften Bytes übernehmen. Kein zweiter Abruf zwischen
    # Versionsprüfung und Veröffentlichung, kein privater Schlüssel auf Linux.
    if not mac or not windows or not appcast or hashlib.sha256(appcast).hexdigest() != digest.lower():
        raise ValueError("Für die Übernahme fehlen ein Release oder die bestätigten Appcast-Bytes.")
    if appcast_versions(appcast) != {version(mac["tag_name"][1:])}:
        raise ValueError("Der Appcast entspricht nicht dem neuesten macOS-Release.")
    (site / APPCAST).write_bytes(appcast)


def verify_windows_files(work, tag, public_key, openssl, repository):
    version(tag.removeprefix("v"))
    installer = installer_name(tag)
    with (work / FEED).open("rb") as payload_file, (work / SIGNATURE).open("rb") as signature_file:
        payload = bounded_read(payload_file, MAX_FEED)
        signature = bounded_read(signature_file, 64)
    feed = windows_manifest(payload, signature, public_key, openssl, repository, work)
    if feed["version"] != tag[1:] or (work / installer).stat().st_size != feed["size"]:
        raise ValueError(f"{tag}: Version oder Größe des Windows-Setups stimmt nicht mit dem Feed überein.")
    with (work / installer).open("rb") as stream:
        if hashlib.file_digest(stream, "sha256").hexdigest() != feed["sha256"].lower():
            raise ValueError(f"{tag}: SHA-256 des Windows-Setups stimmt nicht mit dem Feed überein.")
    return payload, signature


def stage_windows(release, public_key, openssl, repository, site):
    tag = release["tag_name"]
    installer = installer_name(tag)
    with tempfile.TemporaryDirectory() as work:
        work = Path(work)
        subprocess.run(
            ["gh", "release", "download", tag, "--repo", repository, "--dir", str(work),
             "--pattern", FEED, "--pattern", SIGNATURE, "--pattern", installer], check=True,
        )
        payload, signature = verify_windows_files(work, tag, public_key, openssl, repository)
        (site / FEED).write_bytes(payload)
        (site / SIGNATURE).write_bytes(signature)


def stage_mac(release, repository, update):
    tag = release["tag_name"]
    name = dmg_name(release)
    update.mkdir()
    subprocess.run(
        ["gh", "release", "download", tag, "--repo", repository, "--pattern", "*.dmg", "--dir", str(update)],
        check=True,
    )
    if list(update.glob("*.dmg")) != [update / name]:
        raise ValueError(f"{tag}: Die heruntergeladenen DMGs stimmen nicht mit dem Release überein.")
    (update / name).with_suffix(".md").write_text(release["body"] or "", encoding="utf-8")


def prepare(args):
    pages = json.loads(subprocess.check_output(
        ["gh", "api", "--paginate", "--slurp", f"repos/{args.repository}/releases?per_page=100"],
    ))
    mac, windows = select_releases(pages, args.trigger)
    with INFO_PLIST.open("rb") as stream:
        info = plistlib.load(stream)
    public_key = base64.b64decode(info["SUPublicEDKey"], validate=True)
    with tempfile.TemporaryDirectory() as work:
        deployed = check_deployed(info["SUFeedURL"], mac, windows, public_key, args.openssl, args.repository, work)
    args.site.mkdir()
    if args.appcast_sha256:
        keep_appcast(args.site, deployed, args.appcast_sha256, mac, windows)
    if windows:
        stage_windows(windows, public_key, args.openssl, args.repository, args.site)
    if mac and not args.appcast_sha256:
        stage_mac(mac, args.repository, args.update)
    print(f"mac_tag={mac['tag_name'] if mac else ''}")
    print(f"windows_tag={windows['tag_name'] if windows else ''}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    prepare_parser = commands.add_parser("prepare")
    prepare_parser.add_argument("--repository", required=True)
    prepare_parser.add_argument("--trigger", required=True)
    prepare_parser.add_argument("--site", type=Path, required=True)
    prepare_parser.add_argument("--update", type=Path, required=True)
    prepare_parser.add_argument("--openssl", required=True)
    prepare_parser.add_argument("--appcast-sha256", default="")
    verify_parser = commands.add_parser("verify-appcast")
    verify_parser.add_argument("--path", type=Path, required=True)
    verify_parser.add_argument("--tag", required=True)
    windows_parser = commands.add_parser("verify-windows")
    windows_parser.add_argument("--path", type=Path, required=True)
    windows_parser.add_argument("--tag", required=True)
    windows_parser.add_argument("--repository", required=True)
    windows_parser.add_argument("--openssl", default="openssl")
    args = parser.parse_args()
    try:
        if args.command == "prepare":
            prepare(args)
        elif args.command == "verify-windows":
            info = plistlib.loads(INFO_PLIST.read_bytes())
            key = base64.b64decode(info["SUPublicEDKey"], validate=True)
            verify_windows_files(args.path, args.tag, key, args.openssl, args.repository)
        else:
            if appcast_versions(args.path.read_bytes()) != {version(args.tag.removeprefix("v"))}:
                raise ValueError(f"Appcast-Version stimmt nicht mit {args.tag} überein.")
    except (ValueError, KeyError, OSError, subprocess.CalledProcessError, ET.ParseError) as error:
        parser.exit(1, f"FEHLER: {error}\n")


if __name__ == "__main__":
    main()
