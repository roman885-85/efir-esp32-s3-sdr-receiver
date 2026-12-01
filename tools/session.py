#!/usr/bin/env python3
"""Один сеанс із платою на всю перевірку: відкриття порту перезапускає плату, тож screen.py --seq не може
подивитись на знімок і вирішити, куди торкнутись далі. Тут порт відкривається один раз, а кроки дописуються по ходу.

  session.py serve ТЕКА [ПОРТ]      — тримати порт; кроки — з ТЕКА/cmd.txt, відповіді — у ТЕКА/out.txt (запускати фоном)
  session.py run ТЕКА "кроки"       — дописати рядок кроків і дочекатися виконання; друкує відповіді
  session.py run ТЕКА quit          — закрити сеанс (порт звільняється для прошивки)

Кроки — як у screen.py --seq, через «;»: tap X Y [мс] · drag X0 Y0 X1 Y1 мс · keycode N · key c · cmd КОМАНДА ·
wait СЕК · png файл. Після DRAG чекати ≥3 с (жест іде фоном, потім накат списку), інакше дотик влучить у сусідній рядок.
"""
import os, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)


def serve(d, port):
    from espsdr import open_port, handshake, cmd, screenshot, png_write
    os.makedirs(d, exist_ok=True)
    cf, of = os.path.join(d, "cmd.txt"), os.path.join(d, "out.txt")
    open(cf, "ab").close()
    log = open(of, "a", buffering=1)
    data = open(cf, "rb").read()  # нове — усе після останнього «quit» (і те, що дописали, поки плата завантажувалась)
    pos = data.rfind(b"quit\n") + 5 if b"quit\n" in data else 0
    s = open_port(port)
    log.write("INFO: %s\n" % handshake(s))
    idle = time.time()
    while True:
        with open(cf, "rb") as f:
            f.seek(pos)
            data = f.read()
        if b"\n" not in data:
            if time.time() - idle > 1800: break  # забутий сеанс — не висіти вічно
            time.sleep(0.1)
            continue
        line = data.split(b"\n", 1)[0]
        pos += len(line) + 1
        idle = time.time()
        text = line.decode("utf-8").strip()
        if text == "quit": break
        for step in [x.strip() for x in text.split(";") if x.strip()]:
            op, _, arg = step.partition(" ")
            try:
                if op in ("tap", "keycode", "key", "drag"): log.write("%s %s -> %s\n" % (op.upper(), arg, cmd(s, op.upper() + " " + arg, 8)))
                elif op == "wait": time.sleep(float(arg))
                elif op == "cmd": log.write("%s -> %s\n" % (arg, cmd(s, arg, 8)))
                elif op == "png": rgb = screenshot(s); png_write(arg, rgb); log.write("PNG %s\n" % arg)
                else: log.write("? %s\n" % step)
            except BaseException as e:  # SystemExit від read_line — не валити сеанс
                log.write("ERR %s: %r\n" % (step, e))
        log.write("DONE\n")
    try: cmd(s, "RELEASE")
    except BaseException: pass
    log.write("BYE\n")


def run(d, steps, timeout=300):
    of = os.path.join(d, "out.txt")
    def text(): return open(of, encoding="utf-8").read() if os.path.exists(of) else ""
    t0 = text(); done0 = t0.count("\nDONE") + t0.count("\nBYE")
    with open(os.path.join(d, "cmd.txt"), "a", encoding="utf-8") as f: f.write(steps + "\n")
    end = time.time() + timeout
    while time.time() < end:
        t = text()
        if t.count("\nDONE") + t.count("\nBYE") > done0: break
        time.sleep(0.2)
    print(text()[len(t0):].rstrip())


if __name__ == "__main__":
    if len(sys.argv) >= 3 and sys.argv[1] == "serve": serve(sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else "/dev/cu.usbmodemXXXX")
    elif len(sys.argv) >= 4 and sys.argv[1] == "run": run(sys.argv[2], sys.argv[3])
    else: print(__doc__)
