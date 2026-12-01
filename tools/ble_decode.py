#!/usr/bin/env python3
"""Прототип декодера рекламних пакетів BLE (1M PHY, GFSK) зі знімків IQ ESP-SDR (int8 I,Q, 16 MS/s).
ble_decode.py файл.cs8 --chan 37 [--offset_hz 0] [--samples 16380]
Алгоритм: зсув на offset, ФНЧ+децимація 16→4 MS/s, частотний дискримінатор, пошук преамбули+AA (0x8E89BED6, LSB першим)
по 4 фазах біта, розгортання (whitening, LFSR 7 біт, seed = канал), розбір PDU, CRC24 (init 0x555555)."""
import argparse, sys
import numpy as np

AA = 0x8E89BED6
def bits_lsb(v, n): return [(v >> i) & 1 for i in range(n)]
PREAMBLE_AA = np.array(bits_lsb(0xAA, 8) + bits_lsb(AA, 32), dtype=np.int8)

def whitening(chan, n):
    """Розгортання за специфікацією (Vol 6, Part B, 3.2): регістр 7 біт, x^7+x^4+1; позиція 0 = 1 (біт 6),
    позиції 1..6 = індекс каналу від старшого біта (біти 5..0); вихід — позиція 6 (біт 0). Перевірено на ефірі: 15/27 CRC."""
    lfsr = 0x40 | (chan & 0x3F); out = []
    for _ in range(n):
        o = lfsr & 1; out.append(o)
        lfsr = (lfsr >> 1) | (o << 6)
        if o: lfsr ^= 0x04
    return np.array(out, dtype=np.int8)

def crc24(bits):
    crc = 0x555555
    for b in bits:
        fb = ((crc >> 23) & 1) ^ b
        crc = (crc << 1) & 0xFFFFFF
        if fb: crc ^= 0x00065B  # x^24+x^10+x^9+x^6+x^4+x^3+x+1
    return crc

def demod(z, fs=16e6, sps_out=4, offset_hz=0.0):
    n = np.arange(len(z))
    if offset_hz: z = z * np.exp(-2j * np.pi * offset_hz / fs * n)
    # ФНЧ ±700 кГц: простий FIR (вікно Гемінга, 63 відводи)
    taps = 63; fc = 0.7e6 / fs
    h = np.sinc(2 * fc * (np.arange(taps) - (taps - 1) / 2)) * np.hamming(taps); h /= h.sum()
    zf = np.convolve(z, h, mode="same")
    dec = int(fs / (1e6 * sps_out))
    zd = zf[::dec]
    d = np.angle(zd[1:] * np.conj(zd[:-1]))  # рад/відлік; ±250 кГц при 4 MS/s = ±0,39 рад
    return zd, d

def find_packets(d, chan, sps=4):
    found = []
    seen_pos = set()
    pat = PREAMBLE_AA * 2 - 1
    for ph in range(sps):
        s = d[ph::sps]
        if len(s) < 60: continue
        # знак відносно ковзного середнього (прибирає розстроювання)
        k = 64
        m = np.convolve(s, np.ones(k) / k, mode="same")
        b = (s - m > 0).astype(np.int8)
        bb = b * 2 - 1
        c = np.correlate(bb, pat, mode="valid")
        for pos in np.where(c >= 38)[0]:
            key = (pos * sps + ph) // 8  # той самий пакет, знайдений у сусідній фазі біта
            if key in seen_pos: continue
            seen_pos.add(key)
            start = pos + 40
            raw = b[start:start + 8 * 42]
            if len(raw) < 16 + 24: continue
            w = whitening(chan, len(raw))
            p = raw ^ w
            hdr = p[:16]
            pdu_type = sum(int(hdr[i]) << i for i in range(4)); txadd = hdr[6]
            length = sum(int(hdr[8 + i]) << i for i in range(8))
            if length > 37 or len(p) < 16 + length * 8 + 24: continue
            payload = p[16:16 + length * 8]
            crc_bits = p[16 + length * 8:16 + length * 8 + 24]
            crc_rx = sum(int(crc_bits[i]) << (23 - i) for i in range(24))  # передається старшим бітом уперед
            crc_calc = crc24(list(hdr) + list(payload))
            found.append(dict(phase=ph, pos=int(pos), corr=int(c[pos]), type=pdu_type, txadd=int(txadd), length=length,
                              crc_ok=(crc_rx == crc_calc), payload=payload))
    return found

TYPES = {0: "ADV_IND", 1: "ADV_DIRECT_IND", 2: "ADV_NONCONN_IND", 3: "SCAN_REQ", 4: "SCAN_RSP", 5: "CONNECT_IND", 6: "ADV_SCAN_IND", 7: "ADV_EXT_IND"}

def parse_adv(p, pdu_type):
    bytes_ = [sum(int(p[8 * i + j]) << j for j in range(8)) for i in range(len(p) // 8)]
    out = {}
    if len(bytes_) >= 6:
        out["addr"] = ":".join(f"{b:02X}" for b in bytes_[5::-1])
        ad = bytes_[6:]
        i = 0
        while i < len(ad):
            L = ad[i]
            if L == 0 or i + L >= len(ad) + 1: break
            t = ad[i + 1]; v = ad[i + 2:i + 1 + L]
            if t in (0x08, 0x09): out["name"] = bytes(v).decode(errors="replace")
            elif t == 0xFF and len(v) >= 2: out["mfr"] = f"{v[1]:02X}{v[0]:02X}"
            elif t == 0x01: out["flags"] = v[0] if v else None
            i += 1 + L
    return out

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("file"); ap.add_argument("--chan", type=int, default=37)
    ap.add_argument("--offset_hz", type=float, default=0.0); ap.add_argument("--samples", type=int, default=16380)
    a = ap.parse_args()
    raw = np.fromfile(a.file, dtype=np.int8).astype(np.float32)
    z_all = raw[0::2] - 1j * raw[1::2]
    nsnap = len(z_all) // a.samples
    total = 0; good = 0; seen = {}
    for k in range(nsnap):
        z = z_all[k * a.samples:(k + 1) * a.samples]
        zd, d = demod(z, offset_hz=a.offset_hz)
        for f in find_packets(d, a.chan):
            total += 1
            info = parse_adv(f["payload"], f["type"]) if f["type"] in (0, 2, 4, 6) else {}
            if f["crc_ok"]:
                good += 1
                key = info.get("addr", "?")
                seen[key] = seen.get(key, 0) + 1
                print(f"знімок {k:3d}: {TYPES.get(f['type'], f['type'])} len={f['length']} CRC ok  {info}")
    print(f"--- {nsnap} знімків: збігів AA {total}, з вірною CRC {good}; адреси: {seen}")

if __name__ == "__main__":
    main()
