import json
import os
import subprocess
import sys


binary = sys.argv[1]
help_result = subprocess.run([binary, "--help"], capture_output=True, check=True, timeout=5)
assert help_result.stdout.startswith(b"Usage: mucke-baby ")

invalid = subprocess.run([binary, "find", "--name", ""], capture_output=True, timeout=5)
assert invalid.returncode == 2 and json.loads(invalid.stderr) == {"error": "invalid_arguments"}


def exit_with_closed_pipe(args, stream):
    reader, writer = os.pipe()
    os.close(reader)
    with os.fdopen(writer, "wb") as output:
        return subprocess.run([binary, *args], timeout=5, **{stream: output}).returncode


assert exit_with_closed_pipe(["--help"], "stdout") == 1
assert exit_with_closed_pipe(["unknown-command"], "stderr") == 2
print("CLI-Binary: Hilfe, Argumentfehler und geschlossene Ausgabepipes OK")
