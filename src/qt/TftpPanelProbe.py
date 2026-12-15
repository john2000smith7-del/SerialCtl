"""Exercise an already opened Qt TFTP panel on an isolated 1292x726 X11 desktop."""
from ctypes import CDLL, c_int, c_uint, c_ulong, c_void_p
from hashlib import sha256
from pathlib import Path
import socket
import struct
import sys
import time

SERVER = ("127.0.0.1", 10699)


def panel_pixels(x, y, width, height, points):
    x11 = CDLL("libX11.so.6")
    x11.XOpenDisplay.restype = c_void_p
    x11.XDefaultRootWindow.restype = c_ulong
    x11.XGetImage.restype = c_void_p
    display = c_void_p(x11.XOpenDisplay(None))
    if not display:
        raise RuntimeError("X11 display unavailable")
    window = c_ulong(x11.XDefaultRootWindow(display))
    image = c_void_p(x11.XGetImage(display, window, x, y, width, height, c_ulong(-1), 2))
    if not image:
        raise RuntimeError("Could not sample the Qt tabs")
    colors = tuple(x11.XGetPixel(image, px, py) for px, py in points)
    x11.XDestroyImage(image)
    x11.XCloseDisplay(display)
    return colors


def tab_colors():
    return panel_pixels(980, 94, 223, 1, [(0, 0), (222, 0)])


def start_button():
    # Text wrapping varies with the desktop font. Locate the wide green button
    # before clicking, then reuse its position to stop the service.
    data = panel_pixels(1000, 355, 211, 185, [(x, y) for y in range(185) for x in (0, 210)])
    def green(color):
        red, g, blue = (color >> 16) & 255, (color >> 8) & 255, color & 255
        return g > red + 30 and blue < g
    rows = [y for y in range(185) if green(data[2*y]) and green(data[2*y+1])]
    assert 24 <= len(rows) <= 40 and rows[-1] - rows[0] < 40, "Expected the idle read-only TFTP button"
    return 355 + (rows[0] + rows[-1]) // 2


def click(x, y):
    x11 = CDLL("libX11.so.6")
    test = CDLL("libXtst.so.6")
    x11.XOpenDisplay.restype = c_void_p
    display = c_void_p(x11.XOpenDisplay(None))
    if not display:
        raise RuntimeError("X11 display unavailable")
    test.XTestFakeMotionEvent(display, 0, c_int(x), c_int(y), c_ulong(0))
    for pressed in (1, 0):
        test.XTestFakeButtonEvent(display, c_uint(1), pressed, c_ulong(0))
    x11.XSync(display, 0)
    x11.XCloseDisplay(display)
    time.sleep(0.4)


def request(op, name):
    return struct.pack("!H", op) + name.encode("ascii") + b"\0octet\0"


def download(expected, switch=False):
    data = bytearray()
    if switch:
        colors = tab_colors()
        assert colors[0] != colors[1], "Expected the TFTP tab to be selected"
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as client:
        client.settimeout(5)
        client.sendto(request(1, "image.bin"), SERVER)
        peer = None
        block = 1
        while True:
            packet, source = client.recvfrom(4096)
            if peer is None:
                peer = source
            opcode, number = struct.unpack("!HH", packet[:4])
            assert source == peer and source[0] == SERVER[0]
            assert opcode == 3 and number == block, (opcode, number, block)
            assert 4 <= len(packet) <= 516
            data.extend(packet[4:])
            if switch and block == 4:
                click(980, 104)  # Commands, before acknowledging this DATA block.
                assert tab_colors() == colors[::-1], "Commands tab did not become active"
                print("Switched tab before ACK 4", flush=True)
            client.sendto(struct.pack("!HH", 4, block), peer)
            if len(packet) < 516:
                break
            block += 1
    assert data == expected and block > 4
    print("PASS download", peer, block, "blocks", sha256(data).hexdigest(), flush=True)


def check(root):
    image = root / "image.bin"
    new = root / "new.bin"
    expected = image.read_bytes()
    assert len(expected) == 131101 and not new.exists()
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as available:
        available.bind(SERVER)
    button = start_button()
    click(1070, button)
    wait_for_listener(True)
    try:
        verify(expected, image, new)
    finally:
        click(1202, 104)
        click(1070, button)
    wait_for_listener(False)
    print("PASS panel stopped and released port")


def wait_for_listener(running):
    # Passive observation avoids racing the helper's own bind check.
    for _ in range(100):
        entries = Path("/proc/net/udp").read_text().splitlines()[1:]
        endpoint = f"0100007F:{SERVER[1]:04X}"
        if any(line.split()[1] == endpoint for line in entries) == running:
            return
        time.sleep(0.1)
    raise TimeoutError("Unexpected TFTP listener state")


def verify(expected, image, new):
    download(expected, switch=True)
    for name in (new.name, image.name):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as client:
            client.settimeout(5)
            client.sendto(request(2, name), SERVER)
            response, peer = client.recvfrom(4096)
            opcode, code = struct.unpack("!HH", response[:4])
            assert peer[0] == SERVER[0] and (opcode, code) == (5, 2), (name, opcode, code)
            assert not new.exists() and image.read_bytes() == expected
            print("PASS rejected WRQ", name, code, response[4:100], flush=True)
    download(expected)


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        raise SystemExit("Run without -O and pass the test-only directory")
    check(Path(sys.argv[1]))
