"""Check the static power host entry points without an external helper or hardware."""
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile


def run(exe, args, data=b""):
    return subprocess.run([str(exe), *args], cwd=exe.parent, input=data,
                          capture_output=True, timeout=10, check=True).stdout


def check(exe):
    with tempfile.TemporaryDirectory(prefix="qt-power-host-") as temp:
        directory = Path(temp)
        program = directory / "serialctl.exe"
        shutil.copyfile(exe, program)
        requests = [{"type": "poll"}, {"type": "connect", "port": "INVALID"}, {"type": "poll"}]
        data = b"".join(json.dumps(request).encode() + b"\n" for request in requests)
        output = run(program, ["--serialctl-power-worker"], data)
        replies = [json.loads(line) for line in output.splitlines()]
        assert len(replies) == 3, replies
        assert all(not reply["authorized"] and not reply["state"]["connected"] for reply in replies), replies
        assert replies[1]["notice"], replies
        resolved = run(program, ["--serialctl-network-resolver", "localhost"])
        status, count = struct.unpack_from("<iI", resolved)
        assert status == 0 and count > 0 and len(resolved) > 8, (status, count)
        rejected = subprocess.run([str(program), "--serialctl-power-worker", "extra"],
                                  cwd=directory, input=b"", capture_output=True, timeout=10)
        assert rejected.returncode == 2 and not rejected.stdout, rejected
        print("PASS embedded power worker starts locked, refuses connection, and resolves localhost")


if __name__ == "__main__":
    check(Path(sys.argv[1]).resolve())
