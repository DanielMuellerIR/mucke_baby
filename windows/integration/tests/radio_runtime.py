#!/usr/bin/env python3
"""Windows-App mit synthetischem MP3, lokalem ICY und privaten Testverzeichnissen."""

import argparse
from collections import Counter
from contextlib import contextmanager
import http.server
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import threading
import time
from urllib.parse import urlsplit


CHUNK = 4096
BYTES_PER_SECOND = 16000
SONG_A = "Testton - Alpha"
SONG_A_NEXT = "Testton - Alpha zwei"
SONG_B = "Testton - Beta"


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def make_audio(ffmpeg, root, hls, timeshift=False):
    command = [str(ffmpeg), "-hide_banner", "-loglevel", "error", "-nostdin", "-n", "-f", "lavfi",
               "-i", "sine=frequency=440:sample_rate=48000"]
    def mp3(bitrate):
        path = root / f"tone-{bitrate}.mp3"
        subprocess.run([*command, "-t", "24", "-c:a", "libmp3lame", "-b:a", f"{bitrate}k",
                        "-write_xing", "0", "-id3v2_version", "0", str(path)], check=True, timeout=30)
        return path.read_bytes()

    audio = mp3(128)
    alternate = mp3(96) if timeshift else None
    files = {}
    if hls:
        directory = root / "hls"
        directory.mkdir()
        subprocess.run([*command, "-t", "18", "-c:a", "aac", "-b:a", "128k", "-f", "hls",
                        "-hls_time", "2", "-hls_playlist_type", "vod",
                        "-hls_segment_filename", str(directory / "test%03d.ts"),
                        str(directory / "live.m3u8")], check=True, timeout=30)
        files = {f"/hls/{file.name}": file.read_bytes() for file in directory.iterdir()}
    return audio, files, alternate


class RadioFixture(http.server.ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, audio, hls, alternate=None):
        super().__init__(("127.0.0.1", 0), RadioHandler)
        self.audio = audio
        self.hls = hls
        self.alternate = alternate
        self.switch_bitrate = threading.Event()
        self.titles = {"/a": SONG_A, "/b": SONG_B, "/buffer": "Testton - Puffer"}
        self.active = Counter()
        self.requests = Counter()
        self.lock = threading.Lock()
        self.finish = threading.Event()

    def url(self, path):
        return f"http://127.0.0.1:{self.server_port}{path}"

    def title(self, path):
        with self.lock:
            return self.titles[path]

    def set_title(self, path, title):
        with self.lock:
            self.titles[path] = title

    def connections(self, path):
        with self.lock:
            return self.requests[path], self.active[path]

    def diagnostics(self):
        with self.lock:
            return {"requests": dict(self.requests), "active": dict(self.active)}

    @contextmanager
    def track(self, path):
        with self.lock:
            self.requests[path] += 1
            self.active[path] += 1
        try:
            yield
        finally:
            with self.lock:
                self.active[path] -= 1


class RadioHandler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def do_GET(self):
        path = urlsplit(self.path).path
        self.connection.settimeout(3)
        try:
            with self.server.track(path):
                if path in self.server.titles:
                    self.serve_radio(path)
                elif path in self.server.hls:
                    self.serve_hls(path)
                else:
                    self.send_error(404)
        except OSError:
            # VLC oder der ICY-Reader kann die Verbindung bei Stop jederzeit beenden.
            pass

    def serve_radio(self, path):
        icy = self.headers.get("Icy-MetaData") == "1"
        self.send_response(200)
        self.send_header("Content-Type", "audio/mpeg")
        if icy:
            self.send_header("icy-metaint", str(CHUNK))
        self.send_header("Connection", "close")
        self.end_headers()
        audio = self.server.audio
        cycle = audio + audio[:CHUNK]
        offset = 0
        pace = BYTES_PER_SECOND
        while not self.server.finish.is_set():
            # 128-kbit/s-MPEG-1-Layer-III-Frames bei 48 kHz sind genau 384 Byte lang.
            # Der Wechsel bleibt an einer Framegrenze und ändert weder Codec noch Abtastrate.
            if (path == "/buffer" and pace == BYTES_PER_SECOND and self.server.switch_bitrate.is_set()
                    and offset % 384 == 0):
                audio = self.server.alternate
                cycle = audio + audio[:CHUNK]
                offset = 0
                pace = 12000
            packet = cycle[offset:offset + CHUNK]
            if icy:
                text = f"StreamTitle='{self.server.title(path)}';".encode("utf-8")
                blocks = (len(text) + 15) // 16
                packet += bytes([blocks]) + text.ljust(blocks * 16, b"\0")
            self.wfile.write(packet)
            offset = (offset + CHUNK) % len(audio)
            self.server.finish.wait(CHUNK / pace)

    def serve_hls(self, path):
        data = self.server.hls[path]
        self.send_response(200)
        self.send_header("Content-Type", "application/vnd.apple.mpegurl" if path.endswith(".m3u8") else "video/mp2t")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


