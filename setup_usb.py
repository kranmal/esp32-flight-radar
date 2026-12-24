# Sets the flight radar's Wi-Fi and location over the USB cable.
# The password is typed here, hidden, and goes only to the board.
import getpass
import json
import sys
import time

import serial
from serial.tools import list_ports


def find_board():
    for p in list_ports.comports():
        if p.vid == 0x303A:
            return p.device
    sys.exit("Can't find the board. Check the USB cable, then run this again.")


def connect():
    s = serial.Serial()
    s.port, s.baudrate, s.timeout, s.write_timeout = find_board(), 115200, 0.3, 3
    s.dtr = s.rts = False
    try:
        s.open()
    except serial.SerialException:
        sys.exit("The board's USB port is busy. Close anything else using it, then run this again.")
    return s


def ask(s, command, prefix, wait):
    """Send a command and return the JSON that follows `prefix`, or None."""
    s.reset_input_buffer()
    data = (command + "\n").encode()
    for i in range(0, len(data), 64):  # the board's input buffer is small
        s.write(data[i:i + 64])
        time.sleep(0.03)
    end = time.time() + wait
    line = ""
    while time.time() < end:
        line += s.readline().decode(errors="replace")
        if not line.endswith("\n"):
            continue
        at = line.find(prefix)  # start-up messages can share the line
        if at >= 0:
            try:
                return json.loads(line[at + len(prefix):])
            except ValueError:
                pass
        line = ""
    return None


def get_info(s, tries=4):
    for _ in range(tries):
        info = ask(s, "info", "INFO ", 2)
        if info is not None:
            return info
    return None


def main():
    s = connect()
    info = get_info(s)
    if info and "--night" in sys.argv:
        hours = sys.argv[-1]
        if ask(s, "night " + hours, "NIGHT ", 3) is None:
            sys.exit("Use hours such as --night 22-7, or --night off.")
        print("Night mode is now", hours)
        return
    if info and "--alert" in sys.argv:
        state = sys.argv[-1]
        if state not in ("on", "off") or ask(s, "alert " + state, "ALERT ", 3) is None:
            sys.exit("Use --alert on or --alert off.")
        print("Overhead alert is now", state)
        return
    if info is None:
        sys.exit("The board isn't answering. Unplug it, plug it back in, then run this again.")
    if not info["setup"]:
        print("Switching the board to setup...")
        s.write(b"setup\n")
        time.sleep(7)
        info = get_info(s) or sys.exit("The board didn't restart. Unplug it, plug it back in, and try again.")
    if "--check" in sys.argv:
        print("Board ready.", len(info["networks"]), "networks, location saved:", info["located"])
        return

    names = info["networks"]
    print("\nWi-Fi networks the board can see:\n")
    for i, name in enumerate(names, 1):
        print(f"  {i}. {name}")
    print("  0. Type another name\n")
    while True:
        pick = input("Number of your Wi-Fi: ").strip()
        if pick.isdigit() and int(pick) <= len(names):
            break
        print("Enter one of the numbers above.")
    ssid = names[int(pick) - 1] if int(pick) else input("Wi-Fi name: ").strip()
    if not ssid:
        sys.exit("No Wi-Fi name entered. Nothing was changed.")
    password = getpass.getpass("Wi-Fi password (stays hidden, or Enter to keep the saved one): ")

    keep = ", or Enter to keep the saved one" if info["located"] else ""
    place = ""
    while not place:
        place = input(f"Town, or latitude,longitude{keep}: ").strip()
        if not place and info["located"]:
            break
    units = input("Units: 1 = km and km/h, 2 = miles and mph [Enter to keep current]: ").strip()

    night = input(f"Night mode hours, such as 22-7, or off [Enter to keep {info['night']}]: ").strip()

    data = {"ssid": ssid, "pass": password, "place": place}
    if night:
        data["night"] = night
    alert = input("Ring when a plane is within 3 miles? y or n [Enter to keep current]: ").strip().lower()
    if alert in ("y", "n"):
        data["alert"] = alert == "y"
    if units in ("1", "2"):
        data["units"] = int(units) - 1
    if ask(s, "save " + json.dumps(data), "SAVED ", 4) is None:
        sys.exit("The board didn't confirm the save. Run this again.")
    print("\nSaved. The board is restarting and joining your Wi-Fi...")

    time.sleep(4)
    last = ""
    end = time.time() + 60
    while time.time() < end:
        state = ask(s, "info", "INFO ", 2)
        if state and state["ready"]:
            print("Connected. Your flight radar is running.")
            return
        text = state["status"] if state else ""
        if text and text != last:
            print(" ", text)
            last = text
        time.sleep(1.5)
    print("\nIt hasn't loaded yet. Last message:", last or "none", "\nCheck the password, then run this again.")


try:
    main()
except (KeyboardInterrupt, EOFError):
    print("\nStopped.")
except serial.SerialException:
    print("\nLost the USB connection. Unplug the board, plug it back in, then run this again.")
