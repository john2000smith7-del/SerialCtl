"""Exercise the original native gateway through the Qt controller on loopback."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
import subprocess
import sys
import threading
import time


class Gateway(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        if self.path != "/v1/models" or self.headers.get("Authorization") != "Bearer loopback-only":
            self.send_error(401)
            return
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.end_headers()
        self.wfile.write(b'{"data":[{"id":"fixture"}]}')

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"]))
        if self.path != "/v1/responses" or self.headers.get("Authorization") != "Bearer loopback-only":
            self.send_error(400)
            return
        cancel = b'"cancel"' in body
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.end_headers()

        def emit(kind, **fields):
            data = json.dumps(dict(type=kind, **fields), ensure_ascii=False)
            self.wfile.write(f"event: {kind}\ndata: {data}\n\n".encode())
            self.wfile.flush()

        try:
            for text in (["partial"] if cancel else ["回复", "成功 ✓"]):
                emit("response.output_text.delta", delta=text)
            if cancel:
                time.sleep(5)
                emit("response.output_text.delta", delta="late")
            emit("response.completed", response={"id": "loopback", "status": "completed"})
        except OSError:
            pass


if __name__ == "__main__":
    with ThreadingHTTPServer(("127.0.0.1", 0), Gateway) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        env = dict(os.environ, SERIALCTL_QT_MOCK_PORT=str(server.server_port))
        subprocess.run([sys.argv[1]], env=env, check=True, timeout=45)
        server.shutdown()
