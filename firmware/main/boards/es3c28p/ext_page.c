/* Сторінка «Модулі» (див. ext.h). Три вигляди: ІНФО (модуль, підключення, стан перевірки), СКАН (стовпчики рівня по
 * діапазону: дБм для чипів RadioLib, так/ні для детектора носія nRF24, мВ RSSI для RX5808/TA8804), ПАКЕТИ (останні
 * прийняті пакети LoRa / nRF24). Тип модуля зберігається в NVS ("es3c28p"/"ext"). */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "ext_page.h"
#include "ext.h"
#include "ook.h"
#include "es3c28p.h"
#include "lang.h"
#include "esp_timer.h"
#include "nvs.h"
#include "esp_heap_caps.h"

#define PLOT_W 320
#define PLOT_Y 20
#define PLOT_H 166 /* до y185: рядок підказки 186–199 лишається видимим (раніше зафарбовувався) */
#define NLINES 9
#define POINTS_PER_STEP 6

static int type = EXT_NONE, band, view; /* EXT_NONE — вбудований приймач (типово) */ /* view: 0 інфо, 1 скан, 2 пакети */
static bool ready, dirty = true;
static char *status; /* 128, у PSRAM (BSS впритул до кільця приймача) */
static float *levels;            /* PLOT_W, у PSRAM (внутрішня BSS впритул до кільця приймача) */
static int unit, scan_col;
static float peak_val, peak_mhz;
static char (*lines)[96];        /* NLINES рядків, у PSRAM */
static int nlines;
static unsigned packets;
static int64_t last_rx_us;
static char *preset_name; /* 64, у PSRAM (BSS впритул до кільця приймача) */
static ook_state_t *ook;        /* пульти: стан декодера у PSRAM */
static unsigned ook_words;
static int64_t ook_drawn_us;
#define OOK_MHZ 433.92f

void ext_page_load(void) {
    if (!status) status = heap_caps_calloc(1, 128, MALLOC_CAP_SPIRAM);
    if (!preset_name) preset_name = heap_caps_calloc(1, 64, MALLOC_CAP_SPIRAM);
    nvs_handle_t h; uint8_t v = 0; 
    if (nvs_open("es3c28p", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u8(h, "ext", &v) == ESP_OK && v < EXT_COUNT) type = v;
        nvs_close(h);
    }
}
static void save_type(void) {
    nvs_handle_t h;
    if (nvs_open("es3c28p", NVS_READWRITE, &h) == ESP_OK) {nvs_set_u8(h, "ext", (uint8_t)type); nvs_commit(h); nvs_close(h);}
}

void ext_page_enter(void) {
    if (!levels) {levels = heap_caps_malloc(PLOT_W * sizeof(float), MALLOC_CAP_SPIRAM); lines = heap_caps_malloc(NLINES * 96, MALLOC_CAP_SPIRAM);}
    view = 0; dirty = true; if (!status[0]) status[0] = 0; /* «не перевірено» — мовою, що діє зараз */ }
static void ook_stop(void) { if (view == 3) {ook_gpio_stop(); ext_ook_direct(OOK_MHZ, false);} }
void ext_page_leave(void) { ook_stop(); ext_end(); ready = false; view = 0; }
int ext_page_type(void) { return type; }
int ext_page_band(void) { return band; }
static void scan_reset(void);
void ext_page_set_band(int b) {
    const ext_band_t *bb; int n = ext_bands(type, &bb);
    if (b < 0 || b >= n || b == band) return;
    band = b; if (levels) scan_reset();
    dirty = true;
}
void ext_page_set_preset(int i) {
    ext_lora_t p;
    const char *nm = ext_lora_preset_pick(i, &p);
    if (!nm) return;
    snprintf(preset_name, 64, "%s", nm);
    if (view == 2) ext_rx_start(p.mhz);
    dirty = true;
}
void ext_page_set_type(int t) { /* як 'N', але одразу потрібний тип */
    if (t < 0 || t >= EXT_COUNT || t == type) return;
    ook_stop(); ext_end(); ready = false; type = t; band = 0; save_type();
    if (status) status[0] = 0;
    view = 0; dirty = true;
}
void ext_page_redraw(void) { dirty = true; }

