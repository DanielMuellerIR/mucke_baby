"""Lokale Prüfung der Release-Auswahl und der exakten signierten Bytes."""

import hashlib
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
from urllib.error import HTTPError, URLError

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import pages


REPO = "Example/mucke_baby"
APPCAST_URL = "https://example.github.io/mucke_baby/appcast.xml"
OPENSSL = os.environ.get("OPENSSL", "openssl")


def release(tag, *, mac=False, windows=False, draft=False, prerelease=False, assets=()):
    assets = list(assets)
    if mac:
        assets.append((f"Mucke-Baby-{tag[1:]}.dmg", 256))
    if windows:
        assets.extend([(pages.installer_name(tag), 100), (pages.FEED, 500), (pages.SIGNATURE, 64)])
    return {
        "tag_name": tag, "draft": draft, "prerelease": prerelease, "published_at": "2026-01-01",
        "assets": [{"name": name, "state": "uploaded", "size": size} for name, size in assets],
    }


def appcast(version):
    return (f'<rss xmlns:sparkle="http://www.andymatuschak.org/xml-namespaces/sparkle">'
            f'<channel><item><sparkle:version>{version}</sparkle:version></item></channel></rss>').encode()


class SelectReleases(unittest.TestCase):
    def test_numeric_platform_specific_selection_across_pages(self):
        mac = release("v1.10.19", mac=True)
        windows = release("v1.10.20", windows=True)
        old = release("v1.9.9", mac=True, windows=True)
        linux = release("v1.10.21", assets=[("mucke-linux.tar.gz", 600)])
        draft = release("v1.10.22", draft=True, mac=True, windows=True)
        preview = release("v1.10.23", prerelease=True, mac=True, windows=True)
        preview_tag = release("v1.10.24-alpha.1", mac=True, windows=True)
        records = [[old, linux, draft, preview], [windows, mac, preview_tag]]
        for trigger in (mac, windows, old, linux):
            with self.subTest(trigger=trigger["tag_name"]):
                self.assertEqual(pages.select_releases(records, trigger["tag_name"]), (mac, windows))
        for trigger in (draft, preview, preview_tag):
            with self.subTest(trigger=trigger["tag_name"]), self.assertRaises(ValueError):
                pages.select_releases(records, trigger["tag_name"])

    def test_initial_platform_only_release(self):
        mac = release("v1.10.19", mac=True)
        windows = release("v1.10.20", windows=True)
        linux = release("v1.10.21", assets=[("mucke-linux.tar.gz", 600)])
        for candidate, want in ((mac, (mac, None)), (windows, (None, windows)), (linux, (None, None))):
            with self.subTest(candidate=candidate["tag_name"]):
                self.assertEqual(pages.select_releases([[candidate]], candidate["tag_name"]), want)

    def test_partial_or_mislabeled_windows_release_fails_closed(self):
        old = release("v1.10.19", windows=True)
        for assets in ([(pages.FEED, 500)], [(pages.installer_name("v1.10.20"), 100)],
                       [(pages.installer_name("v1.10.21"), 100), (pages.FEED, 500), (pages.SIGNATURE, 64)]):
            with self.subTest(assets=assets), self.assertRaisesRegex(ValueError, "vollständig"):
                incomplete = release("v1.10.20", assets=assets)
                pages.select_releases([[old, incomplete]], "v1.10.19")
        incomplete = release("v1.10.18", assets=[(pages.SIGNATURE, 64)])
        with self.assertRaisesRegex(ValueError, "vollständig"):
            pages.select_releases([[old, incomplete]], "v1.10.18")
        self.assertEqual(pages.select_releases([[old, incomplete]], "v1.10.19"), (None, old))

    def test_mac_multiple_disk_images_fail_closed(self):
        duplicate = release("v1.10.19", mac=True, assets=[("other.dmg", 42)])
        with self.assertRaisesRegex(ValueError, "Genau ein"):
            pages.select_releases([[duplicate]], "v1.10.19")


