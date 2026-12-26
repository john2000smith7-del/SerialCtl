"""Exercise the original native gateway through the Qt controller on loopback."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
import re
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
            payload = json.loads(body)
            turns = payload["input"]
            card = re.search(rb"card-(one|two)", body)
            if card:
                time.sleep(0.3)
                emit("response.output_text.delta", delta="reply-" + card[1].decode())
                emit("response.completed", response={"id": "loopback-card", "status": "completed"})
                return
            outputs = [row["output"] for row in turns if row.get("type") == "function_call_output"]
            if b"qt-ps-cwd" in body:
                if not outputs:
                    emit("response.output_item.done", item=dict(type="function_call", name="mcp_ps_exec",
                         call_id="ps_cwd_0", arguments=json.dumps({"command": "(Get-Location).Path"})))
                else:
                    emit("response.output_text.delta", delta=outputs[0])
                emit("response.completed", response={"status": "completed"})
                return
            scope = re.search(rb"qt-files-([0123])", body)
            if scope:
                level = int(scope[1])
                calls = [("read_file", dict(path="test.txt")),
                         ("read_file", dict(path="../outside.txt")),
                         ("write_file", dict(path="result.txt", content="updated")),
                         ("exec", dict(command="echo qt-local-check"))]
                if len(outputs)<len(calls):
                    name, args = calls[len(outputs)]
                    emit("response.output_item.done", item=dict(type="function_call", name="mcp_workspace_"+name,
                         call_id=f"files_{len(outputs)}", arguments=json.dumps(args)))
                else:
                    correct = (("local-document" in outputs[0]) == (level>0)
                               and "private-outside" not in outputs[1]
                               and ("qt-local-check" in outputs[3]) == (level==3))
                    emit("response.output_text.delta", delta="files-pass" if correct else "files-fail")
                emit("response.completed", response={"status":"completed"})
                return
            if b"test-mixed-attachment" in body or b"test-plain-attachment" in body:
                mixed = b"test-mixed-attachment" in body
                images = [part.get("image_url") for row in turns if isinstance(row.get("content"),list)
                          for part in row["content"] if part.get("type")=="input_image"]
                correct = (len(images)==int(mixed) and (not mixed or images[0].startswith("data:image/png;base64,iVBOR"))
                           and b"notes.txt" in body and b"serialctl-ai." in body and b"1.txt" in body
                           and all(value not in body for value in (b"snapshot",b"c25hcHNob3Q=",b"fixture-local",
                                                                  b"application/octet-stream",b"localFiles")))
                emit("response.output_text.delta", delta="attachment-pass" if correct else "attachment-fail")
                emit("response.completed", response={"status":"completed"})
                return
            if b"test-image" in body:
                images = [part.get("image_url") for row in turns if isinstance(row.get("content"),list)
                          for part in row["content"] if part.get("type")=="input_image"]
                correct = (len(images)==1 and images[0].startswith("data:image/png;base64,iVBOR")
                           and b"fixture-local" not in body)
                emit("response.output_text.delta", delta="image-pass" if correct else "image-fail")
                emit("response.completed", response={"status":"completed"})
                return
            marker = re.search(rb"test-tools-(readonly|write|disconnect|disabled|observe|cancelwatch)", body)
            if marker:
                which = marker[1].decode()
                session = re.search(rb"associated terminal session: (session-[0-9]+)", body)
                target = session[1].decode() if session else "session-1"
                calls = [("serialctl_read", dict(sessionId=target, lines=10)),
                         ("serialctl_command", dict(sessionId="session-9999", command="wrong-target")),
                         ("serialctl_command", dict(sessionId=target, command="fixture-status"))]
                if which in ("observe", "cancelwatch"):
                    calls = [("serialctl_screen", dict(sessionId=target)),
                             ("serialctl_observe", dict(sessionId=target, seconds=10))]
                if len(outputs) < len(calls):
                    if which == "disconnect" and not outputs:
                        time.sleep(0.4)
                    name, args = calls[len(outputs)]
                    emit("response.output_item.done", item=dict(type="function_call", name=name,
                         call_id=f"fixture_{len(outputs)}", arguments=json.dumps(args)))
                elif which in ("observe", "cancelwatch"):
                    correct = ("board-a" in outputs[0] and "fresh-data" in outputs[1]
                               and "board-a" not in outputs[1] and "board-b" not in outputs[1])
                    emit("response.output_text.delta", delta="tool-pass" if correct else "tool-fail")
                else:
                    allowed = which in ("readonly", "write")
                    correct = (("board-a" in outputs[0]) == allowed and "board-b" not in outputs[0]
                               and "accepted" not in outputs[1] and
                               ("accepted" in outputs[2]) == (which == "write"))
                    emit("response.output_text.delta", delta="tool-pass" if correct else "tool-fail")
                emit("response.completed", response={"status": "completed"})
                return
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
        subprocess.run(sys.argv[1:], env=env, check=True, timeout=45)
        server.shutdown()
