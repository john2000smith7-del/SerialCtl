"""Run Qt against a private copy of the offline SSH fixture, never a live server."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

source = Path(__file__).resolve().parents[2] / "tests/integration/AiFakePlink.cpp"
secret = re.search(r'password != u8"([^"]+)"', source.read_text(encoding="utf-8"))[1]
test, host, fixture = map(lambda path: Path(path).resolve(), sys.argv[1:])
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    shutil.copy2(test, root/test.name)
    shutil.copy2(host, root/"serialctl-ai.exe")
    shutil.copy2(fixture, root/"plink.exe")
    env = dict(os.environ, SERIALCTL_FIXTURE_UPLOAD="1")
    env["PATH"] = str(test.parent)+os.pathsep+env["PATH"]
    subprocess.run([str(root/test.name)], input=secret.encode()+b"\n", env=env,
                   cwd=tmp, check=True, timeout=55)
