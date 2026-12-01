/* Калібрування сенсора по 4 кутах — логіка з проєкту POTUZHNE RADIO (m2ui calib, 16.09.2026): позначки з відступом 24 px,
 * дотики беруться БЕЗ поправки (cp_touch_raw_mode), тож зіпсована поправка не заважає перекалібруватись; перевірки
 * від бездумного тику — протилежні краї збігаються (<70 px), розкид по X 150..400, по Y 100..300, інакше не зберігаємо
 * й просимо повторити; тайм-аут 60 с — лишаємо типову карту. Після збереження — перевірка: точка під пальцем.
 * Сторінка займає весь екран під шапкою (позначки в кутах), свої кнопки — посередині. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cal.h"
#include "esp_heap_caps.h"
#include "es3c28p.h"
#include "lang.h"
#include "esp_timer.h"

#define LO CP_CAL_LO
#define AREA_Y 20
#define AREA_H (CP_LCD_H - AREA_Y)
#define BTN_Y 150
#define BTN_H 40
#define TIMEOUT_US 60000000
static const int cx[4] = {LO, CP_LCD_W - 1 - LO, LO, CP_LCD_W - 1 - LO};
static const int cy[4] = {LO, LO, CP_LCD_H - 1 - LO, CP_LCD_H - 1 - LO}; /* ЛВ, ПВ, ЛН, ПН */
static int step; /* 0..3 — позначки, 4 — перевірка */
static int pt[4][2];
static bool dirty, timed_out, first;
static int64_t started;
static char *msg; /* 96, у PSRAM (BSS впритул до кільця приймача) */
static int dot_x = -1, dot_y = -1;
static const struct { int x, w; str_id_t label; int key; } btn[3] = {{8, 96, S_B_BACK, 'M'}, {112, 96, S_B_AGAIN, 'G'}, {216, 96, S_BTN_RESET, 'R'}};

void cal_page_enter(bool first_boot) {
    if (!msg) msg = heap_caps_calloc(1, 96, MALLOC_CAP_SPIRAM);
    if (!msg) return;
    step = 0; dirty = true; timed_out = false; first = first_boot; msg[0] = 0;
    started = esp_timer_get_time(); dot_x = dot_y = -1;
    cp_touch_raw_mode(true);
}
void cal_page_leave(void) { cp_touch_raw_mode(false); }
bool cal_page_timed_out(void) { return timed_out; }

static void draw_cross(int x, int y, uint16_t c) {
    uint16_t *b = cp_lcd_strip();
    int x0 = x - 20 < 0 ? 0 : x - 20, y0 = y - 20 < AREA_Y ? AREA_Y : y - 20, w = 40, h = 40;
    if (x0 + w > CP_LCD_W) w = CP_LCD_W - x0;
    if (y0 + h > CP_LCD_H) h = CP_LCD_H - y0;
    cp_fill(b, w, h, cp_rgb(8, 10, 20));
    for (int i = 0; i < w; i++) if (y - y0 >= 0 && y - y0 < h) b[(y - y0) * w + i] = c;
    for (int i = 0; i < h; i++) if (x - x0 >= 0 && x - x0 < w) b[i * w + (x - x0)] = c;
    for (int i = -3; i <= 3; i++) for (int j = -3; j <= 3; j++) /* маленьке коло-мішень */
        if (i * i + j * j >= 6 && i * i + j * j <= 10 && x + i - x0 >= 0 && x + i - x0 < w && y + j - y0 >= 0 && y + j - y0 < h)
            b[(y + j - y0) * w + (x + i - x0)] = c;
    cp_lcd_blit(x0, y0, w, h, b);
}

