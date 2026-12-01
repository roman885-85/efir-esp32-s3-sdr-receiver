#!/usr/bin/env python3
"""BDF (Terminus) → C-заголовок з растровими шрифтами: ASCII + кирилиця (укр/рос) + трохи знаків.
Використання: bdf2c.py out.h name:file.bdf[:лише_цифри] ..."""
import sys

WANT = sorted(set(list(range(0x20, 0x7F)) + list(range(0x400, 0x460)) + [0x490, 0x491, 0xA0, 0xAB, 0xBB, 0xB0, 0xB1, 0xB5, 0xB7, 0xD7, 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026, 0x2190, 0x2191, 0x2192, 0x2193, 0x2212, 0x2248, 0x2264, 0x2265, 0x221E, 0x2302, 0x2588, 0x2591, 0x25B2, 0x25B6, 0x25BC, 0x25C0, 0x2713]))
DIGITS = sorted(set(ord(c) for c in " 0123456789.,-+MHzkGd B"))

def parse(path):
    glyphs = {}; cell = None
    with open(path, encoding="latin-1") as f:
        it = iter(f)
        for line in it:
            if line.startswith("FONTBOUNDINGBOX"):
                cell = [int(v) for v in line.split()[1:]]
            if line.startswith("STARTCHAR"):
                enc = None; bbx = None; rows = []
                for l in it:
                    if l.startswith("ENCODING"): enc = int(l.split()[1])
                    elif l.startswith("BBX"): bbx = [int(v) for v in l.split()[1:]]
                    elif l.startswith("BITMAP"):
                        for r in it:
                            if r.startswith("ENDCHAR"): break
                            rows.append(int(r.strip(), 16))
                        break
                if enc is not None and bbx: glyphs[enc] = (bbx, rows)
    return cell, glyphs

def render(cell, bbx, rows):
    cw, ch, cx, cy = cell; w, h, xo, yo = bbx
    out = [0] * ch
    top = (cy + ch) - (yo + h)  # рядок комірки, де починається гліф
    nbytes = (w + 7) // 8
    for i, r in enumerate(rows):
        y = top + i
        if 0 <= y < ch:
            bits = r >> (nbytes * 8 - w)           # притиснути до лівого краю
            out[y] = (bits << (cw - w - xo)) & ((1 << cw) - 1) if cw >= w + xo else bits
    return out

def main():
    out = sys.argv[1]
    with open(out, "w") as o:
        o.write("/* Згенеровано tools/bdf2c.py з Terminus (SIL OFL 1.1). Бітові рядки, старший біт ліворуч. */\n#pragma once\n#include <stdint.h>\n")
        o.write("typedef struct { uint8_t w, h, bpr; uint16_t n; const uint16_t *codes; const uint8_t *bits; } cfont_t;\n")
        for spec in sys.argv[2:]:
            parts = spec.split(":"); name, path = parts[0], parts[1]
            want = DIGITS if len(parts) > 2 else WANT
            cell, glyphs = parse(path)
            cw, ch = cell[0], cell[1]; bpr = (cw + 7) // 8
            codes = [c for c in want if c in glyphs]
            o.write(f"static const uint16_t {name}_codes[{len(codes)}] = {{" + ",".join(str(c) for c in codes) + "};\n")
            o.write(f"static const uint8_t {name}_bits[{len(codes) * ch * bpr}] = {{\n")
            for c in codes:
                rows = render(cell, *glyphs[c])
                bs = []
                for r in rows:
                    r <<= bpr * 8 - cw  # вирівняти ліворуч: малювання читає від старшого біта
                    for b in range(bpr):
                        bs.append((r >> (8 * (bpr - 1 - b))) & 0xFF)
                o.write("  " + ",".join(f"0x{b:02x}" for b in bs) + f", /* U+{c:04X} */\n")
            o.write("};\n")
            o.write(f"static const cfont_t {name} = {{{cw}, {ch}, {bpr}, {len(codes)}, {name}_codes, {name}_bits}};\n")
            print(f"{name}: {cw}x{ch}, {len(codes)} glyphs, {len(codes)*ch*bpr} bytes")
main()
