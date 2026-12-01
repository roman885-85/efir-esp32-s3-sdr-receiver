/* Панорама 1840–2720 МГц: 11 вікон по 80 МГц (центри 1880, 1960, …, 2680), кожне — знімок 16380 відліків при 80 MS/s,
 * 240 бінів вікна стискаються у 240/11 ≈ 22 стовпці (максимум по бінах). Поточне значення (зелений) і утримання максимуму
 * (жовтий) — щоб побачити короткі пачки. Вікна поза захопленням ФАПЧ дають рівний шум — це видно як рівна «поличка». */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pano.h"
#include "es3c28p.h"
#include "lang.h"
#include "bands.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"

#define PLOT_W 320
#define PLOT_Y 20
#define PLOT_H 166 /* до y185: рядок підказки 186–199 лишається видимим (раніше зафарбовувався) */
#define SPAN 80
#define NWIN ((PANO_HI_MHZ - PANO_LO_MHZ) / SPAN)
/* МГц → X на шкалі панорами */
#define BX(mhz) ((int)((long)((mhz) - (int)PANO_LO_MHZ) * PLOT_W / ((int)PANO_HI_MHZ - (int)PANO_LO_MHZ)))
static float *cur, *hold; /* PLOT_W кожен, у PSRAM */
static int win;
static bool paused, dirty;
static float ref_db = -20, range_db = 70;
static int64_t last_scale;
/* Зайнятість діапазону (за вивченням Web ESP SDR, 30.11): у якій частці знімків кожен стовпець був понад шум — «% часу».
 * Кожен знімок (4096 відліків ≈ 51 мкс) рахується окремо: мінімум із двох, як для графіка, занизив би частку (d → d²).
 * У знімку не беремо ±1,6 МГц біля гетеродина (витік) і дзеркальні відгуки (бін, дзеркальний відносно гетеродина, сильніший
 * на IMG_DB — це відгук сильного сигналу, не сигнал). Шум — свій для кожного знімка: 20-й перцентиль стовпців вікна
 * (більшість частот — тиша; підсилення в різних вікнах різне); «зайнято» — на OCC_DB вище шуму. */
#define OCC_DB 8.0f
#define IMG_DB 20.0f
#define COLS (PLOT_W / NWIN)
static struct occ_s {uint16_t occ[PLOT_W], occn[PLOT_W]; float snap[SV_BINS], nf[NWIN]; unsigned passes;} *oc; /* у PSRAM */
static bool occ_view;
static int cmpf(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return x < y ? -1 : x > y; }
static void occ_reset(void) {
    if (!oc) return;
    memset(oc->occ, 0, sizeof(oc->occ)); memset(oc->occn, 0, sizeof(oc->occn));
    for (int w = 0; w < NWIN; w++) oc->nf[w] = NAN;
    oc->passes = 0;
}
/* знімок вікна w (oc->snap, біни вікна) → стовпці: шум знімка й лічильники */
static void occ_count(int w) {
    float col[COLS], v[COLS];
    int n = 0;
    for (int c = 0; c < COLS; c++) {
        int a = c * SV_BINS / COLS, z = (c + 1) * SV_BINS / COLS;
        float m = NAN;
        for (int i = a; i < z; i++) if (isfinite(oc->snap[i]) && (!isfinite(m) || oc->snap[i] > m)) m = oc->snap[i];
        col[c] = m;
        if (isfinite(m)) v[n++] = m;
    }
    if (n < COLS / 2) return; /* знімок майже весь поза вікном чи у виключеннях — не рахуємо */
    qsort(v, n, sizeof(float), cmpf);
    float nf = v[n / 5];
    oc->nf[w] = nf;
    for (int c = 0; c < COLS; c++) {
        if (!isfinite(col[c])) continue;
        int x = w * COLS + c;
        if (oc->occn[x] >= 60000) {oc->occn[x] /= 2; oc->occ[x] /= 2;} /* не переповнити — частка та сама */
        oc->occn[x]++;
        if (col[c] > nf + OCC_DB) oc->occ[x]++;
    }
}

void pano_enter(void) {
    if (!cur) {cur = heap_caps_malloc(PLOT_W * sizeof(float), MALLOC_CAP_SPIRAM); hold = heap_caps_malloc(PLOT_W * sizeof(float), MALLOC_CAP_SPIRAM);}
    if (!cur || !hold) return;
    if (!oc) oc = heap_caps_calloc(1, sizeof(*oc), MALLOC_CAP_SPIRAM); /* немає пам'яті — зайнятість просто не рахуємо */
    occ_reset();
    for (int x = 0; x < PLOT_W; x++) {cur[x] = NAN; hold[x] = NAN;} win = 0; dirty = true; }
