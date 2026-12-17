"""Stage an unsigned Qt 5 Windows candidate, or check compiled assets during CTest."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import runpy
import shutil
import struct
import subprocess
import tempfile
import xml.etree.ElementTree as ET
import zipfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PROGRAMS = ("serialctl-qt.exe", "serialctl-telnet.exe", "serialctl-power.exe", "serialctl-ai.exe")
STATIC_PROGRAMS = PROGRAMS[:1]
PUTTY = ("plink.exe", "psftp.exe")
REQUIRED = ("Qt5Core.dll", "Qt5Gui.dll", "Qt5Widgets.dll", "Qt5Network.dll", "Qt5Qml.dll",
            "Qt5Quick.dll", "Qt5QuickControls2.dll", "platforms/qwindows.dll", "QtQuick.2/qmldir",
            "QtQuick/Window.2/qmldir", "QtQuick/Controls.2/qmldir", "QtQuick/Templates.2/qmldir")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def inventory():
    items = {}
    for name in ("Resources.qrc", "Pets.qrc"):
        for group in ET.parse(HERE / name).getroot():
            for entry in group.findall("file"):
                path = (HERE / entry.text).resolve()
                key = ":" + group.get("prefix").rstrip("/") + "/" + entry.get("alias", entry.text)
                if key in items or not path.stat().st_size:
                    raise ValueError(key)
                items[key] = digest(path)
    required = {":/qml/" + p.name for p in (HERE / "qml").glob("*.qml")}
    required.update(":/pets/" + p.name for p in (ROOT / "src/app/assets").glob("ai-pet*.png"))
    required.update(":/art/" + name + ".png" for name in
                    ("toolbar", "toolbar-dark", "utilities", "tree", "holly", "garland"))
    if required - items.keys():
        raise ValueError("Unregistered assets: " + str(required - items.keys()))
    return items


def write_json(path, data):
    path.write_bytes(json.dumps(data, sort_keys=True, indent=2).encode() + b"\n")


def probe_environment(exe, packaged):
    env = os.environ.copy()
    env.pop("SERIALCTL_PET_PACKS_DIR", None)
    env["QML_DISABLE_DISK_CACHE"] = "1"
    if packaged:
        for key in list(env):
            if key.startswith(("QT_", "QML2_", "QML_IMPORT", "QTQUICK")):
                del env[key]
        env["PATH"] = os.pathsep.join([str(exe.parent), os.environ["SystemRoot"] + r"\System32",
                                       os.environ["SystemRoot"]])
    elif os.name != "nt":
        env["QT_QPA_PLATFORM"] = "offscreen"
    return env


def probe(exe, manifest, *, packaged=False, expected=0):
    result = subprocess.run([str(exe), "--verify-qt-resources", str(manifest)],
                            env=probe_environment(exe, packaged), cwd=manifest.parent, timeout=45)
    if result.returncode != expected:
        raise RuntimeError(f"Resource check returned {result.returncode}, expected {expected}")


def probe_startup(exe, data, platform):
    env = probe_environment(exe, True)
    env["QT_QPA_PLATFORM"] = platform
    env["QT_FORCE_STDERR_LOGGING"] = "1"
    subprocess.run([str(exe), "--verify-qt-startup", "--data-dir", str(data)],
                   env=env, cwd=exe.parent, timeout=25, check=True)


def check_static_layout(build, scratch):
    if os.name != "nt":
        raise RuntimeError("Windows is required for the static layout probe")
    scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="static-layout-", dir=scratch) as work:
        stage = Path(work)
        exe = stage / "serialctl.exe"
        shutil.copyfile(build / STATIC_PROGRAMS[0], exe)
        shutil.copyfile(ROOT / "VERSION", stage / "VERSION")
        for name in PUTTY:
            shutil.copyfile(build / name, stage / name)
        policy = runpy.run_path(str(ROOT / "tools/new_update_feed.py"))
        findings = legacy_layout_findings({path.name: path.stat().st_size for path in stage.iterdir()}, policy)
        if not valid_legacy_layout(findings):
            raise ValueError(findings)
        # A colocated qt.conf overrides the SDK prefix compiled into the static Qt library.
        (stage / "qt.conf").write_text("[Paths]\nPrefix=.\nPlugins=.\nQml2Imports=.\n", encoding="ascii")
        manifest = stage / "embedded.json"
        write_json(manifest, inventory())
        probe(exe, manifest, packaged=True)
        probe_startup(exe, stage / "data", "offscreen")
        print("PASS static resource inventory and first frame without an SDK on PATH or a deployed QML/plugin tree")


def legacy_layout_findings(files, policy):
    allowed = set(policy["ALLOWED_FILES"])
    required = set(policy["REQUIRED_FILES"])
    return {
        "missing_required": sorted(required - files.keys()),
        "not_in_update_allowlist": sorted(files.keys() - allowed),
        "invalid_file_sizes": sorted(name for name, size in files.items()
                                     if not 0 < size <= policy["MAX_FILE_BYTES"]),
        "total_bytes": sum(files.values()),
        "total_limit_bytes": policy["MAX_TOTAL_BYTES"],
    }


def valid_legacy_layout(findings):
    return not (findings["missing_required"] or findings["not_in_update_allowlist"] or
                findings["invalid_file_sizes"] or findings["total_bytes"] > findings["total_limit_bytes"])


def check_legacy_runtime(build, static_layout=False):
    """Inspect the actual runtime files; do not construct a feed or modify a binary."""
    policy = runpy.run_path(str(ROOT / "tools/new_update_feed.py"))
    programs = STATIC_PROGRAMS if static_layout else PROGRAMS
    runtime = {name: (build / name).stat().st_size for name in programs + PUTTY}
    findings = legacy_layout_findings(runtime, policy)
    # Measure the remaining layout differences without changing the old policy.
    projected = dict(runtime)
    projected["serialctl.exe"] = projected.pop("serialctl-qt.exe")
    projected["VERSION"] = (ROOT / "VERSION").stat().st_size
    renamed = legacy_layout_findings(projected, policy)
    print(json.dumps({"scope": "unsigned runtime file inventory only", "static_layout": static_layout,
                      "actual": findings, "with_legacy_root_name_and_version": renamed}, indent=2))
    return valid_legacy_layout(renamed if static_layout else findings)


def architecture(path):
    with path.open("rb") as stream:
        if stream.read(2) != b"MZ":
            raise ValueError(path)
        stream.seek(60)
        stream.seek(struct.unpack("<I", stream.read(4))[0])
        if stream.read(4) != b"PE\0\0":
            raise ValueError(path)
        return {0x8664: "x64", 0x14C: "x86"}[struct.unpack("<H", stream.read(2))[0]]


def copy_dependencies(build, stage, arch):
    dependencies = json.loads((ROOT / "third_party/manifest.json").read_text(encoding="utf-8"))
    hashes = {f["path"]: f["sha256"] for d in dependencies["dependencies"] for f in d["files"]}
    for name in PUTTY:
        path = build / name
        if digest(path) != hashes[f"third_party/putty/prebuilt/{arch}/{name}"]:
            raise ValueError(f"Unexpected PuTTY build: {path}")
        shutil.copyfile(path, stage / name)
    shutil.copyfile(ROOT / "LICENSE", stage / "LICENSE")
    for name in ("putty/LICENCE", "tftpd32/LICENSE", "json/LICENSE"):
        relative = "third_party/" + name
        if digest(ROOT / relative) != hashes[relative]:
            raise ValueError(relative)
        shutil.copyfile(ROOT / relative, stage / ("LICENSE-" + name.split("/")[0] + ".txt"))


def write_archive(stage, archive):
    files = sorted(p for p in stage.rglob("*") if p.is_file())
    hashes = {p.relative_to(stage).as_posix(): digest(p) for p in files}
    write_json(stage / "sha256.json", hashes)
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as bundle:
        for relative in [*hashes, "sha256.json"]:
            bundle.write(stage / relative, relative)
    with zipfile.ZipFile(archive) as bundle:
        for relative, value in hashes.items():
            if hashlib.sha256(bundle.read(relative)).hexdigest() != value:
                raise ValueError(relative)


def package(build, deploy, output):
    if os.name != "nt":
        raise RuntimeError("Windows Qt runtime required for packaging")
    version = dict(line.split("=", 1) for line in (ROOT / "VERSION").read_text().splitlines())["CPP_VERSION"]
    arch = architecture(build / PROGRAMS[0])
    output.mkdir(parents=True, exist_ok=True)
    name = f"SerialCtl-Qt-{version}-{arch}-unsigned.zip"
    with tempfile.TemporaryDirectory(dir=output) as work:
        stage = Path(work) / "app"
        stage.mkdir()
        for program in PROGRAMS:
            if architecture(build / program) != arch:
                raise ValueError(f"Architecture mismatch: {program}")
            shutil.copyfile(build / program, stage / program)
        copy_dependencies(build, stage, arch)
        exe = stage / PROGRAMS[0]
        deploy_env = os.environ.copy()
        deploy_env["PATH"] = str(deploy.parent) + os.pathsep + deploy_env["PATH"]
        subprocess.run([str(deploy), "--release", "--compiler-runtime", "--qmldir", str(HERE / "qml"),
                        str(exe)], check=True, cwd=stage, env=deploy_env)
        for relative in PROGRAMS + PUTTY + REQUIRED:
            if not (stage / relative).stat().st_size:
                raise ValueError(relative)
        (stage / "qt.conf").write_text("[Paths]\nPrefix=.\nPlugins=.\nQml2Imports=.\n", encoding="ascii")
        assets = stage / "embedded.json"
        write_json(assets, inventory())
        probe(exe, assets, packaged=True)
        probe_startup(exe, Path(work) / "startup-data", "windows")
        archive = Path(work) / name
        write_archive(stage, archive)
        archive.replace(output / name)
        print(name, digest(output / name))


def check(exe):
    policy = runpy.run_path(str(ROOT / "tools/new_update_feed.py"))
    baseline = {name: 1 for name in policy["REQUIRED_FILES"]}
    assert not legacy_layout_findings(baseline, policy)["missing_required"]
    invalid = legacy_layout_findings({"serialctl-qt.exe": 1, "serialctl-ai.exe": 0}, policy)
    assert "serialctl.exe" in invalid["missing_required"]
    assert invalid["not_in_update_allowlist"] == ["serialctl-ai.exe", "serialctl-qt.exe"]
    assert invalid["invalid_file_sizes"] == ["serialctl-ai.exe"]
    with tempfile.TemporaryDirectory() as work:
        manifest = Path(work) / "embedded.json"
        data = inventory()
        write_json(manifest, data)
        probe(exe, manifest)
        data[":/art/tree.png"] = "0" * 64
        write_json(manifest, data)
        probe(exe, manifest, expected=13)
        data = inventory()
        del data[":/pets/ai-pet-red-cat.png"]
        write_json(manifest, data)
        probe(exe, manifest, expected=13)
        data = inventory()
        data[":/qml/Missing.qml"] = "1" * 64
        write_json(manifest, data)
        probe(exe, manifest, expected=15)
        print("PASS compiled QML, PNG decoding and resource inventory")
        for arch in ("x86", "x64"):
            folder = Path(work) / arch
            folder.mkdir()
            copy_dependencies(ROOT / "third_party/putty/prebuilt" / arch, folder, arch)
            for name in PUTTY:
                if architecture(folder / name) != arch:
                    raise ValueError(name)
            write_archive(folder, Path(work) / (arch + ".zip"))
        print("PASS PuTTY architectures, license hashes and archive readback")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--check", type=Path)
    parser.add_argument("--build", type=Path)
    parser.add_argument("--deploy", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--check-static-layout", type=Path, metavar="BUILD_DIR")
    parser.add_argument("--check-legacy-runtime", type=Path, metavar="BUILD_DIR")
    parser.add_argument("--static-layout", action="store_true", help="check the static runtime projected onto the legacy root name and VERSION")
    parser.add_argument("--check-deployed-startup", type=Path, metavar="DEPLOYED_DIR")
    parser.add_argument("--scratch", type=Path)
    args = parser.parse_args()
    if args.check:
        check(args.check.resolve())
    elif args.check_legacy_runtime:
        raise SystemExit(0 if check_legacy_runtime(args.check_legacy_runtime.resolve(), args.static_layout) else 1)
    elif args.check_static_layout and args.scratch:
        check_static_layout(args.check_static_layout.resolve(), args.scratch.resolve())
    elif args.check_deployed_startup and args.scratch:
        if os.name != "nt":
            parser.error("the deployed Windows startup probe requires Windows")
        deploy = args.check_deployed_startup.resolve()
        scratch = args.scratch.resolve()
        scratch.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="windows-first-frame-", dir=scratch) as data:
            probe_startup(deploy / PROGRAMS[0], Path(data), "windows")
        print("PASS deployed Windows Qt startup and first frame")
    elif args.build and args.deploy and args.output:
        package(args.build.resolve(), args.deploy.resolve(), args.output.resolve())
    else:
        parser.error("Supply --check EXE, --check-legacy-runtime DIR, --check-static-layout DIR --scratch DIR, "
                     "--check-deployed-startup DIR --scratch DIR, or --build DIR --deploy WINDEPLOYQT --output DIR")