static void probe(void) {
    if (type == EXT_NONE) { /* вбудований приймач — завжди є */
        ready = true; snprintf(status, 128, T(S_EXT_INT_OK), (unsigned)sdr_local_freq()); cp_led_set(0, 40, 0); dirty = true; return;
    }
    int st = ext_begin(type, status, 128);
    ready = st == 0;
    if (ready) cp_led_set(0, 40, 0); else cp_led_set(40, 0, 0);
    dirty = true;
}

static void scan_reset(void) {
    for (int x = 0; x < PLOT_W; x++) levels[x] = NAN;
    scan_col = 0; peak_val = -1e9f; peak_mhz = 0;
}

static float col_mhz(int x) {
    const ext_band_t *b; int n = ext_bands(type, &b);
    if (!n) return 0;
    const ext_band_t *bb = &b[band % n];
    return bb->lo + (bb->hi - bb->lo) * x / (PLOT_W - 1);
}

bool ext_page_key(int k) {
    switch (k) {
    case 'N': ook_stop(); ext_end(); ready = false; type = (type + 1) % EXT_COUNT; band = 0; save_type();
        status[0] = 0; /* «не перевірено» — мовою, що діє зараз */ view = 0; dirty = true; return true;
    case 'P': probe(); view = 0; return true;
    case 'A':
        if (type == EXT_NONE) {snprintf(status, 128, "%s", T(S_EXT_INT_USE)); view = 0; dirty = true; return true;}
        if (!ready) probe();
        if (ready) {view = 1; scan_reset(); dirty = true;}
        return true;
    case 'K':
        if (type == EXT_NONE) {snprintf(status, 128, "%s", T(S_EXT_INT_USE)); view = 0; dirty = true; return true;}
        if (!ready) probe();
        if (ready) {
            if (type == EXT_RX5808 || type == EXT_TA8804 || type == EXT_CC1101) {snprintf(status, 128, "%s", T(S_EXT_NO_RX)); view = 0; dirty = true; return true;}
            ext_lora_t p; ext_lora_get(&p);
            int st = ext_rx_start(type == EXT_NRF24 ? 2402 : p.mhz);
            view = 2; nlines = 0; packets = 0; dirty = true;
            if (st) snprintf(status, 128, "rx: %s %d", T(S_U_CODE), st);
        } return true;
    case 'b': { const ext_band_t *b; int n = ext_bands(type, &b); if (n) band = (band + 1) % n; scan_reset(); dirty = true; return true; }
    case 'e': { ext_lora_t p; snprintf(preset_name, 64, "%s", ext_lora_preset_next(&p)); if (view == 2) ext_rx_start(p.mhz); dirty = true; return true; }
    case 'u': /* пульти OOK: CC1101 (GDO0) або SX127x (DIO2 → P3-1) у прямому режимі, імпульси з GPIO2 розбирає ook.c */
        if (type != EXT_CC1101 && type != EXT_SX127X) {snprintf(status, 128, "%s", T(S_OOK_NEED)); view = 0; dirty = true; return true;}
        if (!ready) probe();
        if (ready) {
            if (!ook) ook = heap_caps_malloc(sizeof(ook_state_t), MALLOC_CAP_SPIRAM);
            int st = ook ? ext_ook_direct(OOK_MHZ, true) : -1;
            if (st == 0 && ook_gpio_start(2, ook)) {view = 3; nlines = 0; ook_words = 0; ook_drawn_us = 0; dirty = true;}
            else {snprintf(status, 128, "ook: %s %d", T(S_U_CODE), st); view = 0; dirty = true;}
        }
        return true;
    case 'x': ook_stop(); view = 0; dirty = true; return true;
    default: return false;
    }
}

