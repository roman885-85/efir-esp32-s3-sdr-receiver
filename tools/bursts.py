#!/usr/bin/env python3
"""Статистика пачок у знімках: тривалість, частка часу, смуга (за спектром) — чи є взагалі сигнали 1 МГц (BLE)."""
import sys, numpy as np
raw = np.fromfile(sys.argv[1], dtype=np.int8).astype(np.float32); N = int(sys.argv[2]) if len(sys.argv) > 2 else 16380
z = raw[0::2] - 1j * raw[1::2]; fs = 16e6
nsnap = len(z) // N; durs = []; bws = []
for k in range(nsnap):
    s = z[k*N:(k+1)*N]; s = s - s.mean()
    env = np.abs(s); env = np.convolve(env, np.ones(32)/32, mode="same")
    thr = np.median(env) * 3
    on = env > thr
    # пачки
    edges = np.diff(on.astype(int)); starts = np.where(edges == 1)[0]; ends = np.where(edges == -1)[0]
    if on[0]: starts = np.r_[0, starts]
    if on[-1]: ends = np.r_[ends, N-1]
    for a, b in zip(starts, ends):
        if b - a < 160: continue
        seg = s[a:b]; spec = np.abs(np.fft.fftshift(np.fft.fft(seg * np.hanning(len(seg)), 4096)))**2
        f = np.fft.fftshift(np.fft.fftfreq(4096, 1/fs)); p = spec / spec.sum()
        c = (f * p).sum(); bw = 2 * np.sqrt(((f - c)**2 * p).sum())
        durs.append((b - a) / fs * 1e6); bws.append((c / 1e3, bw / 1e3))
print(f"{sys.argv[1]}: {nsnap} знімків, пачок ≥10 мкс: {len(durs)}")
if durs:
    d = np.array(durs); print(f"  тривалість, мкс: медіана {np.median(d):.0f}, 10%={np.percentile(d,10):.0f}, 90%={np.percentile(d,90):.0f}, макс {d.max():.0f}")
    b = np.array(bws); print(f"  центр, кГц: медіана {np.median(b[:,0]):.0f}; ширина (2σ), кГц: медіана {np.median(b[:,1]):.0f}")
    hist, edges = np.histogram(d, bins=[0, 50, 100, 200, 400, 800, 1100]); print("  гістограма тривалостей:", dict(zip([f"{int(e)}" for e in edges[:-1]], hist.tolist())))
