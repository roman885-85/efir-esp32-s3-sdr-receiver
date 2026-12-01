#!/usr/bin/env python3
"""Пачка знімків IQ в один файл .cs8 (int8 I,Q) для прототипування декодерів на комп'ютері.
batch.py --port … --freq 2402 --rate 6 --count 60 --out ble37.cs8"""
import argparse, time
import numpy as np
from espsdr import *
ap = argparse.ArgumentParser()
ap.add_argument("--port", required=True); ap.add_argument("--freq", type=int, required=True)
ap.add_argument("--rate", type=int, default=6); ap.add_argument("--samples", type=int, default=16380)
ap.add_argument("--count", type=int, default=20); ap.add_argument("--out", required=True)
ap.add_argument("--gain", type=int, default=None)
a = ap.parse_args()
s = open_port(a.port); print("INFO:", handshake(s)); print("FREQ:", cmd(s, f"FREQ {a.freq}"))
if a.gain is not None: print("GAIN:", cmd(s, f"GAIN MANUAL {a.gain}"))
t0 = time.time(); levels = []
with open(a.out, "wb") as f:
    for i in range(a.count):
        z, us = capture(s, a.samples, a.rate)
        np.stack([z.real, -z.imag], 1).astype(np.int8).tofile(f)
        levels.append(20 * np.log10(np.sqrt(np.mean(np.abs(z) ** 2)) / 128 + 1e-9))
print(f"{a.count} знімків по {a.samples} відл. за {time.time()-t0:.1f} с → {a.out}; рівні {min(levels):.1f}…{max(levels):.1f} dBFS, "
      f"медіана {np.median(levels):.1f}")
cmd(s, "RELEASE")
