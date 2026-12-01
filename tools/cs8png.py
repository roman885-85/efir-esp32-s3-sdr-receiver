#!/usr/bin/env python3
"""Спектр із файлу .cs8 (знімок IQ з картки плати або tools/capture.py --raw) у PNG, як у capture.py.
Поруч із файлом шукається опис .TXT/.txt (freq_mhz=, rate_msps=) — звідти частота й швидкість; їх можна задати й ключами.
cs8png.py ФАЙЛ.CS8 [вихід.png] [--freq МГц] [--rate MS/s]"""
import argparse, os
import numpy as np
from espsdr import spectrum_db, spectrum_png

ap = argparse.ArgumentParser()
ap.add_argument("cs8"); ap.add_argument("png", nargs="?")
ap.add_argument("--freq", type=float); ap.add_argument("--rate", type=float)
a = ap.parse_args()
meta = {}
stem = os.path.splitext(a.cs8)[0]
for ext in (".TXT", ".txt"):
    if os.path.exists(stem + ext):
        for line in open(stem + ext, encoding="utf-8", errors="replace"):
            if "=" in line and not line.startswith("#"):
                k, _, v = line.strip().partition("="); meta[k] = v
        break
freq = a.freq if a.freq is not None else float(meta.get("freq_mhz", 0))
rate = a.rate if a.rate is not None else float(meta.get("rate_msps", 0))
if not freq or not rate: raise SystemExit("немає частоти/швидкості: задайте --freq і --rate (опису .TXT поруч не знайдено)")
iq = np.fromfile(a.cs8, dtype=np.int8).astype(np.float32)
z = iq[0::2] - 1j * iq[1::2]  # як у capture.py: сигнал вище гетеродина — додатна частота
db, n = spectrum_db(z)
pwr = 20 * np.log10(np.sqrt(np.mean(np.abs(z) ** 2)) / 128 + 1e-9)
pk = int(np.argmax(db)); fpk = (pk if pk < len(db) / 2 else pk - len(db)) * rate / len(db)
floor = np.percentile(db, 10)
print("%s: %d відл., %d FFT, рівень %.1f dBFS, шум %.1f dB, пік %.1f dB на %.2f МГц (+%.0f дБ над шумом); %s"
      % (os.path.basename(a.cs8), len(z), n, pwr, floor, db.max(), freq + fpk, db.max() - floor,
         ", ".join("%s=%s" % (k, meta[k]) for k in ("gain", "bandwidth", "uptime_ms", "origin") if k in meta)))
out = a.png or stem + ".png"
lo, hi = spectrum_png(out, db, freq, rate)
print("PNG %s: шкала %.0f..%.0f dBFS, смуга %g МГц навколо %g МГц" % (out, lo, hi, rate, freq))