static void draw_screen(void) {
    uint16_t *b = cp_lcd_strip();
    char s[96];
    for (int y0 = 0; y0 < AREA_H; y0 += 20) {
        int h = AREA_H - y0 < 20 ? AREA_H - y0 : 20;
        cp_fill(b, CP_LCD_W, h, cp_rgb(8, 10, 20));
        if (first) cp_text(b, CP_LCD_W, h, (CP_LCD_W - cp_text_w(T(S_CAL4_FIRST), &f12)) / 2, 40 - y0, T(S_CAL4_FIRST), cp_rgb(255, 210, 0), &f12);
        if (step < 4) snprintf(s, sizeof(s), T(S_CAL4_TAP), step + 1); else snprintf(s, sizeof(s), "%s", T(S_CAL4_OK));
        cp_text(b, CP_LCD_W, h, (CP_LCD_W - cp_text_w(s, &f16)) / 2, 62 - y0, s, cp_rgb(230, 240, 255), &f16);
        if (msg[0]) cp_text(b, CP_LCD_W, h, (CP_LCD_W - cp_text_w(msg, &f12)) / 2, 86 - y0, msg, cp_rgb(255, 210, 0), &f12);
        cp_text(b, CP_LCD_W, h, (CP_LCD_W - cp_text_w(T(S_CAL4_HINT), &f12)) / 2, 104 - y0, T(S_CAL4_HINT), cp_rgb(120, 130, 160), &f12);
        /* кнопки посередині екрана (кути зайняті позначками) */
        for (int i = 0; i < 3; i++) {
            for (int yy = 0; yy < h; yy++) {
                int y = AREA_Y + y0 + yy;
                if (y < BTN_Y || y >= BTN_Y + BTN_H) continue;
                for (int x = btn[i].x; x < btn[i].x + btn[i].w; x++)
                    b[yy * CP_LCD_W + x] = (y == BTN_Y || y == BTN_Y + BTN_H - 1 || x == btn[i].x || x == btn[i].x + btn[i].w - 1) ? cp_rgb(60, 70, 100) : cp_rgb(34, 40, 64);
            }
            const char *l = T(btn[i].label);
            cp_text(b, CP_LCD_W, h, btn[i].x + (btn[i].w - cp_text_w(l, &f16)) / 2, BTN_Y - AREA_Y + 12 - y0, l, cp_rgb(230, 240, 255), &f16);
        }
        cp_lcd_blit(0, AREA_Y + y0, CP_LCD_W, h, b);
    }
    for (int i = 0; i < 4; i++) draw_cross(cx[i], cy[i], i < step ? cp_rgb(60, 255, 120) : i == step ? cp_rgb(255, 60, 60) : cp_rgb(50, 56, 80));
}

static void finish(void) {
    int xl = (pt[0][0] + pt[2][0]) / 2, xr = (pt[1][0] + pt[3][0]) / 2;
    int yt = (pt[0][1] + pt[1][1]) / 2, yb = (pt[2][1] + pt[3][1]) / 2;
    bool ok = abs(pt[0][0] - pt[2][0]) < 70 && abs(pt[1][0] - pt[3][0]) < 70 &&
              abs(pt[0][1] - pt[1][1]) < 70 && abs(pt[2][1] - pt[3][1]) < 70 &&
              xr - xl >= 150 && xr - xl <= 400 && yb - yt >= 100 && yb - yt <= 300;
    if (!ok) {snprintf(msg, 96, "%s", T(S_CAL4_BAD)); step = 0; started = esp_timer_get_time(); return;}
    cp_touch_cal_t c = {1, (int16_t)xl, (int16_t)xr, (int16_t)yt, (int16_t)yb};
    cp_touch_set_cal(&c, true);
    cp_touch_raw_mode(false); /* перевірка — вже з поправкою */
    snprintf(msg, 96, "x %d..%d → %d..%d   y %d..%d → %d..%d", xl, xr, LO, CP_CAL_XHI, yt, yb, LO, CP_CAL_YHI);
    step = 4;
}

bool cal_page_key(int k) {
    if (k == 'R') {
        cp_touch_cal_t c = {0, LO, CP_CAL_XHI, LO, CP_CAL_YHI};
        cp_touch_set_cal(&c, true); cp_touch_raw_mode(false);
        snprintf(msg, 96, "%s", T(S_CAL_RESET)); step = 4; dirty = true; return true;
    }
    if (k == 'G') {cal_page_enter(false); return true;}
    return false;
}

/* Подія дотику від інтерфейсу: x,y — екранні (з поправкою, якщо вона ввімкнена), ux,uy — без поправки.
 * Повертає клавішу своєї кнопки ('M' — меню, 'G', 'R') або 0. */
int cal_page_event(int type, int x, int y, int ux, int uy) {
    if (type == CP_TOUCH_DOWN && y >= BTN_Y && y < BTN_Y + BTN_H)
        for (int i = 0; i < 3; i++) if (x >= btn[i].x && x < btn[i].x + btn[i].w) return btn[i].key;
    if (step < 4) {
        if (type == CP_TOUCH_DOWN) {pt[step][0] = ux; pt[step][1] = uy;}
        if (type == CP_TOUCH_UP) {step++; if (step == 4) finish(); dirty = true;}
        return 0;
    }
    if (type == CP_TOUCH_DOWN || type == CP_TOUCH_MOVE) { /* перевірка: точка під пальцем */
        if (dot_x >= 0) draw_cross(dot_x, dot_y, cp_rgb(8, 10, 20));
        dot_x = x; dot_y = y;
        draw_cross(dot_x, dot_y, cp_rgb(255, 210, 0));
    }
    return 0;
}

bool cal_page_step(void) {
    if (step < 4 && esp_timer_get_time() - started > TIMEOUT_US) {timed_out = true; return false;}
    if (dirty) {dirty = false; draw_screen(); return true;}
    return false;
}
