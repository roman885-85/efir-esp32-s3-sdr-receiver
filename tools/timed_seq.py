#!/usr/bin/env python3
"""Як screen.py --seq, але кожна команда — з часом відповіді (мс) і довгим тайм-аутом: шукати, що гальмує інтерфейс.
timed_seq.py ПОРТ "keycode 68; wait 2; cmd DECDEMO; png файл; …" [тайм-аут_с]"""
import sys, time
from espsdr import *
port, seq = sys.argv[1], sys.argv[2]
to = float(sys.argv[3]) if len(sys.argv) > 3 else 20.0
s = open_port(port)
print("INFO:", handshake(s))
for step in [x.strip() for x in seq.split(";") if x.strip()]:
    op, _, arg = step.partition(" ")
    t0 = time.time()
    if op == "wait": time.sleep(float(arg)); continue
    if op == "png":
        rgb = screenshot(s); png_write(arg, rgb); r = "PNG %s" % arg
    elif op in ("keycode", "tap", "drag", "key"):
        r = cmd(s, op.upper() + " " + arg, to)
    else:
        r = cmd(s, arg if op == "cmd" else step, to)
    print("%-28s %6d мс  %s" % (step[:28], (time.time() - t0) * 1000, str(r).strip()[:300]))
cmd(s, "RELEASE")
