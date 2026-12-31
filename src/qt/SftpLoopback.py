"""Opt-in SFTP bridge smoke test. Use a disposable Wine prefix or Windows user."""
import json
import os
from pathlib import Path
import secrets
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

import paramiko as ssh


class Login(ssh.ServerInterface):
    def __init__(self, secret):
        self.secret = secret
        self.probe = threading.Event()

    def check_auth_password(self, user, password):
        if user == "fixture" and password == self.secret:
            return ssh.AUTH_SUCCESSFUL
        return ssh.AUTH_FAILED

    def get_allowed_auths(self, username):
        return "password"

    def check_channel_request(self, kind, number):
        return ssh.OPEN_SUCCEEDED

    def check_channel_pty_request(self, *args):
        return True

    def check_channel_shell_request(self, channel):
        return True

    def check_channel_exec_request(self, channel, command):
        self.probe.set()
        return True


class SlowFile(ssh.SFTPHandle):
    def read(self, offset, length):
        time.sleep(0.03)
        return super().read(offset, length)


def status(fn):
    def call(*args):
        try:
            return fn(*args)
        except OSError as error:
            return ssh.SFTPServer.convert_errno(error.errno)
    return call


class Files(ssh.SFTPServerInterface):
    def __init__(self, server, root):
        super().__init__(server)
        self.root = root

    def path(self, name):
        path = (self.root / name.lstrip("/")).resolve()
        if not path.is_relative_to(self.root):
            raise PermissionError(13, "Outside fixture")
        return path

    @status
    def list_folder(self, name):
        return [ssh.SFTPAttributes.from_stat(p.stat(), p.name) for p in self.path(name).iterdir()]

    @status
    def stat(self, name):
        return ssh.SFTPAttributes.from_stat(self.path(name).stat())

    lstat = stat

    @status
    def open(self, name, flags, attrs):
        fd = os.open(self.path(name), flags | getattr(os, "O_BINARY", 0), 0o600)
        handle = SlowFile(flags)
        handle.readfile = handle.writefile = os.fdopen(fd, "wb" if flags & os.O_WRONLY else "rb")
        return handle

    @status
    def chattr(self, name, attrs):
        if attrs.st_mode is None:
            return ssh.SFTP_OP_UNSUPPORTED
        self.path(name).chmod(attrs.st_mode & 0o777)
        return ssh.SFTP_OK

    @status
    def mkdir(self, name, attrs):
        self.path(name).mkdir()
        return ssh.SFTP_OK

    @status
    def rmdir(self, name):
        self.path(name).rmdir()
        return ssh.SFTP_OK

    @status
    def remove(self, name):
        self.path(name).unlink()
        return ssh.SFTP_OK

    @status
    def rename(self, src, dst):
        if self.path(dst).exists():
            return ssh.SFTP_FAILURE
        self.path(src).rename(self.path(dst))
        return ssh.SFTP_OK


def serve(sock, root, secret):
    key = ssh.RSAKey.generate(2048)

    def handle(client):
        login = Login(secret)
        with ssh.Transport(client) as transport:
            transport.add_server_key(key)
            transport.set_subsystem_handler("sftp", ssh.SFTPServer, Files, root)
            try:
                transport.start_server(server=login)
                channel = transport.accept(10)
                while channel and not channel.closed:
                    if login.probe.wait(0.05):
                        channel.send_exit_status(0)
                        channel.shutdown_write()
                        channel.close()
                        time.sleep(0.2)
                        break
                # Let the client finish its SSH disconnect after the channel close.
                if channel and transport.is_active():
                    transport.join(timeout=2)
            except (EOFError, OSError):
                pass

    while True:
        try:
            client, _ = sock.accept()
        except OSError:
            return
        threading.Thread(target=handle, args=(client,), daemon=True).start()


