#!/usr/bin/env python3
"""Скільки кадрів спектра на секунду дає SPEC (БПФ на платі): spec_rate.py ПОРТ [секунд]"""
import sys, time, struct, zlib
from espsdr import *
port = sys.argv[1]; dur = float(sys.argv[2]) if len(sys.argv) > 2 else 3
s = open_port(port); print("INFO:", handshake(s))
print("FREQ", cmd(s, "FREQ 2441"))
for rate, code, nfft, stride, upf in ((80, 0, 1024, 14, 16), (80, 0, 1024, 14, 4), (40, 1, 1024, 5, 9), (16, 6, 1024, 2, 4)):
    drain(s)
    s.write(f"SPEC 0 {stride} {upf} 0 {code} {nfft}\n".encode())
    hdr = read_line(s, 3.0); print(f"{rate} MS/s nfft {nfft} upf {upf}:", hdr)
    buf = getattr(s, "_espsdr_rest", b""); s._espsdr_rest = b""
    t0 = time.time(); frames = 0; bad = 0; nbytes = 0; L = 28 + nfft + 4; ffts = 0
    while time.time() - t0 < dur:
        b = s.read(65536)
        if b: buf += b; nbytes += len(b)
        while True:
            i = buf.find(b"SPC1")
            if i < 0 or len(buf) - i < L: buf = buf[i:] if i >= 0 else buf[-3:]; break
            fr = buf[i:i + L]
            crc = struct.unpack("<I", fr[-4:])[0]
            if zlib.crc32(fr[:-4]) & 0xffffffff == crc:
                frames += 1; ffts += struct.unpack("<H", fr[20:22])[0]
                buf = buf[i + L:]
            else:
                bad += 1; buf = buf[i + 4:]
    s.write(b"\n")
    t1 = time.time(); tail = b""
    while time.time() - t1 < 2:
        tail += s.read(4096) or b""
        if b"SPECEND" in tail and tail.rstrip().endswith(tail.split(b"SPECEND")[-1].rstrip()) and tail.endswith(b"\n"): break
    end = tail[tail.find(b"SPECEND"):].split(b"\n")[0].decode(errors="replace") if b"SPECEND" in tail else "(немає SPECEND)"
    print(f"   кадрів {frames / dur:.1f}/с, БПФ {ffts / dur:.0f}/с, збійних {bad}, {nbytes / dur / 1024:.0f} КБ/с; {end}")
cmd(s, "RELEASE")
