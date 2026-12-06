"""Loopback-only SSH server for an isolated interactive plink regression."""
import socket
import sys
import threading
from pathlib import Path

import paramiko


class Server(paramiko.ServerInterface):
    def __init__(self):
        self.shell = threading.Event()

    def get_allowed_auths(self, username):
        return "password"

    def check_auth_password(self, username, password):
        if username == "fixture" and password == "secret":
            return paramiko.AUTH_SUCCESSFUL
        return paramiko.AUTH_FAILED

    def check_channel_request(self, kind, channel_id):
        return paramiko.OPEN_SUCCEEDED if kind == "session" else paramiko.OPEN_FAILED_ADMINISTRATIVELY_PROHIBITED

    def check_channel_pty_request(self, channel, *args):
        return True

    def check_channel_shell_request(self, channel):
        self.shell.set()
        return True


def serve_connection(client, key):
    transport = paramiko.Transport(client)
    try:
        transport.add_server_key(key)
        server = Server()
        transport.start_server(server=server)
        channel = transport.accept(15)
        if channel and server.shell.wait(10):
            channel.send(b"fixture-ready\r\n")
            while channel.recv(4096):
                pass
    except (EOFError, OSError, paramiko.SSHException):
        pass
    finally:
        transport.close()


key = paramiko.RSAKey.generate(2048)
with socket.socket() as listener:
    listener.bind(("127.0.0.1", 0))
    listener.listen(8)
    listener.settimeout(30)
    Path(sys.argv[1]).write_text(str(listener.getsockname()[1]), encoding="ascii")
    try:
        while True:
            client, _ = listener.accept()
            threading.Thread(target=serve_connection, args=(client, key), daemon=True).start()
    except socket.timeout:
        pass
