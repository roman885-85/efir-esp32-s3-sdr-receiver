#!/usr/bin/env python3
"""Виведення ESP32-S3 (USB Serial/JTAG) у звичайне завантаження: пробує послідовності DTR/RTS, друкує рядок boot:. Типово — лише B; --all — усі."""
import sys, time, serial
port = sys.argv[1]
all_seqs = "--all" in sys.argv
seqs = {
 "A: DTR1RTS1 -> DTR0RTS1 -> DTR0RTS0": [(True,True),(False,True),(False,False)],
 "B: DTR0RTS0 -> DTR0RTS1 -> DTR0RTS0": [(False,False),(False,True),(False,False)],
 "C: DTR1RTS1 -> DTR1RTS0 -> DTR0RTS1 -> DTR0RTS0": [(True,True),(True,False),(False,True),(False,False)],
}
for name, seq in seqs.items():
    if not all_seqs and not name.startswith("B"): continue
    s = serial.Serial(); s.port = port; s.baudrate = 115200; s.timeout = 0.2; s.dtr = False; s.rts = False; s.open()
    for d, r in seq:
        s.dtr = d; s.rts = r; time.sleep(0.1)
    out = b""; t0 = time.time()
    while time.time() - t0 < 2.5: out += s.read(4096)
    txt = out.decode(errors="replace")
    boot = [l for l in txt.splitlines() if "boot:" in l]
    s.reset_input_buffer(); s.write(b"INFO\n"); time.sleep(0.4); ans = s.read(200).decode(errors="replace").strip()
    print(f"{name}: {boot[-1] if boot else '(немає рядка boot)'} | INFO -> {ans!r}")
    s.close()
    if ans.startswith("S3SDR"): print("OK: програму запущено"); break
