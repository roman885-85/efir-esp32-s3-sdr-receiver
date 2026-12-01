#!/usr/bin/env python3
"""Панорама 1840–2720 МГц зі серії знімків IQ з картки (команда SDPANO або «Запис» на сторінці ПАНОРАМА):
на кожне вікно 80 МГц — два знімки з гетеродином −10 і +10 МГц від центру; по кожному мегагерцу береться менше з двох
(витік гетеродина сидить у різних місцях і зникає), гармоніки кварцу 40 МГц вирізано ±3,5 МГц — як робить pano.c на платі.
pano_png.py ТЕКА_З_ФАЙЛАМИ [--series N] [--out панорама.png]"""
import argparse, glob, os, struct, zlib
import numpy as np, warnings
warnings.filterwarnings("ignore", category=RuntimeWarning)  # вікна з вирізаними гармоніками дають порожні комірки
from espsdr import spectrum_db, png_write

ap = argparse.ArgumentParser()
ap.add_argument("folder"); ap.add_argument("--series", type=int); ap.add_argument("--out")
a = ap.parse_args()
LO, HI, SPAN = 1840, 2720, 80
files = {}
for txt in sorted(glob.glob(os.path.join(a.folder, "IQ*.TXT")) + glob.glob(os.path.join(a.folder, "IQ*.txt"))):
    meta = {}
    for line in open(txt, encoding="utf-8", errors="replace"):
        if "=" in line and not line.startswith("#"):
            k, _, v = line.strip().partition("="); meta[k] = v
    if "series" not in meta: continue
    files.setdefault(int(meta["series"]), []).append((os.path.splitext(txt)[0], meta))
if not files: raise SystemExit("у теці немає знімків серії (опис .TXT з рядком series=)")
sid = a.series if a.series is not None else max(files)
grid = np.full(HI - LO, np.nan)       # дБ на кожен мегагерц
part = {}                               # (вікно, зсув) → масив по МГц вікна
for stem, meta in files[sid]:
    cs8 = stem + (".CS8" if os.path.exists(stem + ".CS8") else ".cs8")
    iq = np.fromfile(cs8, dtype=np.int8).astype(np.float32)
    z = iq[0::2] - 1j * iq[1::2]
    db, _ = spectrum_db(z)
    sh = np.fft.fftshift(db); n = len(sh)
    lo_mhz = float(meta["freq_mhz"]); rate = float(meta["rate_msps"]); centre = float(meta["window_centre_mhz"])
    cells = np.full(SPAN, -999.0)
    for j in range(n):
        f = lo_mhz + (j - n / 2) * rate / n
        if abs(f - centre) >= SPAN / 2: continue
        if abs(f / 40 - round(f / 40)) * 40 < 3.5: continue  # гармоніка кварцу
        m = int(f - (centre - SPAN / 2))
        cells[m] = max(cells[m], sh[j])
    cells[cells < -998] = np.nan
    part[(int(meta["window"]), int(meta["lo_offset_mhz"]))] = cells
peaks = []
for w in range(LO, HI, SPAN):
    k = (w - LO) // SPAN
    both = [part[key] for key in part if key[0] == k]
    if not both: continue
    cells = np.nanmin(np.vstack(both), axis=0) if len(both) > 1 else both[0]
    grid[w - LO:w - LO + SPAN] = cells
    if np.isfinite(cells).any():
        i = int(np.nanargmax(cells)); peaks.append((w + i, float(cells[i]), float(np.nanmedian(cells))))
W, H = HI - LO, 240
img = np.zeros((H, W, 3), dtype=np.uint8); img[:, :, :] = (8, 10, 20)
fin = grid[np.isfinite(grid)]
lo_db, hi_db = (np.percentile(fin, 10) - 10, fin.max() + 6) if len(fin) else (-100, 0)
for x in range(W):
    v = grid[x]
    if not np.isfinite(v): continue
    y = int((1 - min(max((v - lo_db) / (hi_db - lo_db), 0), 1)) * (H - 1))
    img[y:, x] = (0, 90, 50); img[y, x] = (60, 255, 120)
for gx in range(0, W, SPAN): img[:, gx] = np.maximum(img[:, gx], (40, 46, 70))
out = a.out or os.path.join(a.folder, "pano-series-%d.png" % sid)
png_write(out, img)
print("серія %d: вікон %d, файлів %d; шкала %.0f..%.0f dBFS; 1 px = 1 МГц, %d–%d МГц → %s" % (sid, len(peaks), len(files[sid]), lo_db, hi_db, LO, HI, out))
for f, p, med in sorted(peaks, key=lambda t: -t[1])[:6]:
    print("  пік %.1f dB на %d МГц (медіана вікна %.1f)" % (p, f, med))
