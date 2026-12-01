#!/usr/bin/env python3
"""Перевірка швидкого дзеркала SCRDIFF? проти SCREEN?: час і кількість рядків на статичному (Головне) і живому (Спектр)
екрані; кадр, зібраний із різниць, на статичному екрані має збігатися із SCREEN? піксель у піксель.
scrdiff_check.py ПОРТ"""
import sys, time
import numpy as np
from espsdr import *
s = open_port(sys.argv[1])
print("INFO:", handshake(s))
def t(f, *a, **k):
    t0 = time.time(); r = f(*a, **k); return r, (time.time() - t0) * 1000
cmd(s, "KEYCODE 512"); time.sleep(1.5)
rgb, ms = t(screenshot, s); print(f"SCREEN? (повний кадр): {ms:.0f} мс")
(raw, rows), ms = t(screendiff, s, None, True); print(f"SCRDIFF? 1 (увесь кадр): {rows} рядків, {ms:.0f} мс")
for page, key in (("Головне", None), ("Спектр", 83)):
    if key: cmd(s, f"KEYCODE {key}"); time.sleep(1.5)
    tt = []; rr = []
    for i in range(15):
        (raw, rows), ms = t(screendiff, s, raw); tt.append(ms); rr.append(rows); time.sleep(0.1)
    print(f"{page}: SCRDIFF? — рядків {min(rr)}…{max(rr)} (мед. {sorted(rr)[len(rr)//2]}), час {min(tt):.0f}…{max(tt):.0f} мс (мед. {sorted(tt)[len(tt)//2]:.0f})")
cmd(s, "KEYCODE 512"); time.sleep(1.5)
raw, rows = screendiff(s, raw)
full = screenshot(s)
same = np.array_equal(raw_to_rgb(raw), full)
diff_rows = int(np.any(raw_to_rgb(raw) != full, axis=(1, 2)).sum())
print(f"Головне: кадр із різниць == SCREEN?: {same} (різних рядків: {diff_rows} — годинник/батарея/пульс можуть змінитись між запитами)")
png_write(sys.argv[2] if len(sys.argv) > 2 else "/dev/null", raw_to_rgb(raw)) if len(sys.argv) > 2 else None
print("CFG:", cmd(s, "CFG?")[:40])
cmd(s, "RELEASE")
