"""Спільне для інструментів хоста: порт ESP-SDR по USB без смикання DTR/RTS (на macOS будь-яка зміна налаштувань порту
після open() перезапускає плату, підняття DTR заганяє її в завантажувач), протокол burst (CAP16/SCREEN?), PNG без PIL."""
import struct, time, zlib
import numpy as np
import serial

def open_port(port):
    s = serial.Serial()
    s.port = port; s.baudrate = 115200; s.timeout = 0.02
    s.dtr = False; s.rts = False
    s.open()
    # відкриття перезапускає плату: дочекатися тиші після завантажувального логу
    t0 = time.time(); last = time.time()
    while time.time() - t0 < 4.0:
        if s.read(4096): last = time.time()
        elif time.time() - last > 0.4: break
    return s

def read_line(s, timeout=3.0):
    buf = getattr(s, "_espsdr_rest", b""); s._espsdr_rest = b""  # спершу — уже прочитаний хвіст (багаторядкові відповіді)
    t0 = time.time()
    while True:
        if b"\n" in buf:
            line, _, rest = buf.partition(b"\n")
            s._espsdr_rest = rest  # хвіст (наступні рядки чи двійкові дані) — зберегти
            return line.decode(errors="replace").strip()
        if time.time() - t0 >= timeout: break
        b = s.read(4096)
        if b: buf += b
    s._espsdr_rest = buf
    raise SystemExit("немає відповіді від плати (%.1f с)" % timeout)

def read_exact(s, n, timeout=15.0):
    buf = getattr(s, "_espsdr_rest", b""); s._espsdr_rest = b""
    t0 = time.time()
    while len(buf) < n and time.time() - t0 < timeout:
        b = s.read(min(65536, n - len(buf)))
        if b: buf += b
    if len(buf) > n: s._espsdr_rest = buf[n:]; buf = buf[:n]  # хвіст довший за запит (кілька записів SCRDIFF в одному читанні)
    return buf

def drain(s):
    t0 = time.time()
    while time.time() - t0 < 0.1:
        if not s.read(4096): break
    s._espsdr_rest = b""

def cmd(s, text, timeout=3.0):
    drain(s)
    s.write((text + "\n").encode())
    return read_line(s, timeout)

def handshake(s, tries=15):
    for _ in range(tries):
        drain(s); s.write(b"INFO\n")
        try:
            line = read_line(s, 0.6)
        except SystemExit:
            line = ""
        if line.startswith("S3SDR"): return line
        time.sleep(0.3)
    raise SystemExit("плата не відповідає на INFO")

def capture(s, samples, rate):
    """CAP16: int8 IQ; повертає комплексний масив (спряжений: сигнал вище гетеродина — додатна частота) і час захоплення, мкс."""
    drain(s)
    s.write(f"CAP16 {samples} {rate}\n".encode())
    hdr = read_line(s, 5.0)
    if not hdr.startswith("DATA "):
        raise SystemExit("відповідь на CAP16: " + hdr)
    _, n, crc, us = hdr.split(); n = int(n)
    buf = read_exact(s, n * 2)
    if len(buf) != n * 2:
        raise SystemExit(f"отримано {len(buf)} із {n*2} байт")
    if zlib.crc32(buf) & 0xffffffff != int(crc, 16):
        raise SystemExit("CRC не зійшовся")
    iq = np.frombuffer(buf, dtype=np.int8).astype(np.float32)
    return iq[0::2] - 1j * iq[1::2], int(us)

def screenshot(s):
    drain(s)
    s.write(b"SCREEN?\n")
    hdr = read_line(s, 5.0)
    if not hdr.startswith("SCREEN "):
        raise SystemExit("відповідь на SCREEN?: " + repr(hdr))
    _, w, h = hdr.split(); w, h = int(w), int(h)
    buf = read_exact(s, w * h * 2)
    if len(buf) != w * h * 2:
        raise SystemExit(f"кадр: отримано {len(buf)} із {w*h*2}")
    px = np.frombuffer(buf, dtype=">u2").astype(np.uint32).reshape(h, w)
    rgb = np.zeros((h, w, 3), dtype=np.uint8)
    rgb[:, :, 0] = ((px >> 11) & 31) * 255 // 31
    rgb[:, :, 1] = ((px >> 5) & 63) * 255 // 63
    rgb[:, :, 2] = (px & 31) * 255 // 31
    return rgb

def screendiff(s, raw=None, full=False):
    """SCRDIFF? — лише змінені рядки кадру (плата пам'ятає надіслане). raw — масив (h, w) '>u2' попереднього кадру (оновлюється
    на місці; None — новий). Повертає (raw, кількість рядків). full=True — «SCRDIFF? 1»: плата забуває надіслане, увесь кадр."""
    drain(s)
    s.write(b"SCRDIFF? 1\n" if full else b"SCRDIFF?\n")
    hdr = read_line(s, 5.0)
    if not hdr.startswith("SCRDIFF "):
        raise SystemExit("відповідь на SCRDIFF?: " + repr(hdr))
    _, w, h = hdr.split(); w, h = int(w), int(h)
    if raw is None or raw.shape != (h, w): raw = np.zeros((h, w), dtype=">u2")
    rows = 0
    while True:
        yb = read_exact(s, 2)
        if len(yb) != 2: raise SystemExit("SCRDIFF: обрив")
        y = (yb[0] << 8) | yb[1]
        if y == 0xFFFF: break
        if y >= h: raise SystemExit(f"SCRDIFF: рядок {y}")
        line = read_exact(s, w * 2)
        if len(line) != w * 2: raise SystemExit("SCRDIFF: обрив рядка")
        raw[y, :] = np.frombuffer(line, dtype=">u2"); rows += 1
    return raw, rows

def raw_to_rgb(raw):
    px = raw.astype(np.uint32)
    rgb = np.zeros(raw.shape + (3,), dtype=np.uint8)
    rgb[:, :, 0] = ((px >> 11) & 31) * 255 // 31
    rgb[:, :, 1] = ((px >> 5) & 63) * 255 // 63
    rgb[:, :, 2] = (px & 31) * 255 // 31
    return rgb

def png_write(path, rgb):
    h, w, _ = rgb.shape
    raw = b"".join(b"\x00" + rgb[y].tobytes() for y in range(h))
    def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))

def spectrum_db(z, nfft=256):
    n = len(z) // nfft
    w = np.hanning(nfft).astype(np.float32); w /= w.sum() * 128.0
    acc = np.zeros(nfft)
    for k in range(n):
        seg = z[k*nfft:(k+1)*nfft]; seg = seg - seg.mean()
        acc += np.abs(np.fft.fft(seg * w)) ** 2
    return 10 * np.log10(acc / max(n, 1) + 1e-12), n

def spectrum_png(path, db, freq_mhz, msps):
    W, H = 640, 240
    img = np.zeros((H, W, 3), dtype=np.uint8); img[:, :, :] = (8, 10, 20)
    sh = np.fft.fftshift(db); nfft = len(db)
    lo, hi = np.percentile(sh, 10) - 10, sh.max() + 6
    for x in range(W):
        k = int(x * nfft / W); v = (sh[k] - lo) / (hi - lo)
        y = int((1 - min(max(v, 0), 1)) * (H - 1))
        img[y:, x] = (0, 90, 50); img[y, x] = (60, 255, 120)
    for gx in range(0, W, W // 8): img[:, gx] = np.maximum(img[:, gx], (40, 44, 70))
    png_write(path, img)
    return lo, hi
