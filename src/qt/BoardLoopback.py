"""Run the board workflow against the isolated AiFakePlink test process."""
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

source = Path(__file__).resolve().parents[2] / "tests/integration/AiFakePlink.cpp"
secret = re.search(r'password != u8"([^"]+)"', source.read_text(encoding="utf-8"))[1]
host = "qt-board-fixture.invalid"
endpoint = dict(host=host, user="fixture", port=22, secret=secret)


def launch(path):
    command = [str(path)]
    if os.name != "nt":
        command.insert(0, os.environ["SERIALCTL_WINE"])
    return subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            env=dict(os.environ, SERIALCTL_FIXTURE_BOARD="1"))


def send(child, **request):
    child.stdin.write(json.dumps(request).encode() + b"\n")
    child.stdin.flush()


def receive(child):
    line = child.stdout.readline()
    assert line and secret.encode() not in line and secret not in json.dumps(json.loads(line), ensure_ascii=False)
    return json.loads(line)


def exercise(ai, power):
    send(ai, op="connect", mode=1, cwd="/tmp", **endpoint)
    while True:
        event = receive(ai)
        if event["event"] == "verify":
            assert "44uodpMmNt68MktdLXKNyvUzZhOewpe0uE2NpYtDoHM" in event["fingerprint"]
            send(ai, op="verify", accept=True)
        if event["event"] == "ready":
            break
        assert event["event"] not in ("error", "disconnected")

    def request(op, **args):
        send(power, type="board", op=op, **args)
        return receive(power)["board"]

    def finish(status):
        deadline = time.monotonic() + 15
        view = status.get("view")
        while status["running"]:
            assert time.monotonic() < deadline
            time.sleep(.08)
            status = request("poll")
            view = status.get("view", view)
        assert view["finished"]
        return view

    assert request("start", phase=0)["notice"]
    assert request("bind", **endpoint)["bound"]
    repo = "https://fixture.invalid/project.git"
    assert request("start", phase=1, repo="not-https")["notice"]
    assert request("start", phase=6, repo=repo)["notice"]
    for phase in (0, 1, 2):
        result = finish(request("start", phase=phase, repo=repo))
        assert all(row["code"] == 2 for row in result["phases"][:phase+1])
        assert all(row["code"] == 5 for row in result["phases"][phase+1:])
    assert len(result["results"]) == 3 and len(result["results"][2]["instructions"]) == 2
    pending = request("start", phase=1, repo="https://fixture.invalid/slow-project.git")
    assert pending["running"]
    assert request("start", phase=0)["notice"]
    stopped = finish(request("cancel"))
    assert any(row["code"] == 4 for row in stopped["phases"])
    assert not request("clear")["bound"]
    assert request("start", phase=0)["notice"]
    print("PASS independent board stages, command cards, input validation, cancellation, server revocation")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for arg, name in zip(sys.argv[1:], ["serialctl-ai.exe", "serialctl-power.exe", "plink.exe"]):
            shutil.copy2(arg, root / name)
        ai = launch(root / "serialctl-ai.exe")
        power = launch(root / "serialctl-power.exe")
        try:
            exercise(ai, power)
        finally:
            for child in (power, ai):
                child.stdin.close()
                try:
                    child.wait(timeout=8)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.wait()
        if len(sys.argv) == 7:
            env = dict(os.environ, SERIALCTL_FIXTURE_BOARD="1")
            test = Path(sys.argv[6]).resolve()
            env["PATH"] = str(test.parent) + os.pathsep + env["PATH"]
            for binary in sys.argv[4:]:
                shutil.copy2(binary, root / Path(binary).name)
            server = subprocess.Popen([sys.executable, str(Path(__file__).with_name("SharedLoopback.py"))],
                                      stdout=subprocess.PIPE, env=env)
            try:
                assert server.stdout.readline().strip() == b"READY"
                subprocess.run([str(root / test.name)], input=secret.encode()+b"\n",
                               check=True, timeout=90, env=env)
            finally:
                server.terminate()
                server.wait()