class App:
    def __init__(self, binary, root, name, timeout, *, timeshift=False, record=False):
        self.binary = binary
        self.root = root / name
        self.root.mkdir()
        self.timeout = timeout
        self.data = self.root / "isolated-data"
        self.data.mkdir()
        self.recordings = self.root / "isolated-recordings"
        self.state_file = self.root / "test-state.json"
        self.log = self.root / "test-app.log"
        self.process = None
        self.arguments = ["--data-dir", str(self.data), "--cache-dir", str(self.root / "isolated-cache"),
                          "--recordings-dir", str(self.recordings)]
        self.environment = dict(os.environ, NO_PROXY="127.0.0.1,localhost", no_proxy="127.0.0.1,localhost")
        settings = {"updateChecks": False}
        if timeshift:
            settings["timeshiftEnabled"] = True
        if record:
            settings["recordingEnabled"] = True
        (self.data / "settings.json").write_text(json.dumps(settings), encoding="utf-8")

    def __enter__(self):
        # --quit-after begrenzt ausschließlich einen versehentlich zurückgelassenen Testprozess.
        with self.log.open("wb") as target:
            self.process = subprocess.Popen(
                [str(self.binary), *self.arguments, "--no-window", "--no-autoplay",
                 "--state-file", str(self.state_file), "--quit-after", "180000"],
                cwd=self.binary.parent, env=self.environment, stdout=target, stderr=subprocess.STDOUT,
                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        return self

    def __exit__(self, exc_type, _exc, _traceback):
        if self.process.poll() is None:
            self.process.terminate()
            self.process.wait(timeout=8)
        if exc_type is not None:
            with self.log.open("rb") as log:
                log.seek(-min(2000, self.log.stat().st_size), os.SEEK_END)
                print(log.read().decode("utf-8", "replace"), flush=True)

    def command(self, *args):
        require(self.process.poll() is None, f"App vorzeitig beendet mit Exit {self.process.returncode}")
        result = subprocess.run([str(self.binary), *self.arguments, *args], cwd=self.binary.parent,
                                env=self.environment, capture_output=True, timeout=8,
                                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        require(result.returncode == 0,
                f"{args[0]} lieferte Exit {result.returncode}: {result.stderr[-1000:]!r}")
        return result.stdout

    def status(self):
        state = json.loads(self.command("--status"))
        require(state["pid"] == self.process.pid, "Status stammt aus einem anderen Prozess")
        return state

    def wait(self, description, condition, *, timeout=None):
        deadline = time.monotonic() + (self.timeout if timeout is None else timeout)
        state = None
        while time.monotonic() < deadline:
            require(self.process.poll() is None, f"App vorzeitig beendet mit Exit {self.process.returncode}")
            try:
                state = json.loads(self.state_file.read_bytes())
            except (FileNotFoundError, PermissionError, json.JSONDecodeError):
                time.sleep(0.08)
                continue
            if condition(state):
                return state
            time.sleep(0.08)
        raise AssertionError(f"Zeitlimit bei {description}. Letzter App-Zustand: {state}")

    def play(self, url, title=None):
        self.command("--play", url)
        return self.wait(f"Wiedergabe {url}", lambda s: s["state"] == "playing" and
                         (title is None or s["title"] == title))

    def stop(self):
        self.command("--stop")
        self.wait("Stop", lambda s: s["state"] == "stopped" and not s["recordActive"] and not s["title"])


def check_live(binary, root, radio, timeout):
    with App(binary, root, "live", timeout) as app:
        initial = app.wait("Start ohne Autoplay", lambda s: s["state"] == "stopped")
        require(not initial["recordRequested"] and not initial["recordActive"], "Aufnahme bei Erststart aktiviert")
        app.play(radio.url("/a"), SONG_A)
        require(app.status()["title"] == SONG_A, "Status liefert keinen aktuellen ICY-Titel")
        require(not list(app.recordings.glob("*.mp3")), "Aufnahmedatei vor Opt-in")
        # Die App verwirft Verlaufszeilen unter fünf Sekunden. Beide Titel sollen erhalten bleiben.
        time.sleep(5.2)
        radio.set_title("/a", SONG_A_NEXT)
        app.wait("ICY-Titelwechsel", lambda s: s["title"] == SONG_A_NEXT)
        baseline, active = radio.connections("/a")
        require(1 <= active <= 2, f"Unerwartet viele aktive Verbindungen vor Aufnahme: {active}")

        app.command("--recording", "on")
        app.wait("Live-Aufnahme", lambda s: s["recordRequested"] and s["recordActive"])
        time.sleep(5.2)
        require(radio.connections("/a") == (baseline, active), "Aufnahme hat eine weitere Streamverbindung geöffnet")
        app.command("--recording", "off")
        app.wait("Aufnahme abgeschlossen", lambda s: not s["recordRequested"] and not s["recordActive"])
        files = list(app.recordings.glob("*.mp3"))
        require(len(files) == 1, f"Genau eine MP3-Aufnahme erwartet, gefunden: {len(files)}")
        captured = files[0].read_bytes()
        source = radio.audio * (2 + len(captured) // len(radio.audio))
        require(len(captured) >= CHUNK and captured in source, "Mitschnitt stimmt nicht mit den reinen MP3-Bytes überein")
        index = json.loads((app.recordings / "index.json").read_bytes())["recordings"]
        require(len(index) == 1 and index[0]["file"] == files[0].name and index[0]["bytes"] == len(captured)
                and index[0]["end"] and not index[0]["active"], "Aufnahmeindex enthält keinen abgeschlossenen Mitschnitt")

        app.play(radio.url("/b"), SONG_B)
        app.wait("Altverbindungen von A geschlossen", lambda s: radio.connections("/a")[1] == 0)
        time.sleep(5.2)
        app.play(radio.url("/a"), SONG_A_NEXT)
        app.wait("Altverbindungen von B geschlossen", lambda s: radio.connections("/b")[1] == 0)
        app.stop()
        app.wait("Alle Streamverbindungen geschlossen", lambda s: radio.connections("/a")[1] == 0)
        status = app.status()
        require(status["state"] == "stopped" and not status["recordActive"], "Status nach Stop inkonsistent")
        history = json.loads((app.data / "history.json").read_bytes())
        tracks = [entry for entry in history if not entry.get("placeholder")]
        titles = [entry["raw"] for entry in tracks]
        expected = [SONG_A, SONG_A_NEXT, SONG_B]
        require(titles in (expected, [*expected, SONG_A_NEXT]), f"Falsche ICY-Reihenfolge im Verlauf: {titles}")
        require(all(entry.get("end") for entry in tracks), "Verlauf enthält offene Empfangsintervalle")
        sessions = [entry.get("sessionID") for entry in tracks]
        require(all(sessions) and sessions[0] == sessions[1] and len(set(sessions)) == len(sessions) - 1,
                f"Falsche Sitzungszuordnung im Verlauf: {sessions}")
        return {"tracks": len(tracks), "capturedBytes": len(captured), "recordingConnections": baseline}


def check_timeshift(binary, root, radio, timeout):
    with App(binary, root, "timeshift", timeout, timeshift=True) as app:
        app.wait("Start mit Pufferoption", lambda s: s["state"] == "stopped")
        app.play(radio.url("/buffer"))
        app.wait("Windows-Decoderprofil und aktiver Puffer", lambda s: s["timeshiftAvailable"], timeout=max(timeout, 25))
        app.command("--pause")
        paused = app.wait("Pufferpause", lambda s: s["state"] == "paused")
        requests, active = radio.connections("/buffer")
        require(active >= 1, "ICY-Empfang läuft während der Pufferpause nicht weiter")
        app.wait("Puffer wächst während der Pause", lambda s: s["state"] == "paused" and
                 s["bufferSeconds"] > paused["bufferSeconds"] + 0.3)
        app.command("--pause")
        buffered = app.wait("Fortsetzen aus dem Puffer", lambda s: s["state"] == "playing" and s["timeshiftAvailable"])
        require(radio.connections("/buffer")[0] == requests, "Fortsetzen hat den Empfang neu geöffnet")
        radio.switch_bitrate.set()
        live = app.wait("Automatischer Live-Wechsel nach später MP3-Bitratenänderung",
                        lambda s: s["state"] == "playing" and not s["timeshiftAvailable"] and
                        s["bufferSeconds"] == 0 and radio.connections("/buffer")[0] > requests)
        require(live["stationID"] == buffered["stationID"], "Live-Fallback hat den aktiven Sender geändert")
        app.stop()
        app.wait("Pufferempfang geschlossen", lambda s: radio.connections("/buffer")[1] == 0)


def check_hls(binary, root, radio, timeout):
    with App(binary, root, "hls-profile", timeout, timeshift=True, record=True) as app:
        app.wait("Start HLS-Profil", lambda s: s["state"] == "stopped" and s["recordRequested"])
        state = app.play(radio.url("/hls/live.m3u8"))
        require("HLS" in state["recordStatus"] and not state["recordActive"] and
                not state["timeshiftAvailable"] and state["bufferSeconds"] == 0,
                "HLS hat Aufnahme oder Puffer gestartet")
        requested = radio.diagnostics()["requests"]
        require(requested.get("/hls/live.m3u8", 0) > 0 and
                any(path.endswith(".ts") for path in requested), "HLS-Ausgabe hat kein lokales Segment geladen")
        app.stop()
        require(not any(file.suffix in {".mp3", ".aac", ".ogg", ".flac", ".ts"} for file in app.recordings.iterdir()),
                "HLS hat eine Audiodatei angelegt")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, required=True, help="Pfad zur Windows-GUI-EXE")
    parser.add_argument("--ffmpeg", type=Path, required=True, help="Pfad zu FFmpeg mit libmp3lame zum Erzeugen der Testdateien")
    parser.add_argument("--hls", action="store_true", help="Zusätzlich HLS auf Live-Beschränkung prüfen")
    parser.add_argument("--timeshift", action="store_true", help="Zusätzlich Pause und Fortsetzen mit bestätigtem Decoderprofil prüfen")
    parser.add_argument("--timeout", type=float, default=20, help="Maximale Wartezeit je Zustandswechsel in Sekunden")
    options = parser.parse_args()
    require(options.timeout > 0, "Das Zeitlimit muss positiv sein")
    binary = options.app.resolve(strict=True)
    ffmpeg = options.ffmpeg.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="Mucke Radio Test ") as temporary:
        root = Path(temporary)
        require(shutil.disk_usage(root).free > 10 * 1024**3, "Der Aufnahmetest benötigt über 10 GiB freien Platz")
        audio, hls, alternate = make_audio(ffmpeg, root, options.hls, options.timeshift)
        with RadioFixture(audio, hls, alternate) as radio:
            server = threading.Thread(target=radio.serve_forever, daemon=True)
            server.start()
            try:
                result = {"live": check_live(binary, root, radio, options.timeout)}
                if options.hls:
                    check_hls(binary, root, radio, options.timeout)
                    result["hls"] = "passed"
                if options.timeshift:
                    check_timeshift(binary, root, radio, options.timeout)
                    result["timeshift"] = "passed"
            except Exception:
                print(json.dumps(radio.diagnostics()), flush=True)
                raise
            finally:
                radio.finish.set()
                radio.shutdown()
                server.join(timeout=3)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
