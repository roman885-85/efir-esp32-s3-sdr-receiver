#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Перевірка рядків меню ЕФІР (firmware/main/boards/es3c28p/lang.h) — лише читає файли.

Що перевіряє:
  1. кількість ідентифікаторів S_* у enum = кількість рядків у масиві uk = у масиві en
     (інакше T(S_X) повертає чужий рядок або NULL — падіння на пристрої);
  2. для кожного S_* — однакова послідовність специфікаторів printf у uk і en
     (інакше snprintf читає не той аргумент — сміття або падіння).
Запуск: python3 tools/check_lang.py   → код виходу 0 — усе добре, 1 — є помилки.
"""
import io, os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LANG = os.path.join(ROOT, "firmware", "main", "boards", "es3c28p", "lang.h")
# без флагу «пробіл»: «1,5 % часу» / «1.5 % of time» — це текст із відсотком, а не специфікатор
SPEC = re.compile(r"%(?:%|[-+#0]*(?:\d+|\*)?(?:\.(?:\d+|\*))?(?:hh|h|ll|l|L|z|j|t)?([diouxXeEfFgGaAcspn]))")


def strip_comments(s):
    out, i, n = [], 0, len(s)
    while i < n:
        if s.startswith("//", i):
            j = s.find("\n", i)
            i = n if j < 0 else j
        elif s.startswith("/*", i):
            j = s.find("*/", i + 2)
            i = n if j < 0 else j + 2
        elif s[i] == '"':
            j = i + 1
            while j < n and s[j] != '"':
                j += 2 if s[j] == "\\" else 1
            out.append(s[i:j + 1]); i = j + 1
        else:
            out.append(s[i]); i += 1
    return "".join(out)


def elements(block):
    """Елементи ініціалізатора: сусідні літерали зливаються в один (як у C), кома розділяє."""
    items, cur, i, n = [], None, 0, len(block)
    while i < n:
        c = block[i]
        if c == '"':
            j = i + 1
            while j < n and block[j] != '"':
                j += 2 if block[j] == "\\" else 1
            lit = block[i + 1:j]
            cur = lit if cur is None else cur + lit
            i = j + 1
        elif c == ",":
            if cur is not None:
                items.append(cur)
            cur = None; i += 1
        else:
            i += 1
    if cur is not None:
        items.append(cur)
    return items


def main():
    src = strip_comments(io.open(LANG, encoding="utf-8").read())
    enum_part = src.split("} str_id_t", 1)[0]
    enum_body = enum_part[enum_part.rfind("{") + 1:]
    ids = [t for t in re.findall(r"\b(S_[A-Z0-9_]+)\b", enum_body) if t != "S_COUNT"]
    body = src.split("ui_strings[2][S_COUNT]", 1)[1]
    body = body[body.find("{") + 1:]
    blocks, depth, cur = [], 0, []
    for ch in body:
        if ch == "{":
            depth += 1
            if depth == 1:
                cur = []
                continue
        elif ch == "}":
            if depth == 1:
                blocks.append("".join(cur))
            depth -= 1
            if depth < 0:
                break
            continue
        if depth >= 1:
            cur.append(ch)
    if len(blocks) < 2:
        print("ПОМИЛКА: не знайдено два масиви ui_strings (uk, en)"); return 1
    uk, en = elements(blocks[0]), elements(blocks[1])
    errs = 0
    print("enum: %d · uk: %d · en: %d" % (len(ids), len(uk), len(en)))
    if not (len(ids) == len(uk) == len(en)):
        print("ПОМИЛКА: кількості не збігаються"); errs += 1
    for k in range(min(len(ids), len(uk), len(en))):
        su = [m for m in SPEC.findall(uk[k]) if m]
        se = [m for m in SPEC.findall(en[k]) if m]
        if su != se:
            print("ПОМИЛКА %s: uk %s ≠ en %s" % (ids[k], su, se)); errs += 1
    print("ОК" if not errs else "помилок: %d" % errs)
    return 1 if errs else 0


if __name__ == "__main__":
    sys.exit(main())
