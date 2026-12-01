#!/usr/bin/env python3
"""Скидання плати через DTR/RTS (як esptool) і читання USB-консолі; потім команда та відповідь.
console.py --port /dev/cu.usbmodemX [--seconds 3] [--cmd INFO] [--no-reset]"""
import argparse, sys, time
import serial

ap = argparse.ArgumentParser()
ap.add_argument("--port", required=True)
ap.add_argument("--seconds", type=float, default=3.0)
ap.add_argument("--cmd", action="append", default=[])
ap.add_argument("--no-reset", action="store_true")
a = ap.parse_args()
s = serial.Serial(timeout=0.2); s.port = a.port; s.baudrate = 115200; s.dtr = False; s.rts = False; s.open()
if not a.no_reset:
    # esptool hard_reset: RTS=1 (EN low), DTR=0, pause, RTS=0
    s.dtr = False; s.rts = True; time.sleep(0.1); s.rts = False
t0 = time.time(); out = b""
while time.time() - t0 < a.seconds:
    out += s.read(4096)
sys.stdout.write(out.decode(errors="replace")); sys.stdout.flush()
print(f"\n--- {len(out)} байт за {a.seconds} с ---")
for c in a.cmd:
    s.reset_input_buffer(); s.write((c + "\n").encode()); time.sleep(0.5)
    r = s.read(4096)
    print(f"> {c}\n{r.decode(errors='replace')!r}")
