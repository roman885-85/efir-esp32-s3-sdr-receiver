/* Значки (див. icons.h): прості фігури, зрозумілі з одного кадру, і легкий рух на плитках — як у мультимедійних меню. */
#include <math.h>
#include <stdlib.h>
#include "icons.h"
#include "sdr_view.h"

static inline void px(uint16_t *b, int w, int h, int x, int y, uint16_t c) { if (x >= 0 && x < w && y >= 0 && y < h) b[y * w + x] = c; }
static void dot(uint16_t *b, int w, int h, int x, int y, int r, uint16_t c) {
    for (int dy = -r; dy <= r; dy++) for (int dx = -r; dx <= r; dx++) if (dx * dx + dy * dy <= r * r + r / 2) px(b, w, h, x + dx, y + dy, c);
}
/* лінія товщиною th (1, 2 або 3) */
static void line(uint16_t *b, int w, int h, int x0, int y0, int x1, int y1, int th, uint16_t c) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (;;) {
        if (th >= 3) dot(b, w, h, x0, y0, 1, c);
        else {px(b, w, h, x0, y0, c); if (th == 2) {px(b, w, h, x0 + 1, y0, c); px(b, w, h, x0, y0 + 1, c);}}
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) {err += dy; x0 += sx;}
        if (e2 <= dx) {err += dx; y0 += sy;}
    }
}
/* дуга: градуси, 0 — праворуч, кут росте за годинниковою стрілкою (вісь y донизу) */
static void arc(uint16_t *b, int w, int h, int cx, int cy, int r, int a0, int a1, int th, uint16_t c) {
    int px0 = 0, py0 = 0;
    for (int a = a0; a <= a1; a += 5) {
        float t = a * 3.14159265f / 180;
        int x = cx + (int)lroundf(r * cosf(t)), y = cy + (int)lroundf(r * sinf(t));
        if (a > a0) line(b, w, h, px0, py0, x, y, th, c);
        px0 = x; py0 = y;
    }
}
static void circle(uint16_t *b, int w, int h, int cx, int cy, int r, int th, uint16_t c) { arc(b, w, h, cx, cy, r, 0, 360, th, c); }
static void rect(uint16_t *b, int w, int h, int x, int y, int rw, int rh, uint16_t c) { for (int j = 0; j < rh; j++) for (int i = 0; i < rw; i++) px(b, w, h, x + i, y + j, c); }
static void frame(uint16_t *b, int w, int h, int x, int y, int rw, int rh, uint16_t c) {
    for (int i = 0; i < rw; i++) {px(b, w, h, x + i, y, c); px(b, w, h, x + i, y + rh - 1, c);}
    for (int j = 0; j < rh; j++) {px(b, w, h, x, y + j, c); px(b, w, h, x + rw - 1, y + j, c);}
}
/* заповнений трикутник (по рядках) */
static void tri(uint16_t *b, int w, int h, int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c) {
    int ymin = y0, ymax = y0;
    if (y1 < ymin) ymin = y1;
    if (y2 < ymin) ymin = y2;
    if (y1 > ymax) ymax = y1;
    if (y2 > ymax) ymax = y2;
    const int ex[3][4] = {{x0, y0, x1, y1}, {x1, y1, x2, y2}, {x2, y2, x0, y0}};
    for (int y = ymin; y <= ymax; y++) {
        int lo = 1 << 30, hi = -(1 << 30);
        for (int k = 0; k < 3; k++) {
            int ax = ex[k][0], ay = ex[k][1], bx = ex[k][2], by = ex[k][3];
            if (ay == by) {if (y == ay) {if (ax < lo) lo = ax; if (bx < lo) lo = bx; if (ax > hi) hi = ax; if (bx > hi) hi = bx;} continue;}
            if ((y >= ay && y <= by) || (y >= by && y <= ay)) {int x = ax + (bx - ax) * (y - ay) / (by - ay); if (x < lo) lo = x; if (x > hi) hi = x;}
        }
        for (int x = lo; x <= hi; x++) px(b, w, h, x, y, c);
    }
}

