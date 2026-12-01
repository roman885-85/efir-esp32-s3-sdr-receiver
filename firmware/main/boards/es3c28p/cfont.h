/* Опис растрового шрифту для інтерфейсу.
   bpp — біт на піксель: 1 (чорно-білий Terminus) або 4 (сіре згладжування, Roboto).
   adv — крок кожного гліфа в пікселях (пропорційний шрифт); NULL — моноширинний, крок w.
   bits — гліфи поспіль, клітинка w×h, рядок = bpr байтів. */
#pragma once
#include <stdint.h>

typedef struct {
    uint8_t w, h, bpr, bpp;
    uint16_t n;
    const uint16_t *codes;
    const uint8_t *adv;   /* NULL — моноширинний */
    const uint8_t *bits;
} cfont_t;
