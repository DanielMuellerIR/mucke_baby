#!/usr/bin/env python3
"""Windows-Updatedialog mit lokalem TLS, kurzlebigen Schlüsseln und einem Markerprogramm prüfen."""

import argparse
import ctypes
from ctypes import wintypes
import hashlib
import http.server
import json
import os
import re
import shutil
import socket
import ssl
import subprocess
import tempfile
import threading
import uuid
from pathlib import Path


HOST = "127.0.0.1"
BASE = f"https://{HOST}"
FEED = "/windows-x64.json"
SIGNATURE = FEED + ".sig"
PACKAGE = "/setup.exe"
DOWNLOAD = "/file/setup.exe"
CA_EXTENSIONS = """[req]
distinguished_name = names
[names]
[v3_ca]
basicConstraints = critical,CA:TRUE,pathlen:0
keyUsage = critical,keyCertSign,cRLSign
subjectKeyIdentifier = hash
"""
LEAF_EXTENSIONS = """[req]
distinguished_name = names
[names]
[v3_leaf]
basicConstraints = critical,CA:FALSE
keyUsage = critical,digitalSignature,keyEncipherment
extendedKeyUsage = serverAuth
subjectAltName = IP:127.0.0.1
subjectKeyIdentifier = hash
authorityKeyIdentifier = keyid,issuer
"""


class LoopbackServer(http.server.ThreadingHTTPServer):
    allow_reuse_address = os.name != "nt"

    def server_bind(self):
        if hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
            self.socket.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
        super().server_bind()


def openssl(executable, directory, *arguments):
    result = subprocess.run(
        [executable, *arguments], cwd=directory, capture_output=True, timeout=30
    )
    if result.returncode:
        raise RuntimeError(f"OpenSSL {arguments[0]} fehlgeschlagen: {result.stderr.decode(errors='replace')}")
    return result.stdout


def credentials(executable, directory):
    (directory / "ca.cnf").write_text(CA_EXTENSIONS, encoding="ascii")
    (directory / "server.cnf").write_text(LEAF_EXTENSIONS, encoding="ascii")
    openssl(executable, directory, "req", "-new", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
            "-config", "ca.cnf", "-extensions", "v3_ca", "-subj", "/CN=Mucke update fixture root",
            "-keyout", "ca.pem.key", "-out", "ca.pem")
    openssl(executable, directory, "req", "-new", "-newkey", "rsa:2048", "-nodes", "-config", "server.cnf",
            "-subj", "/CN=127.0.0.1", "-keyout", "server.pem.key", "-out", "server.csr")
    openssl(executable, directory, "x509", "-req", "-in", "server.csr", "-days", "1", "-CA", "ca.pem",
            "-CAkey", "ca.pem.key", "-CAcreateserial", "-extfile", "server.cnf", "-extensions", "v3_leaf",
            "-out", "server.pem")
    openssl(executable, directory, "genpkey", "-algorithm", "ED25519", "-out", "feed.pem.key")
    der = openssl(executable, directory, "pkey", "-in", "feed.pem.key", "-pubout", "-outform", "DER")
    prefix = bytes.fromhex("302a300506032b6570032100")
    if len(der) != len(prefix) + 32 or not der.startswith(prefix):
        raise RuntimeError("Öffentlicher Ed25519-Testschlüssel konnte nicht gelesen werden.")
    return der[len(prefix):].hex()


def product_version():
    swift = Path(__file__).resolve().parents[3] / "Sources" / "Models.swift"
    versions = re.findall(r'static let version = "([0-9]+\.[0-9]+\.[0-9]+)"', swift.read_text(encoding="utf-8"))
    if len(versions) != 1:
        raise RuntimeError("AppInfo.version fehlt oder ist mehrdeutig.")
    current = versions[0]
    major, minor, patch = (int(value) for value in current.split("."))
    if patch >= 65535:
        raise RuntimeError("Für dieses Testschema wird eine nachfolgende Patchversion benötigt.")
    return current, f"{major}.{minor}.{patch + 1}"


