#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""TTF -> C: сгладжені (4 біт сірого) пропорційні шрифти Roboto для інтерфейсу ЕФІР.
Кожен гліф — у клітинці фіксованої висоти, з власним кроком adv (пропорційний).
Символи, яких немає в Roboto (стрілки, трикутники), беремо із запасного DejaVu.
Виклик: ttf2c.py out.h reg.ttf bold.ttf fallback.ttf name:px[:b] ...

Шрифти інтерфейсу ЕФІР (font_ui.h) — побайтно відтворюються так (потрібен лише Pillow):
  python3 tools/ttf2c.py firmware/main/boards/es3c28p/font_ui.h \
    upstream/fonts/Roboto-Regular.ttf upstream/fonts/Roboto-Bold.ttf upstream/fonts/DejaVuSans.ttf \
    f12:11 f16:14 f16b:14:b f20b:17:b f28b:24:b
Джерела (upstream/ — локальна тека сторонніх джерел, у git не входить, як і Terminus):
  Roboto Regular/Bold — Apache-2.0, github.com/googlefonts/roboto;
  DejaVu Sans — Bitstream Vera License, зміни DejaVu — суспільне надбання, dejavu-fonts.github.io."""
import sys
from PIL import Image, ImageFont, ImageDraw

WANT = sorted(set(list(range(0x20, 0x7F)) + list(range(0x400, 0x460)) + [0x490, 0x491,
    0xA0, 0xAB, 0xBB, 0xB0, 0xB1, 0xB5, 0xB7, 0xD7, 0x2013, 0x2014, 0x2018, 0x2019,
    0x201C, 0x201D, 0x2022, 0x2026, 0x2190, 0x2191, 0x2192, 0x2193, 0x2212, 0x2248,
    0x2264, 0x2265, 0x221E, 0x2302, 0x2588, 0x2591, 0x25B2, 0x25B6, 0x25BC, 0x25C0, 0x2713]))

out, reg, bold, fallback = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]


def notdef(font):
    return bytes(font.getmask("", mode="L"))  # приватний код — завжди .notdef


def has(font, cp, nd):
    if cp == 0x20:
        return True
    try:
        return bytes(font.getmask(chr(cp), mode="L")) != nd
    except Exception:
        return False


def build(name, px, is_bold):
    prim = ImageFont.truetype(bold if is_bold else reg, px)
    fb = ImageFont.truetype(fallback, px)
    nd_p, nd_f = notdef(prim), notdef(fb)
    asc, desc = prim.getmetrics()
    ch = asc + desc
    picks = []  # (cp, font, adv)
    cw = 1
    for cp in WANT:
        fnt = prim if has(prim, cp, nd_p) else (fb if has(fb, cp, nd_f) else None)
        if fnt is None:
            continue
        adv = max(0, round(fnt.getlength(chr(cp))))
        try:
            right = fnt.getbbox(chr(cp))[2]
        except Exception:
            right = adv
        cw = max(cw, adv, right)
        picks.append((cp, fnt, adv))
    cw = min(cw, px * 2 + 2)
    bpr = (cw + 1) // 2
    codes, advs, blocks = [], [], []
    for cp, fnt, adv in picks:
        img = Image.new("L", (cw, ch), 0)
        ImageDraw.Draw(img).text((0, 0), chr(cp), font=fnt, fill=255, anchor="la")
        px_ = img.load()
        bs = []
        for row in range(ch):
            for b in range(bpr):
                c0 = b * 2
                a0 = px_[c0, row] if c0 < cw else 0
                a1 = px_[c0 + 1, row] if c0 + 1 < cw else 0
                bs.append(((a0 >> 4) << 4) | (a1 >> 4))
        codes.append(cp)
        advs.append(min(adv, 255))
        blocks.append((cp, bs))
    return name, cw, ch, bpr, codes, advs, blocks


with open(out, "w", encoding="utf-8") as o:
    o.write("/* Згенеровано tools/ttf2c.py: згладжені пропорційні шрифти Roboto (Apache-2.0) "
            "+ запас DejaVu (public domain). 4 біт сірого на піксель, крок у adv[]. */\n")
    o.write('#pragma once\n#include "cfont.h"\n')
    for spec in sys.argv[5:]:
        p = spec.split(":")
        nm, px, isb = p[0], int(p[1]), len(p) > 2 and p[2] == "b"
        nm, cw, ch, bpr, codes, advs, blocks = build(nm, px, isb)
        o.write(f"static const uint16_t {nm}_codes[{len(codes)}] = {{" + ",".join(str(c) for c in codes) + "};\n")
        o.write(f"static const uint8_t {nm}_adv[{len(advs)}] = {{" + ",".join(str(a) for a in advs) + "};\n")
        o.write(f"static const uint8_t {nm}_bits[{len(blocks) * ch * bpr}] = {{\n")
        for cp, bs in blocks:
            o.write("  " + ",".join(f"0x{b:02x}" for b in bs) + f", /* U+{cp:04X} */\n")
        o.write("};\n")
        o.write(f"static const cfont_t {nm} = {{{cw}, {ch}, {bpr}, 4, {len(codes)}, "
                f"{nm}_codes, {nm}_adv, {nm}_bits}};\n")
        print(f"{nm}: {cw}x{ch} cell, bpr {bpr}, {len(codes)} glyphs, {len(blocks) * ch * bpr} bytes")
