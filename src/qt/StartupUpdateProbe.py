"""Test production Qt with an invalid feed or an original-signed older feed."""
import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import threading


def check(exe, metadata=None):
    requests = []
    seen = threading.Event()
    body = metadata.read_bytes() if metadata else json.dumps(
        {"schema": 2, "payload": "{}", "signature": "00" * 256}).encode()
    expected = b"no-update" if metadata else b"failed"

    class Feed(BaseHTTPRequestHandler):
        def do_GET(self):
            requests.append(self.path)
            self.send_response(200)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            seen.set()

        def log_message(self, *args):
            pass

    with tempfile.TemporaryDirectory(prefix="qt-update-check-") as work, ThreadingHTTPServer(("127.0.0.1", 0), Feed) as server:
        root = Path(work)
        launcher = root / "serialctl.exe"
        shutil.copyfile(exe, launcher)
        port = server.server_port
        (root / "update.ini").write_text(f"[update]\nurl=http://127.0.0.1:{port}/update.json\n", encoding="ascii")
        env = dict(os.environ, QML_DISABLE_DISK_CACHE="1", QT_QPA_PLATFORM="windows", TEMP=work, TMP=work,
                   QT_FORCE_STDERR_LOGGING="1", QT_LOGGING_RULES="serialctl.update.info=true")
        env.pop("SERIALCTL_QT_DATA_DIR", None)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        with subprocess.Popen([str(launcher), "--data-dir", str(root / "profile")], cwd=root, env=env,
                              stderr=subprocess.PIPE) as app:
            try:
                assert seen.wait(25), "Production Qt did not reach the configured update endpoint"
                try:
                    app.wait(timeout=2)
                    raise AssertionError("Invalid update stopped the GUI")
                except subprocess.TimeoutExpired:
                    pass
                assert requests == ["/update.json"], requests
                assert not (root / ".serialctl-update").exists(), "Invalid feed created staging"
            finally:
                if app.poll() is None:
                    app.terminate()
                    app.wait(timeout=5)
                server.shutdown()
                thread.join(timeout=5)
            diagnostics = app.stderr.read()
            assert b"Update check: " + expected in diagnostics, diagnostics
            print("PASS production Qt update result:", expected.decode(), "(no archive request or staging)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("--older-metadata", type=Path)
    args = parser.parse_args()
    check(args.exe.resolve(), args.older_metadata)
