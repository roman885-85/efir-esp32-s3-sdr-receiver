#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Іконка настільного пульта ЕФІР: темно-синій скруглений квадрат зі спектром — як на екрані приладу.
Виклик: python3 desktop/make-icon.py   →  desktop/Resources/AppIcon.icns, AppIcon.ico, AppIcon-256.png
Потрібен лише Pillow (і iconutil з macOS для .icns)."""
import math, os, shutil, subprocess
from PIL import Image, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "Resources")
os.makedirs(OUT, exist_ok=True)
S = 1024


def icon():
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    # тло: скруглений квадрат із вертикальним градієнтом (поле 6 %, як у значків macOS)
    pad, r = 62, 200
    bg = Image.new("RGBA", (S, S))
    for y in range(S):
        t = y / S
        bg.paste((int(14 + 14 * t), int(20 + 18 * t), int(38 + 26 * t), 255), (0, y, S, y + 1))
    mask = Image.new("L", (S, S), 0)
    ImageDraw.Draw(mask).rounded_rectangle((pad, pad, S - pad, S - pad), r, fill=255)
    im.paste(bg, (0, 0), mask)
    d = ImageDraw.Draw(im)
    # тонка сітка
    for gy in (380, 520, 660):
        d.line((pad + 70, gy, S - pad - 70, gy), fill=(60, 72, 110, 255), width=4)
    # спектр: шум + три сигнали (найвищий — посередині)
    x0, x1, base = pad + 70, S - pad - 70, 800
    pts = []
    for i in range(301):
        x = x0 + (x1 - x0) * i / 300
        u = i / 300
        h = 40 + 18 * math.sin(u * 47) + 12 * math.sin(u * 113)
        h += 430 * math.exp(-((u - 0.52) / 0.045) ** 2) + 230 * math.exp(-((u - 0.25) / 0.035) ** 2) \
            + 170 * math.exp(-((u - 0.78) / 0.03) ** 2)
        pts.append((x, base - h))
    fill = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    fd = ImageDraw.Draw(fill)
    fd.polygon(pts + [(x1, base), (x0, base)], fill=(30, 140, 80, 200))
    im.alpha_composite(fill)
    glow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ImageDraw.Draw(glow).line(pts, fill=(90, 255, 150, 255), width=22, joint="curve")
    im.alpha_composite(glow.filter(ImageFilter.GaussianBlur(10)))
    d.line(pts, fill=(140, 255, 185, 255), width=12, joint="curve")
    # обріз за маскою (лінії не виходять за скруглення)
    out = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    out.paste(im, (0, 0), mask)
    return out


img = icon()
img.resize((256, 256), Image.LANCZOS).save(os.path.join(OUT, "AppIcon-256.png"))
img.save(os.path.join(OUT, "AppIcon.ico"), sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
iconset = os.path.join(OUT, "AppIcon.iconset")
shutil.rmtree(iconset, ignore_errors=True)
os.makedirs(iconset)
for n in (16, 32, 128, 256, 512):
    img.resize((n, n), Image.LANCZOS).save(os.path.join(iconset, f"icon_{n}x{n}.png"))
    img.resize((n * 2, n * 2), Image.LANCZOS).save(os.path.join(iconset, f"icon_{n}x{n}@2x.png"))
subprocess.run(["iconutil", "-c", "icns", iconset, "-o", os.path.join(OUT, "AppIcon.icns")], check=True)
shutil.rmtree(iconset)
print("іконки:", ", ".join(sorted(os.listdir(OUT))))