static void draw_info(void) {
    uint16_t *b = cp_lcd_strip();
    char s[128];
    for (int y0 = 0; y0 < PLOT_H; y0 += CP_STRIP_H) {
        int h = PLOT_H - y0 < CP_STRIP_H ? PLOT_H - y0 : CP_STRIP_H;
        cp_fill(b, PLOT_W, h, cp_rgb(8, 10, 20));
        cp_text(b, PLOT_W, h, 2, 2 - y0, ext_name(type), cp_rgb(230, 240, 255), &f16);
        if (type == EXT_NONE) { /* вбудований приймач — з чого пристрій працює типово */
            const char *d[4] = {T(S_EXT_INT_1), T(S_EXT_INT_2), T(S_EXT_INT_3), T(S_EXT_INT_4)};
            for (int i = 0; i < 4; i++) cp_text(b, PLOT_W, h, 2, 22 + i * 14 - y0, d[i], cp_rgb(255, 210, 0), &f12);
            cp_text(b, PLOT_W, h, 2, 84 - y0, status[0] ? status : T(S_EXT_NOT_CHECKED), ready ? cp_rgb(60, 255, 120) : cp_rgb(200, 210, 230), &f12);
        } else {
        cp_text(b, PLOT_W, h, 2, 22 - y0, T(S_EXT_PINS), cp_rgb(120, 130, 160), &f12);
            /* рядок підключення довгий: розбити по пробілах на 2 рядки */
            const char *pins = ext_pins(type); size_t L = strlen(pins), half = L / 2;
            while (half < L && pins[half] != ' ') half++;
            snprintf(s, sizeof(s), "%.*s", (int)half, pins); cp_text(b, PLOT_W, h, 2, 36 - y0, s, cp_rgb(255, 210, 0), &f12);
            cp_text(b, PLOT_W, h, 2, 50 - y0, pins + (half < L ? half + 1 : L), cp_rgb(255, 210, 0), &f12);
            cp_text(b, PLOT_W, h, 2, 70 - y0, status[0] ? status : T(S_EXT_NOT_CHECKED), ready ? cp_rgb(60, 255, 120) : cp_rgb(255, 120, 80), &f12);
            if (type == EXT_SX127X || type == EXT_SX126X || type == EXT_SX128X) {
                ext_lora_t p; ext_lora_get(&p);
                snprintf(s, sizeof(s), "LoRa %.3f %s SF%d BW%.0f CR4/%d sync %02X", p.mhz, T(S_MHZ), p.sf, p.bw_khz, p.cr, p.sync);
                cp_text(b, PLOT_W, h, 2, 90 - y0, s, cp_rgb(200, 210, 230), &f12);
                if (preset_name[0]) cp_text(b, PLOT_W, h, 2, 104 - y0, preset_name, cp_rgb(160, 170, 190), &f12);
            }
        }
        const char *hint[] = {T(S_EXT_HINT1), T(S_EXT_HINT2), T(S_EXT_HINT3), T(S_EXT_PINS_HINT)};
        for (int i = 0; i < 4; i++) cp_text(b, PLOT_W, h, 2, 118 + i * 12 - y0, hint[i], cp_rgb(120, 130, 160), &f12);
        cp_lcd_blit(0, PLOT_Y + y0, PLOT_W, h, b);
    }
}

