#!/usr/bin/env python3
"""Знімок екрана плати (SCREEN?), дотики (TAP X Y [мс]) і клавіші (KEY c / #код) — перевірка інтерфейсу з комп'ютера.
screen.py --port /dev/cu.usbmodemX [--tap X Y [МС]]... [--key c]... [--cmd CMD]... [--wait СЕК] --png out.png"""
import argparse, time
from espsdr import *

ap = argparse.ArgumentParser()
ap.add_argument("--port", required=True)
ap.add_argument("--tap", nargs="+", action="append", default=[])
ap.add_argument("--key", action="append", default=[])
ap.add_argument("--cmd", action="append", default=[])
ap.add_argument("--wait", type=float, default=0.7)
ap.add_argument("--png")
ap.add_argument("--timeout", type=float, default=3.0, help="тайм-аут відповіді на команду, с (проби модулів SX126x/SX1280 тривають > 3 с)")
ap.add_argument("--seq", help="сценарій в одному сеансі: 'tap X Y [мс]; key c; wait СЕК; png файл; cmd КОМАНДА' через ;")
a = ap.parse_args()
s = open_port(a.port)
print("INFO:", handshake(s))
for c in a.cmd: print(c, "->", cmd(s, c))
for t in a.tap:
    print("TAP", " ".join(t), "->", cmd(s, "TAP " + " ".join(t))); time.sleep(a.wait)
for k in a.key:
    print("KEY", k, "->", cmd(s, ("KEYCODE %d" % int(k[1:])) if k.startswith("#") else "KEY " + k)); time.sleep(a.wait)
if a.seq:
    for step in [x.strip() for x in a.seq.split(";") if x.strip()]:
        op, _, arg = step.partition(" ")
        if op == "tap": print("TAP", arg, "->", cmd(s, "TAP " + arg, a.timeout))
        elif op == "key": print("KEY", arg, "->", cmd(s, "KEY " + arg, a.timeout))
        elif op == "keycode": print("KEYCODE", arg, "->", cmd(s, "KEYCODE " + arg, a.timeout))
        elif op == "drag": print("DRAG", arg, "->", cmd(s, "DRAG " + arg, a.timeout))
        elif op == "wait": time.sleep(float(arg))
        elif op == "cmd": print(arg, "->", cmd(s, arg, a.timeout))
        elif op == "png":
            rgb = screenshot(s); png_write(arg, rgb); print(f"PNG {arg}: {rgb.shape[1]}x{rgb.shape[0]}")
        else: print("?", step)
if a.png:
    time.sleep(a.wait)
    rgb = screenshot(s); png_write(a.png, rgb); print(f"PNG {a.png}: {rgb.shape[1]}x{rgb.shape[0]}")
cmd(s, "RELEASE")