class ValidateFeed(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.work = Path(work.name)
        self.key = self.work / "key.pem"
        subprocess.run([OPENSSL, "genpkey", "-algorithm", "ED25519", "-out", str(self.key)], check=True)
        key_der = subprocess.check_output([OPENSSL, "pkey", "-in", str(self.key), "-pubout", "-outform", "DER"])
        self.public_key = key_der[-32:]
        self.tag = "v1.10.19"
        self.installer = pages.installer_name(self.tag)
        self.setup = b"fixture Setup"
        self.manifest = {
            "schema": 1, "product": "mucke-baby", "channel": "stable", "architecture": "x64",
            "version": self.tag[1:], "minimumWindowsBuild": 22000,
            "url": f"https://github.com/{REPO.lower()}/releases/download/{self.tag}/{self.installer}",
            "size": len(self.setup), "sha256": hashlib.sha256(self.setup).hexdigest(), "notes": "Größere Schrift",
        }

    def sign(self, **fields):
        data = (json.dumps(self.manifest | fields, ensure_ascii=False) + "\n").encode("utf-8")
        manifest_path = self.work / "test-feed"
        manifest_path.write_bytes(data)
        signature = subprocess.check_output(
            [OPENSSL, "pkeyutl", "-sign", "-rawin", "-inkey", str(self.key), "-in", str(manifest_path)],
        )
        return data, signature

    def validate(self, data, signature):
        return pages.windows_manifest(data, signature, self.public_key, OPENSSL, REPO, self.work)

    def test_exact_signature_and_manifest_policy(self):
        data, signature = self.sign()
        self.assertEqual(self.validate(data, signature), self.manifest)
        with self.assertRaisesRegex(ValueError, "Ed25519-Signatur"):
            self.validate(data + b" ", signature)
        with self.assertRaises(ValueError):
            self.validate(data, signature.hex().encode())
        for fields in ({"architecture": "arm64"}, {"schema": True}, {"channel": "preview"},
                       {"version": "1.010.19"}, {"minimumWindowsBuild": 21999}, {"sha256": "INVALID"},
                       {"url": self.manifest["url"] + "?source=other"},
                       {"url": self.manifest["url"].replace("/v1.10.19/", "/v1.10.18/")}):
            with self.subTest(fields=fields), self.assertRaises(ValueError):
                self.validate(*self.sign(**fields))

    def test_pages_receives_only_exact_pair_after_installer_check(self):
        data, signature = self.sign()
        site = self.work / "site"
        site.mkdir()
        selected = release(self.tag, windows=True)

        def fake_download(command, **kwargs):
            if command[0] == OPENSSL:
                return real_run(command, **kwargs)
            directory = Path(command[command.index("--dir") + 1])
            (directory / self.installer).write_bytes(setup)
            (directory / pages.FEED).write_bytes(data)
            (directory / pages.SIGNATURE).write_bytes(signature)

        real_run = subprocess.run
        with patch.object(pages.subprocess, "run", side_effect=fake_download):
            for setup, error in ((self.setup[:-1], "Größe"), (b"X" + self.setup[1:], "SHA-256")):
                with self.subTest(error=error), self.assertRaisesRegex(ValueError, error):
                    pages.stage_windows(selected, self.public_key, OPENSSL, REPO, site)
                self.assertEqual(list(site.iterdir()), [])
            setup = self.setup
            pages.stage_windows(selected, self.public_key, OPENSSL, REPO, site)
        self.assertEqual({path.name: path.read_bytes() for path in site.iterdir()},
                         {pages.FEED: data, pages.SIGNATURE: signature})

    def test_deployed_feeds_block_downgrades_and_partial_delivery(self):
        data, signature = self.sign()
        current = release(self.tag, mac=True, windows=True)
        older = release("v1.10.18", mac=True, windows=True)

        def check(mac, windows, response):
            with patch.object(pages, "existing_file", side_effect=response):
                pages.check_deployed(APPCAST_URL, mac, windows, self.public_key, OPENSSL, REPO, self.work)

        check(current, current, [appcast(self.tag[1:]), data, signature])
        check(None, current, [None, None, None])
        for mac in (older, None):
            with self.assertRaisesRegex(ValueError, "macOS.*zurücksetzen"):
                check(mac, current, [appcast(self.tag[1:])])
        for windows in (older, None):
            with self.assertRaisesRegex(ValueError, "Windows.*zurücksetzen"):
                check(current, windows, [appcast(self.tag[1:]), data, signature])
        with self.assertRaisesRegex(ValueError, "nur einen Teil"):
            check(current, current, [appcast(self.tag[1:]), data, None])

    def test_keep_only_exact_current_appcast(self):
        mac = release("v1.10.19", mac=True)
        windows = release(self.tag, windows=True)
        xml = appcast("1.10.19")
        digest = hashlib.sha256(xml).hexdigest()
        destination = self.work / pages.APPCAST
        for data, latest, win in ((None, mac, windows), (xml + b" ", mac, windows),
                                  (xml, release("v1.10.20", mac=True), windows), (xml, None, windows), (xml, mac, None)):
            with self.subTest(data=data, latest=latest, win=win), self.assertRaises(ValueError):
                pages.keep_appcast(self.work, data, digest, latest, win)
            self.assertFalse(destination.exists())
        pages.keep_appcast(self.work, xml, digest, mac, windows)
        self.assertEqual(destination.read_bytes(), xml)

    def test_only_http_404_is_no_existing_feed(self):
        def http_error(request, **_):
            raise HTTPError(request.full_url, status, "fixture", None, None)

        with patch.object(pages, "urlopen", side_effect=http_error):
            status = 404
            self.assertIsNone(pages.existing_file(APPCAST_URL, 256))
            status = 503
            with self.assertRaises(HTTPError):
                pages.existing_file(APPCAST_URL, 256)
        with patch.object(pages, "urlopen", side_effect=URLError("fixture")), self.assertRaises(URLError):
            pages.existing_file(APPCAST_URL, 256)


if __name__ == "__main__":
    unittest.main()