def exercise(proc, secret, local, remote):
    def path(name):
        filename = str(local / name)
        return filename if os.name == "nt" else "Z:" + filename.replace("/", "\\")

    proc.stdin.write(struct.pack("<I", len(secret)) + secret.encode())
    proc.stdin.flush()
    response = proc.stderr.readline().strip()
    assert response == b"CONNECTED", response
    state = {"path": "."}

    def send(op, **args):
        payload = json.dumps({"op": op, "path": state["path"], **args}).encode()
        proc.stdin.write(struct.pack("<II", 0xfffffff7, len(payload)) + payload)
        proc.stdin.flush()
        line = proc.stderr.readline()
        assert line.startswith(b"SFTP "), line[:200]
        state.update(json.loads(line[5:]))

    def project(op, token, target=""):
        payload = json.dumps(dict(op=op, token=token, target=target)).encode()
        proc.stdin.write(struct.pack("<II", 0xfffffff7, len(payload)) + payload)
        proc.stdin.flush()
        line = proc.stderr.readline()
        assert line.startswith(b"PROJECT "), line[:200]
        result = json.loads(line[8:])
        assert result["token"] == token
        return result

    def run(op, **args):
        send(op, **args)
        while state["active"] or state["busy"]:
            time.sleep(0.1)
            send("poll")
        assert not state["error"], state["error"]
        print("PASS", op)

    run("list")
    assert "中文.txt" in [row["name"] for row in state["files"]]
    assert state["crumbs"] == [{"label":"/","path":"/"}]
    run("sort", number=1)
    order = state["ascending"]
    run("sort", number=1)
    assert state["sortColumn"] == 1 and state["ascending"] != order
    run("mkdir", target="new")
    run("rename", name="new", target="renamed")
    panel_before = dict(state)
    assert project("projectList", 1, "relative").get("error")
    assert project("projectList", 2, "/")["pending"]
    time.sleep(0.4)
    assert project("projectPoll", 1).get("error")
    assert project("projectCancel", 1).get("error")
    while (listing := project("projectPoll", 2)).get("pending"):
        time.sleep(0.1)
    assert listing["children"] == ["/renamed"] and listing["path"] == "/"
    assert project("projectList", 3, "/renamed")["pending"]
    while (listing := project("projectPoll", 3)).get("pending"):
        time.sleep(0.1)
    assert listing["children"] == [] and listing["path"] == "/renamed"
    send("poll")
    assert state == panel_before, (state, panel_before)
    assert project("projectList", 4)["pending"]
    project("projectCancel", 4)
    print("PASS independent project browse, stale poll, cancellation and panel isolation")
    for invalid in ["relative", "folder/file", "/path\ninvalid", "/path\x1a", "/path\0invalid"]:
        send("navigate", target=invalid)
        assert state["error"] and state["path"] == "/"
    run("navigate", target="~/renamed")
    assert state["path"] == "/renamed" and not state["follow"]
    send("navigate", target="/", path="/stale")
    assert state["error"] and state["path"] == "/renamed"
    run("navigate", target="~")
    assert state["path"] == "/"
    run("navigate", target="/renamed")
    run("navigate", target="/")
    run("open", name="renamed")
    assert state["path"] == "/renamed"
    run("up")
    assert not state["follow"]
    run("observe", prompt="fixture@host:~/renamed$")
    assert state["path"] == "/"
    run("follow", enabled=True)
    assert state["path"] == "/renamed"
    run("observe", osc="/", prompt="fixture@host:~/renamed$")
    assert state["path"] == "/"
    run("delete", name="renamed")
    assert not (remote / "renamed").exists()
    name = "sample data.bin"
    data = bytes(range(256)) * 100
    (local / name).write_bytes(data)
    run("upload", local=path(name))
    assert (remote / name).read_bytes() == data
    (local / name).write_bytes(b"replacement")
    send("upload", local=path(name))
    assert state["error"] and (remote / name).read_bytes() == data
    run("download", name=name, local=path("copy.bin"))
    assert (local / "copy.bin").read_bytes() == data
    send("download", name="slow.bin", local=path("partial.bin"))
    number = state["tasks"][-1]["number"]
    time.sleep(0.65)
    run("cancel", number=number)
    assert state["tasks"][-1]["state"] == 4 and not (local / "partial.bin").exists()
    send("retry", number=number)
    assert state["active"] and project("projectList", 5, "/")["pending"]
    while (listing := project("projectPoll", 5)).get("pending"):
        time.sleep(0.1)
    assert listing["path"] == "/"
    run("poll")
    assert state["tasks"][-1]["state"] == 2
    print("PASS independent project listing during download retry")
    assert (local / "partial.bin").read_bytes() == (remote / "slow.bin").read_bytes()
    (local / "existing.bin").write_bytes(b"keep")
    send("downloads", items=[dict(name="slow.bin", local=path("existing.bin"), replace=True)])
    task = state["tasks"][-1]
    assert task["replace"] and task["target"] == path("existing.bin")
    number = task["number"]
    time.sleep(0.65)
    run("cancel", number=number)
    for target in ["", path("other.bin")]:
        send("retry", number=number, confirmedTarget=target)
        assert state["error"] and state["tasks"][-1]["state"] == 4
        assert (local / "existing.bin").read_bytes() == b"keep"
    run("retry", number=number, confirmedTarget=task["target"])
    assert (local / "existing.bin").read_bytes() == (remote / "slow.bin").read_bytes()
    print("PASS overwrite retry requires matching target")
    run("mkdir", target="samples")
    batch = ["one.txt", "二 号.txt"]
    for name in batch:
        (local / name).write_bytes(name.encode())
    send("uploads", folder="samples", items=[dict(local=path(n), name=n) for n in batch])
    run("observe", osc="/samples")
    assert state["path"] == "/samples"
    for name in batch:
        assert (remote / "samples" / name).read_bytes() == name.encode()
    run("list")
    send("remove", path="/", items=[dict(name=batch[0])])
    assert state["error"] and (remote / "samples" / batch[0]).exists()
    assert [p["path"] for p in state["crumbs"]] == ["/", "/samples"]
    if os.name != "nt":
        items = [dict(name=n) for n in batch]
        run("chmod", items=items, mode="640")
        assert all((remote / "samples" / n).stat().st_mode & 0o777 == 0o640 for n in batch)
        send("chmod", path="/stale", items=items, mode="600")
        assert state["error"]
        send("chmod", items=items+[dict(name="missing")], mode="600")
        assert state["error"]
        send("chmod", items=items, mode="888")
        while state["busy"]:
            time.sleep(0.1)
            send("poll")
        assert state["error"]
        assert all((remote / "samples" / n).stat().st_mode & 0o777 == 0o640 for n in batch)
        print("PASS rejected stale, missing and invalid mode requests")
    run("downloads", items=[dict(name=n, local=path("copy-" + n)) for n in batch])
    for name in batch:
        assert (local / ("copy-" + name)).read_bytes() == name.encode()
    send("remove", items=[dict(name=batch[0]), dict(name="unknown")])
    assert state["error"] and (remote / "samples" / batch[0]).exists()
    run("remove", items=[dict(name=n) for n in batch])
    assert not list((remote / "samples").iterdir())
    send("observe", osc="/not-present")
    for _ in range(80):
        if not state["busy"]:
            break
        time.sleep(0.1)
        send("poll")
    assert not state["busy"] and state["error"] and state["path"] == "/samples"
    send("observe", osc="/not-present")
    assert not state["busy"]
    run("observe", osc="/")
    assert state["path"] == "/"
    run("clear")
    assert not state["tasks"]