/* Відтінок кольору плитки: k = 1 — повний, менше — темніше (плавні переходи замість блимання). */
static uint16_t shade(const uint8_t rgb[3], float k) {
    if (k < 0) k = 0;
    if (k > 1) k = 1;
    return sv_rgb((unsigned)(rgb[0] * k), (unsigned)(rgb[1] * k), (unsigned)(rgb[2] * k));
}
static float wave01(float x) { return 0.5f + 0.5f * sinf(x); }

/* Анімації — мінімалістичні й плавні (побажання користувача 17.10): повільне «дихання» яскравості та спокійний рух,
 * без блимання; швидкість задана часом t у секундах, тож не залежить від частоти кадрів. */
void icon_draw(int kind, uint16_t *b, int w, int h, int cx, int cy, float t, const uint8_t rgb[3]) {
    (void) t;                                   /* значки статичні: єдиний стиль, лінія 2 px, габарит ~26 px, без руху */
    const uint16_t c = shade(rgb, 1.0f), dim = shade(rgb, 0.40f);
    switch (kind) {
    case ICON_SPEC: {                           /* спектр: гострі піки сигналів над віссю */
        line(b, w, h, cx - 14, cy + 11, cx + 14, cy + 11, 2, dim);
        static const int pxk[3] = {-10, 0, 10}, pkh[3] = {11, 18, 8};
        for (int i = 0; i < 3; i++) {
            line(b, w, h, cx + pxk[i] - 5, cy + 10, cx + pxk[i], cy + 10 - pkh[i], 2, c);
            line(b, w, h, cx + pxk[i], cy + 10 - pkh[i], cx + pxk[i] + 5, cy + 10, 2, c);
        }
        break;
    }
    case ICON_PANO: {                           /* панорама: пагорби й сонце над віссю (увесь діапазон) */
        line(b, w, h, cx - 14, cy + 11, cx + 14, cy + 11, 2, dim);
        const int hx[6] = {-14, -8, -3, 3, 9, 14}, hy[6] = {11, 1, 6, -5, 4, 11};
        for (int i = 0; i < 5; i++) line(b, w, h, cx + hx[i], cy + hy[i], cx + hx[i + 1], cy + hy[i + 1], 2, c);
        circle(b, w, h, cx + 9, cy - 8, 3, 2, c);
        break;
    }
    case ICON_LISTEN: {                         /* гучномовець контуром і дві хвилі звуку */
        line(b, w, h, cx - 13, cy - 4, cx - 13, cy + 4, 2, c);
        line(b, w, h, cx - 13, cy - 4, cx - 8, cy - 4, 2, c);
        line(b, w, h, cx - 13, cy + 4, cx - 8, cy + 4, 2, c);
        line(b, w, h, cx - 8, cy - 4, cx - 2, cy - 11, 2, c);
        line(b, w, h, cx - 2, cy - 11, cx - 2, cy + 11, 2, c);
        line(b, w, h, cx - 2, cy + 11, cx - 8, cy + 4, 2, c);
        arc(b, w, h, cx - 1, cy, 6, -45, 45, 2, c);
        arc(b, w, h, cx - 1, cy, 11, -45, 45, 2, c);
        break;
    }
    case ICON_CHAN: {                           /* Wi-Fi: крапка й три дуги сигналу */
        dot(b, w, h, cx, cy + 10, 2, c);
        for (int k = 0; k < 3; k++) arc(b, w, h, cx, cy + 10, 6 + k * 6, 225, 315, 2, c);
        break;
    }
    case ICON_HUNT: {                           /* приціл: коло, риски й центр */
        circle(b, w, h, cx, cy, 11, 2, c);
        line(b, w, h, cx - 16, cy, cx - 12, cy, 2, c); line(b, w, h, cx + 12, cy, cx + 16, cy, 2, c);
        line(b, w, h, cx, cy - 16, cx, cy - 12, 2, c); line(b, w, h, cx, cy + 12, cx, cy + 16, 2, c);
        dot(b, w, h, cx, cy, 2, c);
        break;
    }
    case ICON_DECODE: {                         /* цифровий сигнал: імпульс (декодування) */
        const int px6[9] = {-13, -13, -7, -7, -1, -1, 5, 5, 13}, py6[9] = {8, -8, -8, 8, 8, -8, -8, 8, 8};
        for (int i = 0; i < 8; i++) line(b, w, h, cx + px6[i], cy + py6[i], cx + px6[i + 1], cy + py6[i + 1], 2, c);
        break;
    }
    case ICON_EXT: {                            /* мікросхема: контур, ядро й виводи */
        for (int d = 0; d < 2; d++) frame(b, w, h, cx - 9 + d, cy - 9 + d, 18 - 2 * d, 18 - 2 * d, c); /* рамка 2 px */
        frame(b, w, h, cx - 4, cy - 4, 8, 8, c);
        for (int k = 0; k < 3; k++) {
            int o = -6 + k * 6;
            line(b, w, h, cx + o, cy - 13, cx + o, cy - 10, 2, c); line(b, w, h, cx + o, cy + 9, cx + o, cy + 12, 2, c);
            line(b, w, h, cx - 13, cy + o, cx - 10, cy + o, 2, c); line(b, w, h, cx + 9, cy + o, cx + 12, cy + o, 2, c);
        }
        break;
    }
    case ICON_SET: {                            /* шестерня: коло, вісім зубців, вісь */
        circle(b, w, h, cx, cy, 8, 2, c);
        for (int k = 0; k < 8; k++) {
            float a = k * 45 * 3.14159265f / 180, co = cosf(a), si = sinf(a);
            line(b, w, h, cx + (int)lroundf(8 * co), cy + (int)lroundf(8 * si), cx + (int)lroundf(13 * co), cy + (int)lroundf(13 * si), 2, c);
        }
        dot(b, w, h, cx, cy, 2, c);
        break;
    }
    case ICON_SMART: {                          /* будиночок і сигнал усередині */
        line(b, w, h, cx - 12, cy - 2, cx, cy - 13, 2, c);
        line(b, w, h, cx, cy - 13, cx + 12, cy - 2, 2, c);
        line(b, w, h, cx - 9, cy - 3, cx - 9, cy + 12, 2, c);
        line(b, w, h, cx + 9, cy - 3, cx + 9, cy + 12, 2, c);
        line(b, w, h, cx - 9, cy + 12, cx + 9, cy + 12, 2, c);
        dot(b, w, h, cx, cy + 7, 2, c);
        arc(b, w, h, cx, cy + 7, 5, 225, 315, 2, c); arc(b, w, h, cx, cy + 7, 9, 225, 315, 2, c);
        break;
    }
    case ICON_INTERF: {                         /* блискавка над хвилею (перешкоди) */
        for (int x = -14; x < 14; x++) line(b, w, h, cx + x, cy + 9 + (int)lroundf(3.0f * sinf(x * 0.5f)), cx + x + 1, cy + 9 + (int)lroundf(3.0f * sinf((x + 1) * 0.5f)), 2, dim);
        line(b, w, h, cx + 4, cy - 13, cx - 4, cy - 1, 2, c);
        line(b, w, h, cx - 4, cy - 1, cx + 4, cy - 1, 2, c);
        line(b, w, h, cx + 4, cy - 1, cx - 3, cy + 7, 2, c);
        break;
    }
    case ICON_HELP: {                           /* знак питання */
        arc(b, w, h, cx, cy - 5, 6, 180, 405, 2, c);
        line(b, w, h, cx + 4, cy - 2, cx, cy + 4, 2, c);
        line(b, w, h, cx, cy + 4, cx, cy + 6, 2, c);
        dot(b, w, h, cx, cy + 11, 2, c);
        break;
    }
    default: break;
    }
}
void icon_small(int kind, uint16_t *b, int w, int h, int cx, int cy, uint16_t c, uint16_t bg) {
    switch (kind) {
    case SI_HOME: tri(b, w, h, cx - 9, cy - 1, cx, cy - 9, cx + 9, cy - 1, c); rect(b, w, h, cx - 6, cy - 1, 13, 9, c); rect(b, w, h, cx - 1, cy + 3, 3, 5, bg); break;
    case SI_MORE: for (int k = -1; k <= 1; k++) dot(b, w, h, cx + k * 7, cy, 2, c); break;
    case SI_LEFT: tri(b, w, h, cx + 5, cy - 8, cx - 6, cy, cx + 5, cy + 8, c); break;
    case SI_RIGHT: tri(b, w, h, cx - 5, cy - 8, cx + 6, cy, cx - 5, cy + 8, c); break;
    case SI_BACK: line(b, w, h, cx + 8, cy, cx - 7, cy, 3, c); line(b, w, h, cx - 7, cy, cx - 1, cy - 6, 3, c); line(b, w, h, cx - 7, cy, cx - 1, cy + 6, 3, c); break;
    case SI_UP: tri(b, w, h, cx - 8, cy + 5, cx, cy - 6, cx + 8, cy + 5, c); break;
    case SI_DOWN: tri(b, w, h, cx - 8, cy - 5, cx, cy + 6, cx + 8, cy - 5, c); break;
    case SI_SPEAKER:
        rect(b, w, h, cx - 9, cy - 3, 4, 7, c); tri(b, w, h, cx - 6, cy - 3, cx, cy - 8, cx, cy + 8, c); tri(b, w, h, cx - 6, cy + 3, cx, cy + 8, cx - 6, cy - 3, c);
        arc(b, w, h, cx + 1, cy, 4, -45, 45, 1, c); arc(b, w, h, cx + 1, cy, 8, -45, 45, 2, c); break;
    case SI_TRASH:
        line(b, w, h, cx - 8, cy - 6, cx + 8, cy - 6, 2, c); rect(b, w, h, cx - 2, cy - 9, 5, 2, c);
        rect(b, w, h, cx - 6, cy - 4, 13, 12, c); for (int k = -3; k <= 3; k += 3) line(b, w, h, cx + k, cy - 2, cx + k, cy + 5, 1, bg); break;
    case SI_PAUSE: rect(b, w, h, cx - 6, cy - 7, 4, 15, c); rect(b, w, h, cx + 2, cy - 7, 4, 15, c); break;
    case SI_SPEC: {
        static const int8_t xy[12] = {-9, 7, -5, 2, -2, -8, 1, 4, 4, -3, 9, 7};
        for (int k = 0; k < 5; k++) line(b, w, h, cx + xy[2 * k], cy + xy[2 * k + 1], cx + xy[2 * k + 2], cy + xy[2 * k + 3], 2, c);
        line(b, w, h, cx - 9, cy + 8, cx + 9, cy + 8, 1, c); break;
    }
    case SI_BARS: {static const int8_t hh[4] = {6, 11, 15, 8}; for (int k = 0; k < 4; k++) rect(b, w, h, cx - 9 + k * 5, cy + 8 - hh[k], 4, hh[k], c); break;}
    case SI_WIFI: dot(b, w, h, cx, cy + 6, 2, c); for (int k = 0; k < 3; k++) arc(b, w, h, cx, cy + 6, 5 + k * 5, 225, 315, 2, c); break;
    case SI_BOLT: line(b, w, h, cx + 4, cy - 9, cx - 3, cy, 3, c); line(b, w, h, cx - 3, cy, cx + 3, cy, 3, c); line(b, w, h, cx + 3, cy, cx - 3, cy + 9, 3, c); break;
    case SI_RESET: arc(b, w, h, cx, cy, 7, 30, 320, 2, c); tri(b, w, h, cx + 2, cy - 11, cx + 10, cy - 6, cx + 3, cy - 2, c); break;
    case SI_TARGET: circle(b, w, h, cx, cy, 7, 2, c); line(b, w, h, cx - 10, cy, cx - 4, cy, 2, c); line(b, w, h, cx + 4, cy, cx + 10, cy, 2, c);
        line(b, w, h, cx, cy - 10, cx, cy - 4, 2, c); line(b, w, h, cx, cy + 4, cx, cy + 10, 2, c); dot(b, w, h, cx, cy, 1, c); break;
    case SI_LOCK: arc(b, w, h, cx, cy - 2, 5, 180, 360, 2, c); line(b, w, h, cx - 5, cy - 2, cx - 5, cy, 2, c); line(b, w, h, cx + 5, cy - 2, cx + 5, cy, 2, c);
        rect(b, w, h, cx - 7, cy, 15, 9, c); rect(b, w, h, cx, cy + 3, 2, 3, bg); break;
    case SI_NOTE: dot(b, w, h, cx - 3, cy + 5, 3, c); line(b, w, h, cx, cy + 5, cx, cy - 8, 2, c); line(b, w, h, cx, cy - 8, cx + 7, cy - 4, 2, c); break;
    case SI_CHIP: frame(b, w, h, cx - 6, cy - 6, 13, 13, c); rect(b, w, h, cx - 3, cy - 3, 7, 7, c);
        for (int k = -4; k <= 4; k += 4) {line(b, w, h, cx + k, cy - 9, cx + k, cy - 7, 1, c); line(b, w, h, cx + k, cy + 7, cx + k, cy + 9, 1, c);
                                           line(b, w, h, cx - 9, cy + k, cx - 7, cy + k, 1, c); line(b, w, h, cx + 7, cy + k, cx + 9, cy + k, 1, c);} break;
    case SI_CHECK: line(b, w, h, cx - 8, cy, cx - 3, cy + 6, 3, c); line(b, w, h, cx - 3, cy + 6, cx + 8, cy - 7, 3, c); break;
    case SI_RADAR: dot(b, w, h, cx - 7, cy + 7, 2, c); for (int k = 0; k < 3; k++) arc(b, w, h, cx - 7, cy + 7, 6 + k * 5, 270, 360, 2, c); break;
    case SI_GEAR: circle(b, w, h, cx, cy, 5, 2, c);
        for (int k = 0; k < 8; k++) {float a = k * 0.785398f; line(b, w, h, cx + (int)lroundf(5 * cosf(a)), cy + (int)lroundf(5 * sinf(a)), cx + (int)lroundf(9 * cosf(a)), cy + (int)lroundf(9 * sinf(a)), 2, c);} break;
    case SI_WAVE: for (int x = -9; x < 9; x++) line(b, w, h, cx + x, cy + (int)lroundf(6 * sinf(x * 0.7f)), cx + x + 1, cy + (int)lroundf(6 * sinf((x + 1) * 0.7f)), 2, c); break;
    case SI_KEYPAD: for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) rect(b, w, h, cx + i * 6 - 2, cy + j * 6 - 2, 4, 4, c); break;
    case SI_INFO: circle(b, w, h, cx, cy, 9, 2, c); dot(b, w, h, cx, cy - 5, 1, c); rect(b, w, h, cx - 1, cy - 1, 3, 7, c); break;
    case SI_EXPAND: /* на весь екран: чотири кутики */
        for (int sx = -1; sx <= 1; sx += 2) for (int sy = -1; sy <= 1; sy += 2) {
            int x = cx + sx * 9, y = cy + sy * 7;
            line(b, w, h, x, y, x - sx * 5, y, 2, c); line(b, w, h, x, y, x, y - sy * 4, 2, c);
        }
        break;
    default: break;
    }
}

void icon_battery(uint16_t *b, int w, int h, int x, int y, int pct, int charging, uint16_t fill, uint16_t edge, uint16_t bolt) {
    frame(b, w, h, x, y, 22, 11, edge);
    rect(b, w, h, x + 22, y + 3, 2, 5, edge);
    if (pct >= 0) {
        int fw = pct * 18 / 100;
        if (fw < 1 && pct > 0) fw = 1;
        rect(b, w, h, x + 2, y + 2, fw, 7, fill);
    }
    if (charging) { /* блискавка поверх */
        line(b, w, h, x + 12, y + 1, x + 8, y + 5, 2, bolt);
        line(b, w, h, x + 8, y + 5, x + 13, y + 5, 2, bolt);
        line(b, w, h, x + 13, y + 5, x + 9, y + 10, 2, bolt);
    }
}
