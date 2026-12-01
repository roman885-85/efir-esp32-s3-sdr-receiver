#!/usr/bin/env python3
"""Картка пам'яті плати ЕФІР з комп'ютера, без виймання картки (команди прошивки SD? SDLS? SDGET SDRM SDWIPE SDMOUNT
SDIQ SDSHOT SDPANO SDNETS SDINTF; перевірочні команди не беруть оренду порту, екранний інтерфейс працює далі).
sdcard.py --port /dev/cu.usbmodemX info | ls | get НАЗВА [ФАЙЛ] | getall [ТЕКА] | rm НАЗВА | wipe | mount
                                     | iq [МГц [код]] | shot | pano | nets | intf
  код швидкості: 0 = 80, 1 = 40, 6 = 16 MS/s (типово 16). Файли з картки приходять із CRC32 — звіряються."""
import argparse, os, sys, time, zlib
from espsdr import *

def multi(s, timeout=15.0):
    """Кілька рядків відповіді до END/ERR (read_line з espsdr лишає хвіст у s._espsdr_rest — читаємо його самі)."""
    buf = getattr(s, "_espsdr_rest", b""); s._espsdr_rest = b""
    t0 = time.time()
    while time.time() - t0 < timeout:
        b = s.read(4096)
        if b: buf += b; t0 = time.time()
        lines = buf.split(b"\n")
        done = [l.decode(errors="replace").strip() for l in lines[:-1]]
        if any(l.startswith("END") or l.startswith("ERR") for l in done):
            out = []
            for l in done:
                out.append(l)
                if l.startswith("END") or l.startswith("ERR"): return out
    raise SystemExit("немає END у відповіді за %.0f с (%d рядків)" % (timeout, buf.count(b"\n")))

def get(s, name, dest):
    drain(s); s.write(("SDGET %s\n" % name).encode())
    hdr = read_line(s, 15.0)
    if not hdr.startswith("SDDATA "): raise SystemExit("SDGET %s: %s" % (name, hdr))
    _, size, crc = hdr.split(); size = int(size)
    t0 = time.time(); data = read_exact(s, size, timeout=120.0)
    if len(data) != size: raise SystemExit("%s: отримано %d із %d байт" % (name, len(data), size))
    if zlib.crc32(data) & 0xffffffff != int(crc, 16): raise SystemExit("%s: CRC не зійшовся" % name)
    with open(dest, "wb") as f: f.write(data)
    return size, time.time() - t0

ap = argparse.ArgumentParser()
ap.add_argument("--port", required=True)
ap.add_argument("op", choices=["info", "ls", "get", "getall", "rm", "wipe", "mount", "iq", "shot", "pano", "nets", "intf"])
ap.add_argument("args", nargs="*")
a = ap.parse_args()
s = open_port(a.port)
print("INFO:", handshake(s))
if a.op == "info":
    print(cmd(s, "SD?"))
elif a.op == "ls":
    drain(s); s.write(b"SDLS?\n")
    for l in multi(s): print(l)
elif a.op == "get":
    name = a.args[0]; dest = a.args[1] if len(a.args) > 1 else name
    size, dt = get(s, name, dest)
    print("%s → %s: %d байт за %.1f с (%.0f КБ/с)" % (name, dest, size, dt, size / 1024 / max(dt, 1e-3)))
elif a.op == "getall":
    folder = a.args[0] if a.args else "."
    os.makedirs(folder, exist_ok=True)
    drain(s); s.write(b"SDLS?\n")
    names = [l.split()[1] for l in multi(s) if l.startswith("FILE ")]
    total = 0
    for n in names:
        size, dt = get(s, n, os.path.join(folder, n)); total += size
        print("  %s %d байт (%.1f с)" % (n, size, dt))
    print("файлів %d, разом %d байт → %s" % (len(names), total, folder))
elif a.op == "rm":
    print(cmd(s, "SDRM " + a.args[0]))
elif a.op == "wipe":
    print(cmd(s, "SDWIPE", timeout=60.0))
elif a.op == "mount":
    print(cmd(s, "SDMOUNT", timeout=10.0))
elif a.op == "iq":
    print(cmd(s, ("SDIQ " + " ".join(a.args)).strip(), timeout=10.0))
elif a.op == "shot":
    print(cmd(s, "SDSHOT", timeout=15.0))
elif a.op == "pano":
    print(cmd(s, "SDPANO", timeout=60.0))
elif a.op == "nets":
    print(cmd(s, "SDNETS", timeout=20.0))
elif a.op == "intf":
    print(cmd(s, "SDINTF", timeout=30.0))
cmd(s, "RELEASE")
