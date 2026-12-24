# Takes the pictures in docs/ from a board connected by USB.
# Uses the firmware's demo mode: planes are live, but the location is central
# London and the network names are made up, so nothing private is captured.
import os
import re
import sys
import time

import serial
from PIL import Image, ImageDraw
from serial.tools import list_ports

DOCS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "docs")
SIZE = 240


def connect():
    for p in list_ports.comports():
        if p.vid == 0x303A:
            s = serial.Serial()
            s.port, s.baudrate, s.timeout = p.device, 115200, 0.5
            s.dtr = s.rts = False
            s.open()
            return s
    sys.exit("Can't find the board. Check the USB cable, then run this again.")


s = connect()


def send(command, wait=0.4):
    s.reset_input_buffer()
    s.write((command + "\n").encode())
    time.sleep(wait)
    return s.read(s.in_waiting).decode(errors="replace")


def status(name):
    for _ in range(5):
        m = re.search(rf"\b{name}=(-?\d+)", send("status", 0.5))
        if m:
            return int(m[1])
    sys.exit("The board isn't answering.")


def wait_for(name, test, seconds):
    end = time.time() + seconds
    while time.time() < end:
        if test(status(name)):
            return True
    return False


def capture():
    rows = {}
    for _ in range(6):  # a line is occasionally lost, so fill the gaps
        s.reset_input_buffer()
        s.write(b"shot\n")
        end = time.time() + 6
        while time.time() < end:
            line = s.readline().strip()
            if line == b"END":
                break
            if len(line) == 964 and line[:3].isdigit():
                try:
                    rows.setdefault(int(line[:3]), bytes.fromhex(line[4:].decode()))
                except ValueError:
                    pass
        if len(rows) == SIZE:
            break
    else:
        sys.exit("The picture did not arrive whole. Run this again.")
    im = Image.new("RGB", (SIZE, SIZE))
    px = im.load()
    for y, r in rows.items():
        for x in range(SIZE):
            c = r[2 * x] << 8 | r[2 * x + 1]
            px[x, y] = (c >> 11) * 255 // 31, (c >> 5 & 63) * 255 // 63, (c & 31) * 255 // 31
    mask = Image.new("L", (SIZE * 4, SIZE * 4), 0)
    ImageDraw.Draw(mask).ellipse((0, 0, SIZE * 4 - 1, SIZE * 4 - 1), fill=255)
    im.putalpha(mask.resize((SIZE, SIZE)))
    return im


def save(name):
    im = capture()
    im.save(os.path.join(DOCS, name + ".png"), optimize=True)
    print("saved", name)


def screen(n):
    while status("screen") != n:
        send("next")


def zoom(km):
    while (now := status("range")) != km:
        send("zoom+" if now > km else "zoom-")


os.makedirs(DOCS, exist_ok=True)
screen(0)
before = status("range")
try:
    if "DEMO" not in send("demo on"):
        sys.exit("This firmware has no demo mode. Upload the current version first.")
    send("alertkm 0")  # no alert in the ordinary pictures; not saved
    zoom(25)
    if not wait_for("flights", lambda n: n > 0, 60) or not wait_for("shown", lambda n: n > 0, 60):
        sys.exit("No planes arrived. Check the board's Wi-Fi.")
    wait_for("route", lambda n: n == 1, 20)
    save("radar")
    zoom(100)
    time.sleep(5)
    save("radar-wide")
    zoom(25)
    screen(1)
    time.sleep(14)  # let the routes load
    save("nearby")
    screen(2)
    wait_for("route", lambda n: n == 1, 20)
    save("details")
    screen(0)
    send("alertkm 4.8")
    if wait_for("over", lambda n: n == 1, 90):
        save("overhead")
    else:
        print("no plane came overhead, so overhead.png was not taken")
    send("alertkm 0")
    screen(3)
    save("wifi")
    send("tap 0 35")
    wait_for("wstep", lambda n: n == 2, 20)
    save("wifi-networks")
    send("tap 0 50")  # the fourth, a made-up network that needs a password
    for x, y in ((-55, 36), (-11, -28), (0, 4), (33, -28)):
        send(f"tap {x} {y}", 0.2)
    save("wifi-password")
    send("tap 0 99")
finally:
    screen(0)
    zoom(before)
    send("demo off")  # restarts with the real settings