static void draw_scan(void) {
    uint16_t *b = cp_lcd_strip();
    char s[96];
    const ext_band_t *bb; int nb = ext_bands(type, &bb);
    float lo = 1e9f, hi = -1e9f;
    for (int x = 0; x < PLOT_W; x++) if (isfinite(levels[x])) {if (levels[x] < lo) lo = levels[x]; if (levels[x] > hi) hi = levels[x];}
    if (unit == 1) {lo = 0; hi = 1;} else if (unit == 2) {lo = 0; hi = hi < 1000 ? 1000 : hi + 50;} else {if (lo > hi) {lo = -120; hi = -40;} lo -= 3; hi += 3;}
    const int top = 16, bars = 120, base = top + bars; /* підпис піку — до y166 */
    for (int y0 = 0; y0 < PLOT_H; y0 += CP_STRIP_H) {
        int h = PLOT_H - y0 < CP_STRIP_H ? PLOT_H - y0 : CP_STRIP_H;
        cp_fill(b, PLOT_W, h, cp_rgb(8, 10, 20));
        char bn[48]; snprintf(bn, sizeof(bn), nb ? bb[band % nb].name : "", T(S_MHZ), T(S_MHZ));
        snprintf(s, sizeof(s), "%s  %s", ext_name(type), bn);
        cp_text(b, PLOT_W, h, 2, 1 - y0, s, cp_rgb(230, 240, 255), &f12);
        for (int x = 0; x < PLOT_W; x++) {
            if (!isfinite(levels[x])) continue;
            int bh = (int)((levels[x] - lo) / (hi - lo) * bars);
            if (bh < 1) bh = 1;
            if (bh > bars) bh = bars;
            uint16_t col = x == scan_col ? cp_rgb(255, 255, 255) : (levels[x] >= peak_val - 1e-3f ? cp_rgb(255, 60, 60) : cp_rgb(60, 255, 120));
            for (int yy = 0; yy < h; yy++) {
                int y = y0 + yy;
                if (y >= base - bh && y < base) b[yy * PLOT_W + x] = col;
            }
        }
        for (int x = 0; x < PLOT_W; x += 60) { int yy = base - y0; if (yy >= 0 && yy < h) for (int d = 0; d < 3; d++) b[yy * PLOT_W + (x + d < PLOT_W ? x + d : x)] = cp_rgb(120, 130, 160); }
        snprintf(s, sizeof(s), "%.0f", col_mhz(0)); cp_text(b, PLOT_W, h, 0, base + 2 - y0, s, cp_rgb(160, 170, 190), &f12);
        snprintf(s, sizeof(s), "%.0f", col_mhz(PLOT_W / 2)); cp_text(b, PLOT_W, h, PLOT_W / 2 - cp_text_w(s, &f12) / 2, base + 2 - y0, s, cp_rgb(160, 170, 190), &f12);
        snprintf(s, sizeof(s), "%.0f", col_mhz(PLOT_W - 1)); cp_text(b, PLOT_W, h, PLOT_W - cp_text_w(s, &f12), base + 2 - y0, s, cp_rgb(160, 170, 190), &f12);
        if (peak_mhz > 0) {
            const char *u = unit == 0 ? T(S_U_DBM) : unit == 1 ? "" : T(S_U_MV);
            snprintf(s, sizeof(s), T(S_EXT_SCAN_MAX), peak_val, u, peak_mhz);
            cp_text(b, PLOT_W, h, 2, base + 16 - y0, s, cp_rgb(255, 210, 0), &f12);
        }
        cp_lcd_blit(0, PLOT_Y + y0, PLOT_W, h, b);
    }
}

static void draw_rx(void) {
    uint16_t *b = cp_lcd_strip();
    char s[96];
    for (int y0 = 0; y0 < PLOT_H; y0 += CP_STRIP_H) {
        int h = PLOT_H - y0 < CP_STRIP_H ? PLOT_H - y0 : CP_STRIP_H;
        cp_fill(b, PLOT_W, h, cp_rgb(8, 10, 20));
        ext_lora_t p; ext_lora_get(&p);
        if (type == EXT_NRF24) snprintf(s, sizeof(s), "nRF24 2402 %s 1 Mbps  %s %u", T(S_MHZ), T(S_U_PACKETS), packets);
        else snprintf(s, sizeof(s), "%.3f %s SF%d BW%.0f  %s %u", p.mhz, T(S_MHZ), p.sf, p.bw_khz, T(S_U_PACKETS), packets);
        cp_text(b, PLOT_W, h, 2, 1 - y0, s, cp_rgb(230, 240, 255), &f12);
        if (preset_name[0]) cp_text(b, PLOT_W, h, 2, 14 - y0, preset_name, cp_rgb(160, 170, 190), &f12);
        for (int i = 0; i < nlines; i++)
            cp_text(b, PLOT_W, h, 2, 30 + i * 13 - y0, lines[i], i == nlines - 1 ? cp_rgb(60, 255, 120) : cp_rgb(200, 210, 230), &f12);
        if (!nlines) cp_text(b, PLOT_W, h, 2, 30 - y0, T(S_EXT_WAITING), cp_rgb(120, 130, 160), &f12);
        cp_lcd_blit(0, PLOT_Y + y0, PLOT_W, h, b);
    }
}

