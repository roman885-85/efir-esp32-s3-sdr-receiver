#!/usr/bin/env python3
"""Знімок IQ з плати ESP-SDR і спектр у PNG. Коди частоти вибірки S3: 0 = 80, 1 = 40, 6 = 16 MS/s.
capture.py --port /dev/cu.usbmodemX --freq 2437 --rate 6 --samples 16380 --png spec.png [--raw iq.cs8] [--repeat N]"""
import argparse, time
import numpy as np
from espsdr import *

ap = argparse.ArgumentParser()
ap.add_argument("--port", required=True); ap.add_argument("--freq", type=int, default=2437)
ap.add_argument("--rate", type=int, default=6); ap.add_argument("--samples", type=int, default=16380)
ap.add_argument("--png"); ap.add_argument("--raw"); ap.add_argument("--repeat", type=int, default=1)
ap.add_argument("--gain", type=int, default=None, help="ручне підсилення (індекс), інакше АРП")
a = ap.parse_args()
s = open_port(a.port)
print("INFO:", handshake(s)); print("LIMITS:", cmd(s, "LIMITS?"))
print("FREQ:", cmd(s, f"FREQ {a.freq}"))
if a.gain is not None: print("GAIN:", cmd(s, f"GAIN MANUAL {a.gain}"))
rates = {0: 80, 1: 40, 6: 16}
for r in range(a.repeat):
    t0 = time.time(); z, us = capture(s, a.samples, a.rate); dt = time.time() - t0
    db, n = spectrum_db(z)
    pwr = 20 * np.log10(np.sqrt(np.mean(np.abs(z) ** 2)) / 128 + 1e-9)
    pk = int(np.argmax(db)); fpk = (pk if pk < len(db) / 2 else pk - len(db)) * rates[a.rate] / len(db)
    print(f"#{r}: {len(z)} відл. за {us} мкс (приймання {dt*1000:.0f} мс), рівень {pwr:.1f} dBFS, {n} FFT, "
          f"пік {db.max():.1f} dB на {a.freq + fpk:.2f} МГц, I {z.real.min():.0f}..{z.real.max():.0f} Q {z.imag.min():.0f}..{z.imag.max():.0f}")
    if a.raw: np.stack([z.real, -z.imag], 1).astype(np.int8).tofile(a.raw)
if a.png:
    lo, hi = spectrum_png(a.png, db, a.freq, rates[a.rate])
    print(f"PNG {a.png}: шкала {lo:.0f}..{hi:.0f} dBFS, смуга {rates[a.rate]} МГц навколо {a.freq} МГц")
cmd(s, "RELEASE")
