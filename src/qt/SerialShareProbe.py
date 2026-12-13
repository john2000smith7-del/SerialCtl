"""Opt-in probe for an isolated Qt/Wine instance with two fresh PTY echoes."""
import base64
import json
import os
from pathlib import Path
import sys
import time

from websockets.sync.client import connect


def probe(token, mode, reclaim=False):
    with connect("ws://127.0.0.1:7000/serialctl", subprotocols=["serialctl.v1"],
                 compression=None, open_timeout=4, close_timeout=1) as sock:
        hello = json.loads(sock.recv(timeout=4))
        assert hello["authRequired"] and hello["readOnly"] == (mode == "ro")
        events = []
        seq = 0

        def request(op, resource=None, **params):
            nonlocal seq
            seq += 1
            msg = dict(type="request", version=1, instance=hello["instance"],
                       requestId=str(seq), op=op, params=params)
            if resource:
                msg["resource"] = resource
            sock.send(json.dumps(msg))
            while True:
                answer = json.loads(sock.recv(timeout=5))
                if answer["type"] == "event":
                    events.append(answer)
                    continue
                assert answer["requestId"] == str(seq)
                return answer

        assert request("resources")["error"]["code"] == "UNAUTHORIZED"
        assert request("auth", token=token)["ok"]
        rows = request("resources")["result"]["resources"]
        ports = {row["com"]: row["id"] for row in rows}
        assert len(rows) == 2 and set(ports) == {"COM95", "COM96"}
        for name, port in sorted(ports.items()):
            assert request("session.get", port)["result"]["com"] == name
            assert request("subscribe", port, after=0)["ok"]
            if reclaim:
                continue
            if mode == "ro":
                assert request("input", port, data="QUJD")["error"]["code"] == "READ_ONLY_SHARE"
                continue
            payload = name.encode().rjust(16384, b"\0")
            assert request("input", port, data=base64.b64encode(payload).decode())["ok"]
            output = bytearray()
            while len(output) < len(payload):
                event = events.pop(0) if events else json.loads(sock.recv(timeout=5))
                if event.get("kind") == "output":
                    assert event["resource"] == port
                    output.extend(base64.b64decode(event["data"]))
            assert output == payload
        if mode == "rw":
            port = ports["COM96"]
            assert request("transfer.begin", port, token="probe")["ok"]
            if not reclaim:
                assert request("transfer.write", port, token="probe", data="QUJD")["result"]["written"] == 3
                # Leave without transfer.end to exercise release on disconnect.
            else:
                assert request("transfer.end", port, token="probe")["ok"]


if __name__ == "__main__":
    if not __debug__ or sys.argv[1:] not in (["ro"], ["rw"]):
        raise SystemExit("Run without -O and select ro or rw")
    for device in ("com95", "com96"):
        target = (Path(os.environ["WINEPREFIX"]) / "dosdevices" / device).resolve(strict=True)
        if target.parent != Path("/dev/pts"):
            raise SystemExit("Only isolated Wine PTYs are supported")
    secret = os.environ["SERIALCTL_TEST_SHARE_TOKEN"]
    probe(secret, sys.argv[1])
    if sys.argv[1] == "rw":
        time.sleep(0.5)
        probe(secret, "rw", reclaim=True)
    print("PASS", sys.argv[1])