static void draw_ook(void) {
    uint16_t *b = cp_lcd_strip();
    char s[96];
    for (int y0 = 0; y0 < PLOT_H; y0 += CP_STRIP_H) {
        int h = PLOT_H - y0 < CP_STRIP_H ? PLOT_H - y0 : CP_STRIP_H;
        cp_fill(b, PLOT_W, h, cp_rgb(8, 10, 20));
        snprintf(s, sizeof(s), T(S_OOK_TITLE), (double)OOK_MHZ, ook_edges(), ook_words);
        cp_text(b, PLOT_W, h, 2, 1 - y0, s, cp_rgb(230, 240, 255), &f12);
        cp_text(b, PLOT_W, h, 2, 14 - y0, ext_name(type), cp_rgb(160, 170, 190), &f12);
        for (int i = 0; i < nlines; i++)
            cp_text(b, PLOT_W, h, 2, 30 + i * 13 - y0, lines[i], i == nlines - 1 ? cp_rgb(60, 255, 120) : cp_rgb(200, 210, 230), &f12);
        if (!nlines) cp_text(b, PLOT_W, h, 2, 30 - y0, T(S_OOK_EMPTY), cp_rgb(120, 130, 160), &f12);
        cp_lcd_blit(0, PLOT_Y + y0, PLOT_W, h, b);
    }
}

bool ext_page_step(void) {
    if (!levels || !lines) return false;
    if (view == 1 && ready) {
        for (int k = 0; k < POINTS_PER_STEP; k++) {
            float v = ext_scan_point(col_mhz(scan_col), &unit);
            levels[scan_col] = v;
            if (v > peak_val) {peak_val = v; peak_mhz = col_mhz(scan_col);}
            scan_col = (scan_col + 1) % PLOT_W;
            if (scan_col == 0) {peak_val = -1e9f; for (int x = 0; x < PLOT_W; x++) if (isfinite(levels[x]) && levels[x] > peak_val) {peak_val = levels[x]; peak_mhz = col_mhz(x);}}
        }
        /* детектор відео: RSSI RX5808/TA8804 вище порогу — червоний світлодіод */
        if (unit == 2) cp_led_set(peak_val > 900 ? 120 : 0, peak_val > 900 ? 0 : 20, 0);
        dirty = true;
    } else if (view == 2 && ready) {
        char line[200];
        if (ext_rx_poll(line, sizeof(line))) {
            if (nlines == NLINES) {memmove(lines, lines + 1, (NLINES - 1) * 96); nlines--;}
            snprintf(lines[nlines++], 96, "%.95s", line);
            packets++; last_rx_us = esp_timer_get_time(); dirty = true;
            cp_led_set(0, 80, 0);
        } else if (esp_timer_get_time() - last_rx_us > 500000) cp_led_set(0, 0, 10);
    } else if (view == 3 && ready && ook) {
        int n = ook_poll();
        if (n) {
            const ook_code_t *c = &ook->last;
            char line[96];
            snprintf(line, sizeof(line), T(S_OOK_ROW), (unsigned)c->code, (unsigned)(c->code & 15), (unsigned)(c->code >> 4), c->lambda_us, c->repeats);
            if (c->repeats > 1 && nlines) snprintf(lines[nlines - 1], 96, "%.95s", line); /* повтор — оновити рядок */
            else {
                if (nlines == NLINES) {memmove(lines, lines + 1, (NLINES - 1) * 96); nlines--;}
                snprintf(lines[nlines++], 96, "%.95s", line);
                if (c->valid_pt2262) {
                    if (nlines == NLINES) {memmove(lines, lines + 1, (NLINES - 1) * 96); nlines--;}
                    snprintf(lines[nlines++], 96, T(S_OOK_PT), c->tri);
                }
            }
            ook_words += (unsigned)n; last_rx_us = esp_timer_get_time(); dirty = true; cp_led_set(0, 80, 0);
        } else if (esp_timer_get_time() - last_rx_us > 500000) cp_led_set(0, 0, 10);
        if (esp_timer_get_time() - ook_drawn_us > 500000) {ook_drawn_us = esp_timer_get_time(); dirty = true;} /* лічильник фронтів */
    }
    if (dirty) {dirty = false; if (view == 0) draw_info(); else if (view == 1) draw_scan(); else if (view == 2) draw_rx(); else draw_ook(); return true;}
    return false;
}
