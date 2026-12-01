#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Стрес-тест інтерфейсу з комп'ютера: випадкові дотики й клавіші в темпі пальця, перевірка живості командою UP?
(аптайм, причина скидання, такти інтерфейсу, етап). Зависання = плата тричі поспіль не відповідає на UP?;
перезапуск = аптайм зменшився (тоді в журналі — причина скидання й останні дії).
stress.py --port /dev/cu.usbmodemX --minutes 10 [--seed N] [--log файл] [--fast]"""
import argparse, random, time, sys, collections
from espsdr import *

ap = argparse.ArgumentParser()
ap.add_argument("--port", required=True)
ap.add_argument("--minutes", type=float, default=10)
ap.add_argument("--seed", type=int, default=1)
ap.add_argument("--log", default="stress.log")
ap.add_argument("--fast", action="store_true", help="паузи 30–200 мс замість 50–700")
a = ap.parse_args()
random.seed(a.seed)
logf = open(a.log, "a", buffering=1)
def log(*xs):
    line = time.strftime("%H:%M:%S ") + " ".join(str(x) for x in xs)
    print(line, flush=True); logf.write(line + "\n")

PAGE_KEYS = [ord(c) for c in "SCHEDXIOhw"] + [0x200, 0x201, 0x203, 0x21D, 0x230, 0x231, 0x232, 0x233, 0x234, 0x235, 0x236, 0x237]  # сторінки, Меню, Ще…, Частота, розділ Wi-Fi з «Моєю мережею» й тихим скануванням (без «Y» — калібрування зберігає карту сенсора; без 0x238 — звіт дописує файли на картку користувача)
OTHER_KEYS = [ord(c) for c in "+-<>GQy "]      # дії на сторінках
TILES = [(54, 56), (160, 56), (266, 56), (54, 129), (160, 129), (266, 129), (54, 202), (160, 202), (266, 202)]
def side_tap():  # нижній ряд кнопок (5 по 64 px) — як палець, із розкидом
    return (random.randint(2, 317), random.randint(202, 238))
def plot_tap():
    if random.random() < 0.3:  # плитки головного екрана / рядки аркуша
        x, y = random.choice(TILES); return (x + random.randint(-30, 30), y + random.randint(-20, 20))
    return (random.randint(2, 317), random.randint(22, 198))
def any_tap(): return (random.randint(0, 319), random.randint(0, 239))

import serial
lost = 0
def reconnect():
    """Порт зник: плата перезапустилась, USB перепідключився. Відкрити наново (до ~2 хв) і записати UP? — у ньому boots=
    (причини трьох останніх запусків із пам'яті RTC: відкриття порту саме скидає плату, тож реальна причина — передостання)."""
    global s, lost, last_up
    lost += 1
    try: s.close()
    except Exception: pass
    for _ in range(40):
        try: s = open_port(a.port); handshake(s); break
        except BaseException: time.sleep(2)
    else:
        log("!!! порт так і не повернувся"); sys.exit(3)
    last_up = None
    try: up = cmd(s, "UP?", 10.0)
    except BaseException as e: up = "UP? не відповів: %s" % e
    log("!! ПОРТ ЗНИК #%d (плата перезапустилась): %s; останні дії: %s" % (lost, up, "; ".join(globals().get("hist", []))))

def send(text, timeout=25.0):
    try: return cmd(s, text, timeout)
    except SystemExit: return None
    except (serial.SerialException, OSError): reconnect(); return None

s = open_port(a.port)
log("INFO:", handshake(s))
# налаштування й калібрування користувача — зберегти й повернути наприкінці (випадкові дотики їх перебирають)
cfg0 = send("CFG?") or ""; touch0 = send("TOUCH?") or ""
log("було:", cfg0); log("було:", touch0)
def restore():
    global s
    try: s.close()
    except Exception: pass
    for _ in range(40):  # після падіння порт зникає на кілька секунд (буває й довше) — відкрити наново
        try: s = open_port(a.port); handshake(s); break
        except BaseException: time.sleep(2)
    kv = dict(p.split("=", 1) for p in cfg0.split()[1:] if "=" in p)
    keys = ["gain", "vol", "bright", "lang", "filter", "avg", "flip", "peak", "marker", "dc", "step", "span", "batsave", "freq", "ext", "ref", "range",
            "lmode", "lvol", "lsql", "lstep"]  # ext — вибраний модуль; ref/range — шкала графіка; l* — «Слухати»
    have = [k for k in keys if k in kv]
    for part in (have[:8], have[8:16], have[16:]):  # рядок команди плати — до 128 символів: кількома SET
        if part: log("повертаю:", send("SET " + " ".join("%s=%s" % (k, kv[k]) for k in part)))
    m = re.search(r"cal=(\d):(-?\d+)\.\.(-?\d+)/(-?\d+)\.\.(-?\d+)", touch0)
    if m: log("калібрування:", send("CALSET %s %s %s %s %s" % m.groups()))
    now = dict(p.split("=", 1) for p in (send("CFG?") or "").split()[1:] if "=" in p)  # «моя мережа» й тихе сканування — окремі ключі NVS
    if "quiet" in kv and now.get("quiet") not in (None, kv["quiet"]): log("тихе сканування:", send("KEYCODE %d" % 0x237))
    if kv.get("mynet") == "0" and now.get("mynet") not in (None, "0"): log("моя мережа:", send("KEYCODE %d" % 0x236))
    send("KEYCODE 512")  # на головний екран
import atexit, re
atexit.register(restore)
last_up = None; reboots = 0; noreply = 0; actions = 0; hist = collections.deque(maxlen=40)
def check_up():
    global last_up, reboots, noreply
    r = send("UP?", 25.0)
    if r is None or not r.startswith("UP "):
        noreply += 1; log("!! немає відповіді на UP? (%d):" % noreply, r); return False
    noreply = 0
    kv = dict(p.split("=", 1) for p in r.split()[1:] if "=" in p)
    ms = int(kv.get("ms", "0"))
    if last_up is not None and ms < last_up:
        reboots += 1; log("!! ПЕРЕЗАПУСК #%d: %s; останні дії: %s" % (reboots, r, "; ".join(hist)))
    last_up = ms
    return r

t_end = time.time() + a.minutes * 60
log("старт:", check_up())
while time.time() < t_end:
    r = random.random()
    if r < 0.35: x, y = side_tap(); act = "TAP %d %d %d" % (x, y, random.choice([40, 80, 150, 300]))
    elif r < 0.55: x, y = plot_tap(); act = "TAP %d %d %d" % (x, y, random.choice([40, 120, 600, 1200]))
    elif r < 0.65: x, y = any_tap(); act = "TAP %d %d 60" % (x, y)
    elif r < 0.85: act = "KEYCODE %d" % random.choice(PAGE_KEYS)
    else: act = "KEYCODE %d" % random.choice(OTHER_KEYS)
    if random.random() < 0.12:  # ведення пальцем: прокрутка списків/описів, перестройка спектра
        x0, y0 = random.randint(20, 300), random.randint(30, 190)
        act = "DRAG %d %d %d %d %d" % (x0, y0, x0 + random.randint(-120, 120), max(22, min(198, y0 + random.randint(-150, 150))), random.randint(120, 500))
    hist.append(act); actions += 1
    if send(act, 25.0) is None: log("!! без відповіді:", act)
    if act.startswith("TAP") and random.random() < 0.25:  # подвійний дотик, як палець
        time.sleep(random.uniform(0.06, 0.15)); send(act, 25.0); hist.append("(повтор)")
    time.sleep(random.uniform(0.03, 0.2) if a.fast else random.uniform(0.05, 0.7))
    if actions % 5 == 0:
        up = send("UP?", 25.0) or ""
        if " page=9 " in up:  # калібрування (через рядок налаштувань) — одразу на головний, щоб випадкові дотики не зберегли карту
            send("KEYCODE 512"); hist.append("(з калібрування — на головний)")
    if actions % 5 == 0 and not check_up():
        time.sleep(3)
        if not check_up():
            time.sleep(5)
            if not check_up():
                log("!!! ЗАВИСАННЯ після %d дій; останні дії: %s" % (actions, "; ".join(hist)))
                t0 = time.time(); tail = b""
                while time.time() - t0 < 10: tail += s.read(4096) or b""
                log("вивід плати:", tail.decode(errors="replace")[-2000:])
                sys.exit(2)
    if actions % 50 == 0: log("дій %d, перезапусків %d | %s | %s" % (actions, reboots, check_up(), send("HEAP?")))
log("КІНЕЦЬ: дій %d, перезапусків %d, зникнень порту %d, %s" % (actions, reboots, lost, check_up()))
send("RELEASE")
sys.exit(1 if reboots else 0)
