#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Зчитати дамп падіння з плати (команда CD?) у файл і розібрати його esp-coredump (python оточення ESP-IDF).
coredump.py --port /dev/cu.usbmodemX --elf firmware/build-es3c28p/esp_sdr.bin.elf [--out core.bin] [--clear]"""
import argparse, subprocess, sys, os, time
from espsdr import *
ap = argparse.ArgumentParser()
ap.add_argument("--port", required=True); ap.add_argument("--elf", default="firmware/build-es3c28p/esp_sdr.elf")
ap.add_argument("--out", default="core.bin"); ap.add_argument("--clear", action="store_true")
a = ap.parse_args()
s = open_port(a.port); print("INFO:", handshake(s))
hd = cmd(s, "CD?", 5.0); print(hd)
if not hd.startswith("CD ") or hd == "CD none": sys.exit(1)
size = int(hd.split()[1])
raw = read_exact(s, size * 2 + (size + 255) // 256, 60.0)  # рядки hex по 256 байт + '\n' (хвіст після заголовка — у read_exact)
data = bytes.fromhex(raw.decode(errors="replace").replace("\n", "").strip())
open(a.out, "wb").write(data); print("записано", len(data), "байт →", a.out)
if a.clear: print("CDCLR ->", cmd(s, "CDCLR"))
cmd(s, "RELEASE")
r = subprocess.run(["esp-coredump", "--chip", "esp32s3", "info_corefile", "--core", a.out, "--core-format", "raw", a.elf],
                   capture_output=True, text=True)
print(r.stdout[-6000:]); print(r.stderr[-2000:])