bool pano_paused(void) { return paused; }
void pano_key(int k) { if (!hold) return; if (k == 'x') {for (int x = 0; x < PLOT_W; x++) hold[x] = NAN; occ_reset();} if (k == ' ') paused = !paused; dirty = true; }
bool pano_occ_view(void) { return occ_view; }
void pano_occ_toggle(void) { occ_view = !occ_view; dirty = true; }
/* OCC? → «OCC проходи від_МГц до_МГц стовпців шум_вікон(через кому) символи»; символ стовпця — '0'+%/2 ('0'..'b'),
 * '~' — ще не міряли. Шум вікна — ціле −99…99 дБFS або «?» (ще немає): так рядок завжди вміщається в буфер відповіді
 * (400 Б). Раніше «-999» для всіх 11 вікон не влазило, частина шумів обрізалась і злипалась із символами (01.12). */
int pano_occ_report(char *out, int n) {
    int p = snprintf(out, n, "OCC %u %d %d %d ", oc ? oc->passes : 0, PANO_LO_MHZ, PANO_HI_MHZ, PLOT_W);
    for (int w = 0; w < NWIN && p < n - PLOT_W - 6; w++) {
        if (oc && isfinite(oc->nf[w])) {int f = (int)lroundf(oc->nf[w]); p += snprintf(out + p, n - p, "%d", f < -99 ? -99 : f > 99 ? 99 : f);}
        else out[p++] = '?';
        out[p++] = w == NWIN - 1 ? ' ' : ',';
    }
    for (int x = 0; x < PLOT_W && p < n - 2; x++) out[p++] = oc && oc->occn[x] ? (char)('0' + oc->occ[x] * 100 / oc->occn[x] / 2) : '~';
    out[p++] = '\n'; out[p] = 0;
    return p;
}
void pano_redraw(void) { dirty = true; }
unsigned pano_tap_mhz(int x) { return PANO_LO_MHZ + (unsigned)((PANO_HI_MHZ - PANO_LO_MHZ) * x / PLOT_W); }

/* підпис шкали зайнятості біля правого краю з темним контуром — читається поверх стовпчиків і майже їх не закриває
 * (суцільна підкладка ховала верхівки LTE7 2620–2690 МГц) */
