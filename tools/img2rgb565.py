#!/usr/bin/env python3
"""PNG/JPEG → C-масив RGB565 (big-endian, як іде в ILI9341) без Pillow: масштабування та BMP — через macOS sips.
img2rgb565.py вхід.png вихід.h ім'я_масиву ШИРИНА ВИСОТА [фон RRGGBB]"""
import os, struct, subprocess, sys, tempfile
src, out, name, W, H = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4]), int(sys.argv[5])
bg = int(sys.argv[6], 16) if len(sys.argv) > 6 else 0x000000
tmp = tempfile.mkdtemp()
scaled = os.path.join(tmp, "s.png"); bmp = os.path.join(tmp, "s.bmp")
subprocess.run(["sips", "-Z", str(max(W, H)), src, "--out", scaled], check=True, capture_output=True)
subprocess.run(["sips", "-s", "format", "bmp", scaled, "--out", bmp], check=True, capture_output=True)
d = open(bmp, "rb").read()
off = struct.unpack_from("<I", d, 10)[0]; w, h = struct.unpack_from("<ii", d, 18); bpp = struct.unpack_from("<H", d, 28)[0]
top_down = h < 0; h = abs(h); row = (w * bpp // 8 + 3) & ~3
def px(x, y):
    yy = y if top_down else h - 1 - y
    o = off + yy * row + x * (bpp // 8)
    b, g, r = d[o], d[o + 1], d[o + 2]
    a = d[o + 3] if bpp == 32 else 255
    br, bgc, bb = bg >> 16 & 255, bg >> 8 & 255, bg & 255
    return (r * a + br * (255 - a)) // 255, (g * a + bgc * (255 - a)) // 255, (b * a + bb * (255 - a)) // 255
# вписати в W×H по центру
x0, y0 = (W - w) // 2, (H - h) // 2
vals = []
for y in range(H):
    for x in range(W):
        sx, sy = x - x0, y - y0
        r, g, b = px(sx, sy) if 0 <= sx < w and 0 <= sy < h else (bg >> 16 & 255, bg >> 8 & 255, bg & 255)
        c = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
        vals.append(((c & 0xFF) << 8) | (c >> 8))
with open(out, "w") as f:
    f.write(f"/* {name}: {W}x{H} RGB565 big-endian, згенеровано tools/img2rgb565.py з {os.path.basename(src)} */\n#pragma once\n#include <stdint.h>\n")
    f.write(f"#define {name.upper()}_W {W}\n#define {name.upper()}_H {H}\n")
    f.write(f"static const uint16_t {name}[{W*H}] = {{\n")
    for i in range(0, len(vals), 16):
        f.write("  " + ",".join(f"0x{v:04x}" for v in vals[i:i+16]) + ",\n")
    f.write("};\n")
print(f"{out}: {W}x{H} ({W*H*2} байт), джерело {w}x{h} bpp {bpp}")
