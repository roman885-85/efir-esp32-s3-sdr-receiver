#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Генерує firmware/main/boards/es3c28p/oui_tab.h: виробник пристрою Wi-Fi за першими трьома байтами MAC (OUI).

Джерело — реєстр IEEE у вигляді nmap-mac-prefixes (сайт IEEE відхиляє автоматичне завантаження):
  curl -L -o nmap-mac-prefixes https://raw.githubusercontent.com/nmap/nmap/master/nmap-mac-prefixes
  python3 tools/gen/oui.py nmap-mac-prefixes
Беремо лише виробників, яких варто впізнати в розділі «Розумний дім»: чипи й пристрої розумного дому (Espressif — це
Sonoff, Shelly, ESPHome, Tasmota; Tuya, Beken, Bouffalo, Gaoshengda — модулі Tuya; Xiaomi, Aqara, Broadlink…) і для
порівняння — телефони, ноутбуки, телевізори, роутери (щоб людина бачила, що це не розетка)."""
import os, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "..", "firmware", "main", "boards", "es3c28p", "oui_tab.h")

# (назва на екрані, розумний дім?, шаблон назви організації в реєстрі)
VENDORS = [
    ("Espressif", 1, r"^Espressif"),
    ("Tuya", 1, r"^Tuya"),
    ("Beken", 1, r"^Beken"),
    ("Bouffalo", 1, r"Bouffalo"),
    ("Gaoshengda", 1, r"Gaoshengda"),
    ("WinnerMicro", 1, r"Winner Micro"),
    ("Xiaomi", 1, r"Xiaomi"),
    ("Aqara", 1, r"^Lumi United"),
    ("Broadlink", 1, r"BroadLink"),
    ("Hi-Flying", 1, r"Hi-flying"),
    ("Realtek", 1, r"^Realtek"),
    ("MediaTek", 1, r"^MediaTek"),
    ("Murata", 1, r"^Murata"),
    ("Silicon Labs", 1, r"^Silicon Laboratories"),
    ("TI", 1, r"^Texas Instruments"),
    ("Microchip", 1, r"^Microchip"),
    ("Meross", 1, r"Meross"),
    ("Ogemray", 1, r"Ogemray"),
    ("Leedarson", 1, r"^Leedarson"),
    ("Philips", 1, r"^Philips Lighting|^Signify"),
    ("IKEA", 1, r"^Ikea"),
    ("Wyze", 1, r"^Wyze"),
    ("Midea", 1, r"Midea"),
    ("Haier", 1, r"^Haier"),
    ("Roborock", 1, r"Roborock"),
    ("Dreame", 1, r"^Dreame"),
    ("Hikvision", 1, r"Hikvision"),
    ("Dahua", 1, r"Dahua"),
    ("EZVIZ", 1, r"Ezviz"),
    ("Raspberry Pi", 1, r"^Raspberry Pi"),
    ("Amazon", 1, r"^Amazon Technologies"),
    ("Google", 1, r"^Google"),
    ("TP-Link", 0, r"^TP-Link|^Tp-Link|^TP-LINK"),
    ("Apple", 0, r"^Apple"),
    ("Samsung", 0, r"^Samsung Electronics"),
    ("Huawei", 0, r"^Huawei"),
    ("LG", 0, r"^LG Electronics"),
    ("Intel", 0, r"^Intel Corporate"),
    ("AzureWave", 0, r"^AzureWave"),
    ("Lite-On", 0, r"^Lite-?ON|^Liteon"),
    ("Hon Hai", 0, r"^Hon Hai"),
    ("Hisense", 0, r"^Hisense"),
    ("TCL", 0, r"^TCL"),
    ("Keenetic", 0, r"^Keenetic"),
    ("Zyxel", 0, r"^Zyxel"),
    ("Ubiquiti", 0, r"^Ubiquiti"),
]


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else "nmap-mac-prefixes"
    pats = [(i, re.compile(p, re.I)) for i, (_, _, p) in enumerate(VENDORS)]
    tab = {}
    for line in open(src, encoding="utf-8", errors="replace"):
        m = re.match(r"^([0-9A-F]{6}) (.+)$", line.strip())
        if not m: continue  # коментарі й довші префікси (MA-M, MA-S) — пропускаємо
        org = m.group(2)
        for i, p in pats:
            if p.search(org):
                tab[int(m.group(1), 16)] = i
                break
    with open(OUT, "w", encoding="utf-8") as o:
        o.write("/* Згенеровано tools/gen/oui.py з реєстру IEEE (nmap-mac-prefixes) — не правити вручну.\n"
                " * Виробник за OUI (перші три байти MAC): oui_tab — (OUI << 8) | номер, за зростанням, для двійкового пошуку. */\n#pragma once\n#include <stdint.h>\n\n")
        o.write("static const char *const oui_names[] = {" + ", ".join('"%s"' % v[0] for v in VENDORS) + "};\n")
        o.write("static const uint8_t oui_smart[] = {" + ", ".join(str(v[1]) for v in VENDORS) + "}; /* 1 — розумний дім */\n")
        o.write("#define OUI_N %d\n" % len(tab))
        o.write("static const uint32_t oui_tab[OUI_N] = {\n")
        keys = sorted(tab)
        for k in range(0, len(keys), 8):
            o.write("    " + ", ".join("0x%06X%02Xu" % (x, tab[x]) for x in keys[k:k + 8]) + ",\n")
        o.write("};\n")
    print("oui_tab.h: %d префіксів, %d виробників" % (len(tab), len(VENDORS)))
    for i, v in enumerate(VENDORS):
        n = sum(1 for x in tab.values() if x == i)
        if n == 0: print("  увага: немає префіксів для", v[0])


if __name__ == "__main__":
    main()