def main(helper, session_test=None):
    with tempfile.TemporaryDirectory() as temp, socket.create_server(("127.0.0.1", 0)) as sock:
        local = Path(temp).resolve()
        remote = local / "remote"
        remote.mkdir()
        (remote / "中文.txt").write_text("sample")
        (remote / "slow.bin").write_bytes(bytes(4 * 1024 * 1024))
        secret = secrets.token_hex(16)
        threading.Thread(target=serve, args=(sock, remote, secret), daemon=True).start()
        if session_test:
            (remote / "project" / "release").mkdir(parents=True)
            subprocess.run([str(Path(session_test).resolve()), "--sftp-project", str(sock.getsockname()[1])],
                           input=secret.encode()+b"\n", check=True, timeout=55)
            return
        cmd = [] if os.name == "nt" else [os.environ["SERIALCTL_WINE"]]
        cmd += [str(Path(helper).resolve()), "--ssh", "127.0.0.1", str(sock.getsockname()[1]),
                "fixture", "80", "24", "0"]
        with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL,
                              stderr=subprocess.PIPE) as proc:
            timer = threading.Timer(90, proc.kill)
            timer.start()
            try:
                exercise(proc, secret, local, remote)
                proc.stdin.close()
                assert proc.wait(timeout=10) == 0
            finally:
                timer.cancel()
                if proc.poll() is None:
                    proc.kill()


if __name__ == "__main__":
    main(*sys.argv[1:])
