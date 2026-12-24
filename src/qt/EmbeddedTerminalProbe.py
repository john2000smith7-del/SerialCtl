"""Run existing Qt controller regressions with only the static release executables."""
import os
import concurrent.futures
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import sys
import tempfile


def check_tftp(launcher, root, env):
    directory = root / "tftp"
    directory.mkdir()
    fixture = b"serialctl embedded tftp\x00\xff"
    (directory / "test.bin").write_bytes(fixture)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.bind(("127.0.0.1", 0))
        address = probe.getsockname()
    args = [str(launcher), "--serialctl-terminal-worker", "--tftp",
            str(directory), address[0], str(address[1])]
    server = subprocess.Popen(args, cwd=root, env=env, stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        with concurrent.futures.ThreadPoolExecutor(max_workers=1) as executor:
            ready = executor.submit(server.stdout.readline)
            try:
                assert ready.result(timeout=8).strip() == b"READY"
            except concurrent.futures.TimeoutError:
                server.kill()
                raise
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as client:
            client.settimeout(5)
            client.sendto(b"\x00\x01test.bin\x00octet\x00", address)
            packet, peer = client.recvfrom(1024)
            assert packet == b"\x00\x03\x00\x01" + fixture, packet
            client.sendto(b"\x00\x04\x00\x01", peer)
            # Standard read/write mode (SecurityLevel=1) allows upload inside the configured directory
            uploaded = b"uploaded via tftp\x00\xab"
            client.sendto(b"\x00\x02new.bin\x00octet\x00", address)
            ack0, upload_peer = client.recvfrom(1024)
            assert ack0 == b"\x00\x04\x00\x00", ack0
            client.sendto(b"\x00\x03\x00\x01" + uploaded, upload_peer)
            ack1, _ = client.recvfrom(1024)
            assert ack1 == b"\x00\x04\x00\x01", ack1
            # Path traversal outside BaseDirectory must still be rejected with TFTP ERROR (opcode 5)
            client.sendto(b"\x00\x02../escape.bin\x00octet\x00", address)
            err_pkt, _ = client.recvfrom(1024)
            assert struct.unpack("!H", err_pkt[:2])[0] == 5, err_pkt
        assert (directory / "test.bin").read_bytes() == fixture
        assert (directory / "new.bin").read_bytes() == uploaded
        assert not (root / "escape.bin").exists()
        server.stdin.close()
        assert server.wait(timeout=8) == 0
        print("PASS embedded TFTP downloads, uploads inside directory, and rejects path traversal")
    finally:
        if server.poll() is None:
            try:
                server.stdin.close()
                server.wait(timeout=5)
            except Exception:
                server.kill()
                server.wait()


exe, *tests = (Path(arg).resolve() for arg in sys.argv[1:])
with tempfile.TemporaryDirectory(prefix="qt-embedded-terminal-") as work:
    root = Path(work)
    launcher = root / "serialctl.exe"
    shutil.copyfile(exe, launcher)
    for name in ("plink.exe", "psftp.exe"):
        shutil.copyfile(exe.with_name(name), root / name)
    env = dict(os.environ, TEMP=work, TMP=work, LOCALAPPDATA=work, APPDATA=work,
               QML_DISABLE_DISK_CACHE="1", QT_FORCE_STDERR_LOGGING="1")
    for test in tests:
        program = root / test.name
        shutil.copyfile(test, program)
        subprocess.run([str(program), str(launcher)], cwd=root, env=env, check=True, timeout=55)
    check_tftp(launcher, root, env)
