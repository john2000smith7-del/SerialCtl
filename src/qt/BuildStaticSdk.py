"""Build the pinned software-rendered Qt SDK in a fresh workspace directory."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
import tarfile
import zipfile

VERSION = "5.15.2"
MODULES = {
    "qtbase": "909fad2591ee367993a75d7e2ea50ad4db332f05e1c38dd7a5a274e156a4e0f8",
    "qtdeclarative": "c600d09716940f75d684f61c5bdaced797f623a86db1627da599027f6c635651",
    "qtquickcontrols2": "671b6ce5f4b8ecc94db622d5d5fb29ef4ff92819be08e5ea55bfcab579de8919",
}
JOM_SHA256 = "d533c1ef49214229681e90196ed2094691e8c4a0a0bef0b2c901debcb562682b"


def verify(path, expected):
    with path.open("rb") as archive:
        actual = hashlib.file_digest(archive, "sha256").hexdigest()
    if actual != expected:
        raise ValueError(f"SHA-256 mismatch: {path.name}")


def extract_module(archive, target):
    def needed(member):
        parts = member.name.split("/")[1:]
        return (parts[:1] not in (["tests"], ["examples"]) or
                parts[:3] == ["tests", "auto", "cmake"])

    with tarfile.open(archive) as bundle:
        bundle.extractall(target, filter="data", members=(m for m in bundle if needed(m)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archives", type=Path, required=True, help="directory containing verified Qt tar.xz and jom.zip")
    parser.add_argument("--work", type=Path, required=True, help="new directory under your workspace build tree")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--prepare-only", action="store_true", help="verify and extract inputs, but do not invoke MSVC")
    args = parser.parse_args()
    if os.name != "nt" or sys.version_info < (3, 12) or not 1 <= args.jobs <= 32:
        parser.error("requires Windows, Python 3.12+, and 1 to 32 jobs")
    if not args.prepare_only and not re.fullmatch(r"14\.44\..+", os.environ.get("VCToolsVersion", "")):
        parser.error("run from the MSVC 14.44 x64 developer environment")
    if not args.prepare_only and os.environ.get("VSCMD_ARG_TGT_ARCH", "").lower() != "x64":
        parser.error("MSVC target architecture must be x64")
    archives = args.archives.resolve()
    work = args.work.resolve()
    names = {module: f"{module}-everywhere-src-{VERSION}.tar.xz" for module in MODULES}
    for module, name in names.items():
        verify(archives / name, MODULES[module])
    verify(archives / "jom.zip", JOM_SHA256)
    work.mkdir(parents=True, exist_ok=False)
    tmp = work / "temp"
    tmp.mkdir()
    env = dict(os.environ, TEMP=str(tmp), TMP=str(tmp))
    with zipfile.ZipFile(archives / "jom.zip") as bundle:
        bundle.extract("jom.exe", work / "jom")
    for name in names.values():
        extract_module(archives / name, work)
    print(f"Verified and prepared Qt {VERSION} and jom in {work}", flush=True)
    if args.prepare_only:
        return

    install = work / "install"
    jom = work / "jom/jom.exe"
    env["PATH"] = os.pathsep.join((str(jom.parent), str(install / "bin"), env["PATH"]))
    for module, name in names.items():
        source = work / name.removesuffix(".tar.xz")
        build = work / ("build-" + module)
        build.mkdir()
        if module == "qtbase":
            command = ["cmd.exe", "/d", "/c", "call", str(source / "configure.bat"),
                       "-prefix", str(install), "-opensource", "-confirm-license", "-release",
                       "-static", "-static-runtime", "-platform", "win32-msvc", "-no-opengl", "-no-angle",
                       "-no-openssl", "-no-icu", "-nomake", "examples", "-nomake", "tests"]
        else:
            command = [str(install / "bin/qmake.exe"), str(source / (module + ".pro")), "CONFIG+=release"]
        log = work / (module + ".log")
        with log.open("wb") as output:
            for step in (command, [str(jom), "-j", str(args.jobs)], [str(jom), "install"]):
                result = subprocess.run(step, cwd=build, env=env, stdout=output, stderr=subprocess.STDOUT)
                if result.returncode:
                    raise SystemExit(f"{module} failed with exit {result.returncode}; see {log}")
        print(f"Installed {module}; see {log}", flush=True)
    print(f"Qt SDK prefix: {install}")


if __name__ == "__main__":
    main()