def signed_feed(executable, directory, version, package):
    manifest = {
        "schema": 1,
        "product": "mucke-baby",
        "channel": "stable",
        "version": version,
        "architecture": "x64",
        "minimumWindowsBuild": 22000,
        "url": BASE + PACKAGE,
        "size": len(package),
        "sha256": hashlib.sha256(package).hexdigest(),
        "notes": "Locally signed fixture",
    }
    feed = json.dumps(manifest, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
    (directory / "feed.json").write_bytes(feed)
    openssl(executable, directory, "pkeyutl", "-sign", "-rawin", "-inkey", "feed.pem.key",
            "-in", "feed.json", "-out", "feed.sig")
    signature = (directory / "feed.sig").read_bytes()
    if len(signature) != 64:
        raise RuntimeError("Ed25519-Testsignatur muss 64 Bytes lang sein.")
    return feed, signature


def handler_factory(resources, calls):
    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            calls.append(self.path)
            if self.path == PACKAGE:
                self.send_response(302)
                self.send_header("Location", DOWNLOAD)
                self.send_header("Content-Length", "0")
                self.end_headers()
                return
            body = resources.get(self.path)
            if body is None:
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            if self.path == DOWNLOAD and resources.get("partial"):
                self.wfile.write(body[:len(body) // 2])
                self.close_connection = True
                self.connection.settimeout(12)
                try:
                    self.connection.recv(1)
                except ConnectionResetError:
                    pass  # Der Test beendet die Gegenseite absichtlich ohne TLS-Abmeldung.
                return
            self.wfile.write(body)

        def log_message(self, *_):
            pass

    return Handler


def isolate_dialog(directory, executable, current_version, next_version):
    install = directory / "Mucke Update Fixture"
    active = current_version + "-retry-1"
    prepared = next_version + "-retry-1"
    version_dir = install / "versions" / active
    version_dir.mkdir(parents=True)
    (install / "MuckeBabyLauncher.exe").touch()
    (install / "mucke-install.state").write_bytes(f"mucke-install-v1\n{active}\n\n\n".encode("ascii"))
    (install / "mucke-update-fixture").write_bytes(
        f"mucke-install-v1\n{active}\n{prepared}\n\n".encode("ascii")
    )
    fixture = version_dir / executable.name
    shutil.copyfile(executable, fixture)
    return fixture, install


def wait_for_marker_process(install):
    pid = int((install / "mucke-setup-armed").read_text(encoding="ascii"))
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel.WaitForSingleObject.restype = wintypes.DWORD
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.OpenProcess(0x00100000, False, pid)  # SYNCHRONIZE
    if not handle:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        (install / "mucke-continue-setup").touch()
        if kernel.WaitForSingleObject(handle, 8000) != 0:
            raise AssertionError("Installer beendete sich nach App-Ende nicht.")
    finally:
        kernel.CloseHandle(handle)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dialog", required=True, type=Path)
    parser.add_argument("--marker", required=True, type=Path)
    parser.add_argument("--qt-bin", required=True, type=Path)
    parser.add_argument("--qt-plugins", required=True, type=Path)
    parser.add_argument("--openssl", default="openssl")
    args = parser.parse_args()
    executable = args.dialog.resolve(strict=True)
    root_tools = shutil.which(args.openssl)
    if not root_tools:
        parser.error("Vorhandenes OpenSSL 3 über --openssl angeben.")
    root_tools = str(Path(root_tools).resolve())

    # Das letzte Byte gehört zum harmlosen PE-Anhang. Ein Austausch ändert den
    # Hash bei gleicher Länge und lässt das Markerprogramm grundsätzlich startbar.
    marker = args.marker.read_bytes() + b"mucke-update-integration-marker\x01"
    altered_marker = marker[:-1] + b"\x00"
    current_version, next_version = product_version()
    environment = os.environ.copy()
    environment["PATH"] = os.pathsep.join((str(args.qt_bin.resolve()), str(executable.parent), environment["PATH"]))
    environment["QT_PLUGIN_PATH"] = str(args.qt_plugins.resolve())
    environment["QT_QPA_PLATFORM"] = "offscreen"
    environment.pop("QT_QPA_PLATFORM_PLUGIN_PATH", None)
    environment.pop("QT_QPA_PLATFORMTHEME", None)

    cases = {
        "valid": [FEED, SIGNATURE, PACKAGE, DOWNLOAD],
        "later": [FEED, SIGNATURE],
        "tampered-package": [FEED, SIGNATURE, PACKAGE, DOWNLOAD],
        "bad-signature": [FEED, SIGNATURE],
        "wrong-ca": [],
        "quit-during-setup": [FEED, SIGNATURE, PACKAGE, DOWNLOAD],
        "abort-download": [FEED, SIGNATURE, PACKAGE, DOWNLOAD],
    }
    with tempfile.TemporaryDirectory(prefix="mucke-dialog-") as workdir:
        work = Path(workdir)
        public_key = credentials(root_tools, work)
        feed, signature = signed_feed(root_tools, work, next_version, marker)
        tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls.minimum_version = ssl.TLSVersion.TLSv1_2
        tls.load_cert_chain(work / "server.pem", work / "server.pem.key")
        environment["MUCKE_FIXTURE_UPDATE_CA"] = str(work / "ca.pem")
        environment["MUCKE_FIXTURE_UPDATE_PUBLIC_KEY"] = public_key
        calls = []
        resources = {FEED: feed}
        with LoopbackServer((HOST, 443), handler_factory(resources, calls)) as server:
            server.socket = tls.wrap_socket(server.socket, server_side=True)
            server_thread = threading.Thread(target=server.serve_forever, daemon=True)
            server_thread.start()
            try:
                for case, expected in cases.items():
                    resources[SIGNATURE] = bytes([signature[0] ^ 1]) + signature[1:] if case == "bad-signature" else signature
                    resources[DOWNLOAD] = altered_marker if case == "tampered-package" else marker
                    calls.clear()
                    fixture, install = isolate_dialog(work / case, executable, current_version, next_version)
                    environment["MUCKE_FIXTURE_UPDATE_CASE"] = case
                    environment["MUCKE_FIXTURE_UPDATE_ROOT"] = str(install)
                    environment["MUCKE_FIXTURE_UPDATE_ID"] = uuid.uuid4().hex
                    print(f"Windows update dialog: {case}", flush=True)
                    if case == "quit-during-setup":
                        (install / "mucke-setup-gated").touch()
                    resources["partial"] = case == "abort-download"
                    if case == "abort-download":
                        run = subprocess.run([fixture], cwd=install, env=environment, timeout=40)
                        if run.returncode != 42 or calls != expected:
                            raise AssertionError(f"Download-Abbruch nicht erreicht: {run.returncode}, {calls}")
                        calls.clear()
                        expected = [FEED, SIGNATURE]
                        environment["MUCKE_FIXTURE_UPDATE_CASE"] = "cleanup-download"
                    subprocess.run([fixture], cwd=install, env=environment, check=True, timeout=40)
                    if calls != expected:
                        raise AssertionError(f"{case}: HTTP-Aufrufe {calls!r}, erwartet {expected!r}")
                    if case == "quit-during-setup":
                        wait_for_marker_process(install)
                        if not (install / "mucke-setup-started").exists():
                            raise AssertionError("Installer lief nach App-Ende nicht weiter.")
                        calls.clear()
                        environment["MUCKE_FIXTURE_UPDATE_CASE"] = "cleanup-finished-setup"
                        subprocess.run([fixture], cwd=install, env=environment, check=True, timeout=40)
                        if calls != [FEED, SIGNATURE]:
                            raise AssertionError(f"Unerwartete HTTP-Aufrufe nach App-Neustart: {calls!r}")
            finally:
                server.shutdown()
                server_thread.join()
    print(f"{len(cases)} Windows-Updatefälle mit lokalem TLS geprüft.", flush=True)


if __name__ == "__main__":
    main()
