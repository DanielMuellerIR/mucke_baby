#!/usr/bin/env python3
"""Echte Aufnahme beim Versionswechsel mit zwei Kopien desselben Laufzeitpakets."""

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import threading
import time

from radio_runtime import App, CHUNK, RadioFixture, SONG_A, make_audio, require


def check(root, runtime, launcher, radio):
    # Die Versionsnummern gehören ausschließlich zum isolierten Starterzustand.
    # Für die Prüfung sind weder ein Feed noch ein veröffentlichter Vorgänger nötig.
    starter = root / "MuckeBabyLauncher.exe"
    shutil.copyfile(launcher, starter)
    first, second = (root / "versions" / v for v in ("1.0.1", "1.0.2"))
    app = App(first / "MuckeBaby.exe", root, "profile", 15)

    def state():
        return (root / "mucke-install.state").read_text(encoding="ascii").splitlines()[1:]

    def stage(folder):
        shutil.copytree(runtime, folder)
        subprocess.run([starter, "--stage", folder.name], check=True, timeout=10)

    def start(duration):
        app.process = subprocess.Popen([starter, *app.arguments, "--no-window", "--no-autoplay",
                                        "--state-file", app.state_file, "--quit-after", str(duration)],
                                       env=app.environment, cwd=root)

    stage(first)
    start(26000)
    try:
        initial = app.wait("Bestätigung von A", lambda s: state() == [first.name, "", ""])
        app.play(radio.url("/a"), SONG_A)
        app.command("--recording", "on")
        app.wait("Aufnahme A", lambda s: s["recordActive"])
        time.sleep(2)
        recording, = app.recordings.glob("*.mp3")
        size = recording.stat().st_size
        connections = radio.connections("/a")
        stage(second)
        time.sleep(4)
        after = app.wait("Fortlaufender Mitschnitt", lambda s: s["recordActive"] and
                         recording.stat().st_size >= size + CHUNK)
        require(after["pid"] == initial["pid"] and radio.connections("/a") == connections,
                "Der Wechsel hat den Prozess oder den Stream unterbrochen")
        require(state() == [first.name, second.name, ""], "B wurde vorzeitig aktiviert")
        app.command("--recording", "off")
        app.wait("Aufnahme abgeschlossen", lambda s: not s["recordActive"])
        app.stop()
    finally:
        require(app.process.wait(timeout=35) == 0, "A wurde nicht regulär beendet")

    original = recording.read_bytes()
    require(len(original) >= CHUNK and original in radio.audio * (2 + len(original) // len(radio.audio)),
            "Mitschnitt enthält fremde Bytes")
    index = json.loads((app.recordings / "index.json").read_bytes())["recordings"]
    require(len(index) == 1 and index[0]["bytes"] == len(original) and index[0]["end"],
            "Aufnahmeindex ist nicht vollständig")
    app.state_file.unlink()
    start(7000)
    try:
        app.wait("B mit abgeschlossener Aufnahme", lambda s: state() == [second.name, "", ""]
                 and s["recordings"] == 1 and not s["recordActive"] and not s["recordRequested"])
    finally:
        require(app.process.wait(timeout=15) == 0, "B wurde nicht regulär beendet")
    require(recording.read_bytes() == original, "B hat den Mitschnitt verändert")
    print(f"Versionswechsel mit echter ICY-Aufnahme erfolgreich, {len(original)} Bytes unverändert.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runtime", type=Path, required=True, help="Fertiger Laufzeitordner")
    parser.add_argument("--launcher", type=Path, required=True, help="MuckeBabyLauncher.exe")
    parser.add_argument("--ffmpeg", type=Path, help="FFmpeg mit libmp3lame für die Testdateien")
    options = parser.parse_args()
    runtime = options.runtime.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="Mucke Update ") as directory:
        root = Path(directory)
        require(shutil.disk_usage(root).free > 12 * 1024**3, "Zu wenig Platz für zwei Testpakete und Aufnahme")
        audio, _, _ = make_audio((options.ffmpeg or runtime / "ffmpeg.exe").resolve(strict=True), root, False)
        with RadioFixture(audio, {}) as radio:
            server = threading.Thread(target=radio.serve_forever, daemon=True)
            server.start()
            try:
                check(root, runtime, options.launcher.resolve(strict=True), radio)
            finally:
                radio.finish.set()
                radio.shutdown()
                server.join(timeout=3)


if __name__ == "__main__":
    main()
