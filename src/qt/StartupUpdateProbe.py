"""Run the production Qt startup checker against an isolated, invalid feed."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading


def check(exe):
    requests = []
    seen = threading.Event()

    class Feed(BaseHTTPRequestHandler):
        def do_GET(self):
            requests.append(self.path)
            body = json.dumps({"schema": 2, "payload": "{}", "signature": "00" * 256}).encode()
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
        env = dict(os.environ, QML_DISABLE_DISK_CACHE="1", QT_QPA_PLATFORM="windows", TEMP=work, TMP=work)
        env.pop("SERIALCTL_QT_DATA_DIR", None)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        with subprocess.Popen([str(launcher), "--data-dir", str(root / "profile")], cwd=root, env=env) as app:
            try:
                assert seen.wait(25), "Production Qt did not reach the configured update endpoint"
                try:
                    app.wait(timeout=2)
                    raise AssertionError("Invalid update stopped the GUI")
                except subprocess.TimeoutExpired:
                    pass
                assert requests == ["/update.json"], requests
                assert not (root / ".serialctl-update").exists(), "Invalid feed created staging"
                print("PASS production Qt checks configured feed and does not stage an invalid signature")
            finally:
                if app.poll() is None:
                    app.terminate()
                    app.wait(timeout=5)
                server.shutdown()
                thread.join(timeout=5)


if __name__ == "__main__":
    check(Path(sys.argv[1]).resolve())
