"""Exercise the separate simulation-only PowerHost binary. No device names or network targets."""
import json
import os
from pathlib import Path
import subprocess
import sys
import time


def test(exe):
    if not __debug__ or exe.name != "serialctl-power-sim.exe":
        raise SystemExit("Use the test-only serialctl-power-sim.exe target without -O")
    password = os.environ["SERIALCTL_TEST_PASSWORD"]
    launch = [str(exe)] if os.name == "nt" else [os.environ["SERIALCTL_WINE"], str(exe)]
    with subprocess.Popen(launch, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as child:
        def request(op, **args):
            child.stdin.write(json.dumps(dict(type=op, **args)).encode() + b"\n")
            child.stdin.flush()
            return json.loads(child.stdout.readline())

        def wait():
            deadline = time.monotonic() + 8
            while time.monotonic() < deadline:
                result = request("poll")
                if not result["pending"]:
                    return result["state"]
                time.sleep(0.05)
            raise TimeoutError("Simulated power action did not finish")

        assert not request("poll")["authorized"]
        assert not request("unlock", password="")["authorized"]
        assert not request("connect", port="INVALID")["pending"]
        unlocked = request("unlock", password=password)
        assert unlocked["authorized"] and not unlocked["state"]["connected"]
        request("connect", port="INVALID")
        state = wait()
        assert state["connected"] and state["simulation"] and "pairingCode" not in state
        target = dict(target=state["connectionId"], expectedMode=state["mode"])
        assert not request("output", target="stale", expectedMode=state["mode"],
                           enabled=True, channels=[1])["pending"]
        request("output", **target, enabled=True, channels=[1])
        assert wait()["channels"][0]["output"] is False
        settings = [dict(channels=[1], voltage=3.3, current=0.5)]
        request("batch", **target, mode=state["mode"], settings=settings)
        assert wait()["channels"][0]["paramsConfirmed"]
        for enabled in (True, False):
            request("output", **target, channels=[1], enabled=enabled)
            state = wait()
            assert state["channels"][0]["output"] is enabled
            if enabled:
                assert not request("batch", **target, mode=state["mode"], settings=settings)["pending"]
        shared = request("share", **target)
        assert shared["state"]["pairingCode"]
        assert not request("selfTest", **target, confirmed=True)["selfTest"]["running"]
        assert "pairingCode" not in request("unshare")["state"]
        assert not request("selfTest", **target)["selfTest"]["running"]

        def until(condition, timeout=15):
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                status = request("poll")
                if condition(status):
                    return status
                time.sleep(0.05)
            raise TimeoutError(status["selfTest"])

        started = request("selfTest", **target, confirmed=True)
        assert started["selfTest"]["running"], started["notice"]
        until(lambda r: r["state"]["channels"][0]["output"] is True)
        assert not request("share", **target)["state"].get("pairingCode")
        request("stop", **target)
        stopped = until(lambda r: not r["selfTest"]["running"] and
                        all(c["output"] is False for c in r["state"]["channels"]))
        assert not stopped["selfTest"]["passed"]
        assert "三通道已关闭" in stopped["selfTest"]["lines"][-1]
        time.sleep(1.4)
        assert all(c["output"] is False for c in request("poll")["state"]["channels"])
        assert request("selfTest", **target, confirmed=True)["selfTest"]["running"]
        final = until(lambda r: not r["selfTest"]["running"])
        assert final["selfTest"]["passed"], final["selfTest"]["lines"]
        assert all(c["output"] is False and c["setVoltage"] == 0 and c["setCurrent"] == 0
                   for c in final["state"]["channels"])
        print("PASS interrupted test, no re-energizing, loopback, zero readback")
        assert request("selfTest", **target, confirmed=True)["selfTest"]["running"]
        until(lambda r: r["state"]["channels"][0]["output"] is True)
        locked = request("lock")
        assert not locked["authorized"] and not locked["selfTest"]["running"]
        assert "三通道已关闭" in locked["selfTest"]["lines"][-1]
        assert not request("output", **target, enabled=True, channels=[1])["pending"]
        child.stdin.close()
        assert child.wait(timeout=10) == 0
    print("PASS Test gate, simulated connection, target identity, parameter lock, output readback, sharing and revoke")


if __name__ == "__main__":
    test(Path(sys.argv[1]).resolve())
