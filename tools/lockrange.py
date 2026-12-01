#!/usr/bin/env python3
"""Межі захоплення ФАПЧ приймача S3 на цій платі: гетеродин ставимо на 3 МГц вище гармоніки кварцу 40 МГц (h·40);
при вдалому захопленні спур гармоніки видно на −3 МГц (не на DC, який прибирається). Міряємо перевищення над медіаною.
lockrange.py --port … [--lo 1200 --hi 3200 --step 40]"""
import argparse
import numpy as np
from espsdr import *
ap = argparse.ArgumentParser()
ap.add_argument("--port", required=True); ap.add_argument("--lo", type=int, default=1200); ap.add_argument("--hi", type=int, default=3200)
ap.add_argument("--step", type=int, default=40)
a = ap.parse_args()
s = open_port(a.port); print("INFO:", handshake(s))
rows = []
for h in range(a.lo, a.hi + 1, a.step):
    f = h + 3
    r = cmd(s, f"FREQ {f}")
    if not r.startswith("OK"): print(f"{f} МГц: FREQ → {r}"); continue
    best = -99
    for rep in range(2):
        try: z, us = capture(s, 16380, 6)
        except SystemExit as e: print(f"{f}: {e}"); break
        db, n = spectrum_db(z, 256)
        sh = np.fft.fftshift(db); nfft = 256
        k = nfft // 2 - 48  # −3 МГц при 16 MS/s (62,5 кГц на бін)
        pk = sh[k - 2:k + 3].max(); med = np.median(sh)
        best = max(best, pk - med)
    level = 20 * np.log10(np.sqrt(np.mean(np.abs(z) ** 2)) / 128 + 1e-9)
    rows.append((h, best, level))
    print(f"гармоніка {h:5d} МГц (LO {f}): спур над медіаною {best:5.1f} дБ, рівень {level:6.1f} dBFS")
cmd(s, "RELEASE")
good = [h for h, snr, lvl in rows if snr > 12]
print("--- захоплення підтверджене (спур > 12 дБ):", (f"{good[0]} … {good[-1]} МГц, {len(good)} з {len(rows)} точок; пропуски: " + ", ".join(str(h) for h in range(good[0], good[-1]+1, a.step) if h not in good)) if good else "ніде")
