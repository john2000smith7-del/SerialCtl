"""Run the Windows Qt AI client against a test-only native ACP peer."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

test, host, fixture = (Path(path).resolve() for path in sys.argv[1:])
with tempfile.TemporaryDirectory(prefix="serialctl-acp-") as tmp:
    root = Path(tmp)
    shutil.copyfile(test, root / test.name)
    shutil.copyfile(host, root / "serialctl-ai.exe")
    shutil.copyfile(fixture, root / "agy.exe")
    env = os.environ.copy()
    env.pop("SERIALCTL_ACP_FIXTURE_RECONNECT", None)
    env["PATH"] = os.pathsep.join((tmp, str(test.parent), env["PATH"]))
    env.update(LOCALAPPDATA=tmp, APPDATA=tmp, TEMP=tmp, TMP=tmp)
    subprocess.run([str(root / test.name), "--acp"], cwd=tmp, env=env, timeout=55, check=True)
