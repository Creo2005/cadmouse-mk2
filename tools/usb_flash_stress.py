"""USB flash stress test: runs the same steps as `pio run -t upload` (touch 1200 ->
bootloader -> picotool load -x -> firmware) N times and logs when each transition happens,
so a failure can be pinned to a step. Run with PlatformIO's Python (it has pyserial):

  ~/.platformio/penv/Scripts/python.exe tools/usb_flash_stress.py [cycles] [settle_ms]

settle_ms: optional pause after the bootloader appears before loading (default 0).
"""
import os
import subprocess
import sys
import time

import serial
from serial.tools import list_ports

VID_APP = 0x256F
PICOTOOL = os.path.expanduser(r"~/.platformio/packages/tool-picotool-rp2040-earlephilhower/picotool.exe")
UF2 = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".pio", "build", "RP2350", "firmware.uf2")


def app_port():
    for p in list_ports.comports():
        if p.vid == VID_APP:
            return p.device
    return None


def bootsel_count():
    out = subprocess.run([PICOTOOL, "info", "-d"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT).stdout
    return out.count(b"type:")


def wait(cond, timeout_s, step_s=0.1):
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout_s:
        if cond():
            return time.monotonic() - t0
        time.sleep(step_s)
    return None


def cycle(n, settle_ms):
    port = wait(lambda: app_port() is not None, 5) is not None and app_port()
    if not port:
        return "no app COM port at start"
    t0 = time.monotonic()
    s = serial.Serial()
    s.port = port
    s.baudrate = 1200
    s.dtr = True
    try:
        s.open()
        s.dtr = False
        s.close()
    except serial.SerialException as e:
        return "touch failed: %s" % e
    gone = wait(lambda: app_port() is None, 5)
    boot = wait(lambda: bootsel_count() > 0, 10)
    if boot is None:
        return "FAIL bootloader did not appear (app gone after %s s)" % (None if gone is None else round(gone, 2))
    t_boot = time.monotonic() - t0
    if settle_ms:
        time.sleep(settle_ms / 1000)
    r = subprocess.run([PICOTOOL, "load", "-v", "-x", UF2], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if r.returncode != 0:
        return "FAIL picotool load: %s" % r.stdout.decode(errors="replace").strip().splitlines()[-1:]
    t_loaded = time.monotonic() - t0
    app = wait(lambda: app_port() is not None, 10)
    if app is None:
        return "FAIL firmware did not come back after load"
    return "ok  app gone %.2fs, bootloader at %.2fs, loaded at %.2fs, firmware back +%.2fs" % (gone or -1, t_boot, t_loaded, app)


def main():
    cycles = int(sys.argv[1]) if len(sys.argv) > 1 else 10
    settle_ms = int(sys.argv[2]) if len(sys.argv) > 2 else 0
    for n in range(1, cycles + 1):
        res = cycle(n, settle_ms)
        print("cycle %2d: %s" % (n, res), flush=True)
        if not res.startswith("ok"):
            break
        time.sleep(1.0)


if __name__ == "__main__":
    main()
