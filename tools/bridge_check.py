#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Перевірка мосту для SDR++: запускає esp-sdr-bridge на порту плати, підключається як rtl_tcp-клієнт (як SDR++/Gqrx),
рахує байти IQ за N секунд і звіряє швидкість із заявленою (250 kS/s × 2 байти = ~500 КБ/с). Міст завершується наприкінці."""
import socket, subprocess, sys, time, os, signal
port = sys.argv[1] if len(sys.argv) > 1 else "/dev/cu.usbmodemXXXX"
secs = float(sys.argv[2]) if len(sys.argv) > 2 else 10
here = os.path.dirname(os.path.abspath(__file__))
src = os.path.join(here, "..", "upstream", "esp-sdr-bridge", "src")
env = dict(os.environ, PYTHONPATH=src)
br = subprocess.Popen([sys.executable, "-m", "esp_sdr_bridge.bridge", "--port", port, "--spyserver", "", "--rtltcp", "127.0.0.1:1234", "--freq", "2437e6"],
                      env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
try:
    sock = None
    for _ in range(40):
        try: sock = socket.create_connection(("127.0.0.1", 1234), timeout=2); break
        except OSError: time.sleep(0.5)
    if not sock: print("міст не відкрив rtl_tcp"); sys.exit(1)
    hdr = sock.recv(12); print("заголовок:", hdr[:4], "тюнер", int.from_bytes(hdr[4:8], "big"))
    t0 = time.time(); n = 0; sock.settimeout(3)
    while time.time() - t0 < secs:
        try: d = sock.recv(65536)
        except socket.timeout: print("!! пауза потоку > 3 с"); break
        if not d: print("!! міст закрив з'єднання"); break
        n += len(d)
    dt = time.time() - t0
    print("прийнято %d байт за %.1f с → %.0f kS/s (IQ по 2 байти)" % (n, dt, n / dt / 2 / 1000))
    sock.close()
finally:
    br.send_signal(signal.SIGINT)
    try: out, _ = br.communicate(timeout=8)
    except subprocess.TimeoutExpired: br.kill(); out, _ = br.communicate()
    tail = [l for l in out.splitlines() if l.strip()][-6:]
    print("міст:", " | ".join(tail)[:600])