static void tag(uint16_t *b, int h, int y0, int y, const char *t) {
    int x = PLOT_W - cp_text_w(t, &f12) - 2;
    static const int8_t o[8][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    for (int i = 0; i < 8; i++) cp_text(b, PLOT_W, h, x + o[i][0], y - y0 + o[i][1], t, cp_rgb(8, 10, 20), &f12);
    cp_text(b, PLOT_W, h, x, y - y0, t, cp_rgb(205, 212, 232), &f12);
}
static void draw(void) {
    uint16_t *b = cp_lcd_strip();
    char s[112]; /* кирилиця — 2 байти на літеру: заголовок зайнятості ~80 байтів */
    const int top = 14, hgt = 106, base = top + hgt; /* ось частот закінчується до y166 */
    for (int y0 = 0; y0 < PLOT_H; y0 += CP_STRIP_H) {
        int h = PLOT_H - y0 < CP_STRIP_H ? PLOT_H - y0 : CP_STRIP_H;
        cp_fill(b, PLOT_W, h, cp_rgb(8, 10, 20));
        if (occ_view) snprintf(s, sizeof(s), T(S_PANO_OCC_TITLE), oc ? oc->passes : 0);
        else snprintf(s, sizeof(s), T(S_PANO_TITLE), PANO_LO_MHZ, PANO_HI_MHZ, PANO_LO_MHZ + win * SPAN, PANO_LO_MHZ + (win + 1) * SPAN);
        cp_text(b, PLOT_W, h, 2, 1 - y0, s, cp_rgb(230, 240, 255), &f12);
        for (int x = 0; x < PLOT_W; x++) {
            if (occ_view) { /* стовпчик — частка часу, коли частота зайнята; колір — наскільки постійно */
                int pct = oc && oc->occn[x] ? oc->occ[x] * 100 / oc->occn[x] : -1, yb = hgt - (pct < 0 ? 0 : pct) * hgt / 100;
                uint16_t c = pct < 10 ? cp_rgb(30, 120, 75) : pct < 30 ? cp_rgb(60, 195, 100) : pct < 60 ? cp_rgb(235, 190, 40) : cp_rgb(240, 70, 60);
                bool edge = x % COLS == 0;
                for (int yy = 0; yy < h; yy++) {
                    int y = y0 + yy;
                    if (y < top || y >= base) continue;
                    uint16_t *p = &b[yy * PLOT_W + x];
                    int rel = y - top;
                    if (pct > 0 && rel >= yb) *p = c;
                    else if ((rel == hgt / 4 || rel == hgt / 2 || rel == hgt * 3 / 4) && (x & 3) < 2) *p = cp_rgb(60, 68, 98); /* 75/50/25 % */
                    if (edge && (y & 3) == 0) *p = cp_rgb(40, 46, 70);
                }
                continue;
            }
            int yc = isfinite(cur[x]) ? (int)((ref_db - cur[x]) / range_db * hgt) : hgt, yh = isfinite(hold[x]) ? (int)((ref_db - hold[x]) / range_db * hgt) : hgt;
            if (yc < 0) yc = 0;
            if (yc > hgt) yc = hgt;
            if (yh < 0) yh = 0;
            if (yh > hgt) yh = hgt;
            bool edge = x % (PLOT_W / NWIN) == 0;
            for (int yy = 0; yy < h; yy++) {
                int y = y0 + yy;
                if (y < top || y >= base) continue;
                uint16_t *p = &b[yy * PLOT_W + x];
                int rel = y - top;
                if (rel >= yc) *p = cp_rgb(0, 90, 50);
                if (rel == yh && isfinite(hold[x])) *p = cp_rgb(255, 210, 0);
                if (edge && (y & 3) == 0) *p = cp_rgb(40, 46, 70);
            }
        }
        if (occ_view) {tag(b, h, y0, top + 1, "100%"); tag(b, h, y0, top + hgt / 2 - 7, "50%");}
        /* відомі діапазони: кольорова лінійка під графіком + тьмяні межі на графіку */
        for (int bi = 0; bi < RF_BANDS; bi++) {
            if (rf_bands[bi].hi <= (int)PANO_LO_MHZ || rf_bands[bi].lo >= (int)PANO_HI_MHZ) continue;
            int lo = rf_bands[bi].lo < (int)PANO_LO_MHZ ? (int)PANO_LO_MHZ : rf_bands[bi].lo;
            int hi = rf_bands[bi].hi > (int)PANO_HI_MHZ ? (int)PANO_HI_MHZ : rf_bands[bi].hi;
            int xa = BX(lo), xb = BX(hi);
            if (xa < 0) xa = 0;
            if (xb > PLOT_W) xb = PLOT_W;
            uint16_t col = cp_rgb(rf_bands[bi].r, rf_bands[bi].g, rf_bands[bi].b);
            uint16_t dim = cp_rgb(rf_bands[bi].r / 4, rf_bands[bi].g / 4, rf_bands[bi].b / 4);
            for (int yy = 0; yy < h; yy++) {
                int y = y0 + yy;
                if (y >= base + 1 && y <= base + 5)
                    for (int x = xa; x < xb; x++) b[yy * PLOT_W + x] = col;
                else if (y >= top && y < base && (y & 1) == 0) {
                    if (xa < PLOT_W) b[yy * PLOT_W + xa] = dim;
                    if (xb - 1 >= 0 && xb - 1 < PLOT_W) b[yy * PLOT_W + xb - 1] = dim;
                }
            }
        }
        /* назви діапазонів: жадібне пакування у два ряди (без зіткнень; вузькі й ті, що не влізли, — лише колір) */
        int rowEnd[2] = {-1000, -1000};
        for (int bi = 0; bi < RF_BANDS; bi++) {
            if (rf_bands[bi].hi <= (int)PANO_LO_MHZ || rf_bands[bi].lo >= (int)PANO_HI_MHZ) continue;
            int lo = rf_bands[bi].lo < (int)PANO_LO_MHZ ? (int)PANO_LO_MHZ : rf_bands[bi].lo;
            int hi = rf_bands[bi].hi > (int)PANO_HI_MHZ ? (int)PANO_HI_MHZ : rf_bands[bi].hi;
            if (BX(hi) - BX(lo) < 12) continue; /* вузький «язичок» (напр. радари 2700–2720) — лише колір */
            const char *nm = T(rf_bands[bi].name);
            int tw = cp_text_w(nm, &f12), x = BX((lo + hi) / 2) - tw / 2;
            if (x < 0) x = 0;
            if (x > PLOT_W - tw) x = PLOT_W - tw;
            int row = x > rowEnd[0] + 2 ? 0 : x > rowEnd[1] + 2 ? 1 : -1;
            if (row < 0) continue; /* нема місця в жодному ряду — лишаємо лише кольорову смужку */
            cp_text(b, PLOT_W, h, x, (row ? base + 20 : base + 7) - y0, nm, cp_rgb(rf_bands[bi].r, rf_bands[bi].g, rf_bands[bi].b), &f12);
            rowEnd[row] = x + tw;
        }
        for (int i = 0; i <= 4; i++) {
            unsigned f = PANO_LO_MHZ + (PANO_HI_MHZ - PANO_LO_MHZ) * i / 4;
            snprintf(s, sizeof(s), "%u", f);
            int tw = cp_text_w(s, &f12), x = PLOT_W * i / 4 - (i == 4 ? tw : i == 0 ? 0 : tw / 2);
            cp_text(b, PLOT_W, h, x, base + 33 - y0, s, cp_rgb(160, 170, 190), &f12);
        }
        cp_lcd_blit(0, PLOT_Y + y0, PLOT_W, h, b);
    }
}

bool pano_step(void) {
    if (!cur || !hold) return false;
    if (!paused) {
        /* Витік гетеродина сидить у центрі кожного знімка: беремо два знімки з гетеродином на −10 і +10 МГц від центру вікна
         * й по кожному біну вікна лишаємо менше з двох — витік (у різних місцях) зникає, справжні сигнали лишаються. */
        unsigned centre = PANO_LO_MHZ + win * SPAN + SPAN / 2;
        static float *winbins; /* SV_BINS, у PSRAM: BSS впритул до кільця приймача */
        if (!winbins) winbins = heap_caps_malloc(SV_BINS * sizeof(float), MALLOC_CAP_SPIRAM);
        if (!winbins) return false;
        for (int i = 0; i < SV_BINS; i++) winbins[i] = NAN;
        bool got = false;
        for (int k = 0; k < 2; k++) {
            int lo_off = k ? 10 : -10;
            sdr_local_tune(centre + lo_off);
            const float *db = sv_measure(0, true); /* 80 MS/s, 240 бінів по 1/3 МГц навколо гетеродина */
            if (!db) continue;
            got = true;
            if (oc) for (int j = 0; j < SV_BINS; j++) oc->snap[j] = NAN;
            for (int i = 0; i < SV_BINS; i++) {
                float f = sv_bin_mhz(centre + lo_off, 0, (float)i) - (float)centre; /* зсув від центру вікна, МГц */
                int j = (int)lroundf((f + SPAN / 2.0f) * SV_BINS / SPAN);          /* бін вікна 0..239 */
                if (j < 0 || j >= SV_BINS) continue;
                /* гармоніки кварцу 40 МГц плати (1840, 1880, …, 2720) — внутрішні спури зі «спідницями» ±3 МГц на +30 дБ
                 * (замір 17.10: LO 2200/2210/2000), не сигнали: ±3,5 МГц навколо кожної не враховуємо */
                float rf = (float)centre + f, h = rf / 40.0f;
                if (fabsf(h - roundf(h)) * 40.0f < 3.5f) continue;
                /* і непарні кратні 48 МГц (тактова USB): 1968, 2064, 2256, 2352, 2448, 2544… — замір 01.12: стоять 96–100 % часу,
                 * рівно на 48×(41, 43, 47, 49, 51, 53); парних не видно. ±2 МГц разом зі «спідницею» */
                float u = rf / 48.0f; long ku = lroundf(u);
                if ((ku & 1) && fabsf(u - (float)ku) * 48.0f < 2.0f) continue;
                if (!isfinite(winbins[j]) || db[i] < winbins[j]) winbins[j] = db[i];
                /* для зайнятості: не біля гетеродина (бін 120 — нуль; ±5 бінів ≈ ±1,6 МГц) і не дзеркало сильнішого сигналу */
                if (oc && abs(i - SV_BINS / 2) > 5 && !(i > 0 && db[SV_BINS - i] > db[i] + IMG_DB)
                    && (!isfinite(oc->snap[j]) || db[i] > oc->snap[j])) oc->snap[j] = db[i];
            }
            if (oc) occ_count(win);
        }
        if (got) {
            int cols = PLOT_W / NWIN, x0 = win * cols;
            for (int c = 0; c < cols; c++) {
                int a = c * SV_BINS / cols, z = (c + 1) * SV_BINS / cols;
                float m = -200;
                for (int i = a; i < z; i++) if (isfinite(winbins[i]) && winbins[i] > m) m = winbins[i];
                cur[x0 + c] = m;
                if (!isfinite(hold[x0 + c]) || m > hold[x0 + c]) hold[x0 + c] = m;
            }
            dirty = true;
        }
        win = (win + 1) % NWIN;
        if (win == 0 && oc) oc->passes++;
        int64_t now = esp_timer_get_time();
        if (win == 0 && now - last_scale > 2000000) { /* автошкала раз на прохід */
            float scratch[PLOT_W]; int8_t r, g;
            sv_autoscale(cur, PLOT_W, scratch, &r, &g); ref_db = r; range_db = g; last_scale = now;
        }
    }
    if (dirty) {dirty = false; draw(); return true;}
    return false;
}
