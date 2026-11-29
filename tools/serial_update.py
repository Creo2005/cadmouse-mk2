"""Firmware update over the mouse's USB serial port (used by `pio run -t upload`).

The running firmware receives the gzipped image (see serial_update in main.cpp), stores it in
LittleFS and restarts; the Arduino-Pico OTA loader installs it. The chip's USB bootloader is not
used, so hubs that fail its enumeration (code 43) are no problem.

Falls back to the classic way (1200 bps touch -> bootloader -> picotool) when the device is
already in the bootloader or runs a firmware without the serial update.

  python tools/serial_update.py <firmware.bin> [firmware.uf2]
"""
import gzip
import hashlib
import os
import subprocess
import sys
import time

import serial
from serial.tools import list_ports

VID_APP = 0x256F
BLOCK = 4096
PICOTOOL = os.path.expanduser(r"~/.platformio/packages/tool-picotool-rp2040-earlephilhower/picotool.exe")


def app_port():
    for p in list_ports.comports():
        if p.vid == VID_APP:
            return p.device
    return None


def bootsel_count():
    if not os.path.exists(PICOTOOL):
        return 0
    out = subprocess.run([PICOTOOL, "info", "-d"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT).stdout
    return out.count(b"type:")


def wait_for(cond, timeout_s, step_s=0.2):
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout_s:
        if cond():
            return True
        time.sleep(step_s)
    return False


def read_until(ser, prefixes, timeout_s):
    """Reads lines until one starts with a prefix (or #ERR); other lines are firmware logs."""
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout_s:
        line = ser.readline().decode(errors="replace").strip()
        if not line:
            continue
        if line.startswith("#ERR"):
            raise RuntimeError("device: " + line)
        for p in prefixes:
            if line.startswith(p):
                return line
    raise RuntimeError("no %s from the device within %.0f s" % ("/".join(prefixes), timeout_s))


def picotool_load(uf2):
    print("Loading with picotool (USB bootloader)...")
    r = subprocess.run([PICOTOOL, "load", "-v", "-x", uf2])
    if r.returncode != 0:
        sys.exit("picotool load failed")


def classic_upload(port, uf2):
    print("Device has no serial update yet: classic upload via the USB bootloader.")
    s = serial.Serial()
    s.port = port
    s.baudrate = 1200
    s.open()
    s.dtr = False
    s.close()
    if not wait_for(lambda: bootsel_count() > 0, 10, 0.25):
        sys.exit("The USB bootloader did not appear (on some hubs it fails: try a PC port).")
    picotool_load(uf2)


def serial_upload(port, bin_path):
    data = open(bin_path, "rb").read()
    gz = gzip.compress(data, compresslevel=9, mtime=0)
    md5 = hashlib.md5(gz).hexdigest()
    print("Image %s: %d bytes, %d gzipped" % (os.path.basename(bin_path), len(data), len(gz)))
    with serial.Serial(port, 115200, timeout=0.5) as ser:
        ser.reset_input_buffer()
        ser.write(("\n#FWUPDATE %d %s\n" % (len(gz), md5)).encode())
        read_until(ser, ["#READY"], 10)
        sent = 0
        last_pct = -1
        while sent < len(gz):
            chunk = gz[sent:sent + BLOCK]
            ser.write(chunk)
            sent += len(chunk)
            read_until(ser, ["#K"], 10)
            pct = sent * 100 // len(gz)
            if pct // 10 != last_pct // 10:
                print("  %3d%%" % pct)
                last_pct = pct
        read_until(ser, ["#OK"], 20)
    print("Image accepted; the device installs it and restarts...")
    # First the old connection goes away (restart), then the new firmware connects
    if not wait_for(lambda: app_port() is None, 10):
        sys.exit("The device did not restart within 10 s.")
    t0 = time.monotonic()
    if not wait_for(lambda: app_port() is not None, 30):
        sys.exit("The device did not come back within 30 s.")
    print("Done: new firmware is running (back after %.1f s)." % (time.monotonic() - t0))


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    bin_path = sys.argv[1]
    uf2 = sys.argv[2] if len(sys.argv) > 2 else os.path.splitext(bin_path)[0] + ".uf2"

    if bootsel_count() > 0:
        print("Device is in the USB bootloader.")
        picotool_load(uf2)
        return
    port = app_port()
    if port is None:
        sys.exit("Mouse not found (no serial port with VID 0x256F, no bootloader).")

    # Does the running firmware support the serial update?
    supported = False
    try:
        with serial.Serial(port, 115200, timeout=0.3) as ser:
            ser.reset_input_buffer()
            ser.write(b"\n#PING\n")
            t0 = time.monotonic()
            while time.monotonic() - t0 < 1.5:
                if ser.readline().decode(errors="replace").startswith("#PONG"):
                    supported = True
                    break
    except serial.SerialException as e:
        sys.exit("Cannot open %s: %s (is a serial monitor running?)" % (port, e))

    if supported:
        serial_upload(port, bin_path)
    else:
        classic_upload(port, uf2)


if __name__ == "__main__":
    main()
