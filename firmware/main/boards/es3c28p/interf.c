/* Класифікатор перешкод у смузі Wi-Fi (див. interf.h). Правила — емпіричні, за шириною сегмента (бінів по 0,3125 МГц)
 * і часткою часу над шумом:
 *   ≤3 біни (≤1 МГц), >70 % часу → постійний вузький передавач (відеосендер / телеметрія / тон);
 *   ≤9 бінів (≤3 МГц), <70 %     → короткі передачі (Bluetooth, пульти) — лише лічильник «місць», окремим рядком;
 *   ≤36 бінів (≤12 МГц), >60 %    → аналогове відео або глушилка;
 *   ≤84 біни (≤28 МГц)            → Wi-Fi 20 МГц, а якщо >80 % часу — цифрове відео (FPV) або дуже завантажений Wi-Fi;
 *   ≤135 бінів (≤45 МГц)          → Wi-Fi 40 МГц або широкий шум; ширше й >50 % — широкий шум (мікрохвильова піч).
 * Пороги в бінах ті самі, що були (раніше ширину рахували як біни/3 — показувало на ~7 % ширше; тепер точно).
 * Рядки — за частотою (не перескакують між звітами), поки палець на екрані — звіт не перераховується: дотик
 * влучає в те, що намальовано. Зведення «Bluetooth, миші, пульти» — останнім рядком, не натискається. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "interf.h"
#include "es3c28p.h"
#include "lang.h"
#include "wifi_text.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "sdcard.h"

#define PLOT_W 240 /* біни спектра */
#define VIEW_W 320 /* ширина малювання */
#define PLOT_Y 20
#define PLOT_H 166 /* до y185: рядок підказки 186–199 лишається видимим */
#define BAND_MHZ 2442
#define FRAMES_PER_REPORT 40
#define MAX_ROWS 8
#define BIN_MHZ 0.3125f
#define LIST_Y 22  /* список під рядком стану (відносно поля вмісту) */
#define ROWH 36    /* рядок джерела: назва + пояснення */
#define KEEP_US 120000000LL /* «Назад» із Шукача протягом 2 хв — ті самі рядки, без нового збору */

typedef struct { float lo, hi, duty, peak_db; int kind; } seg_t; /* kind — індекс рядка S_IF_K_* */
typedef struct { int64_t report_us; int scroll; bool pick, pending; int mychan; } ist_t; /* mychan — канал «моєї мережі», 0 — не вибрано */
static float *mean, *mx, *duty, *scratch;
static int frames;
static seg_t *rows; /* MAX_ROWS, у PSRAM (внутрішня BSS упритул до кільця приймача) */
static ist_t *st;   /* стан сторінки, у PSRAM */
static int nrows, bt_bursts;
static float floor_db;
static bool dirty;

static void reset_stats(void) {
    for (int i = 0; i < PLOT_W; i++) {mean[i] = 0; mx[i] = -200; duty[i] = 0;}
    frames = 0; nrows = 0; bt_bursts = 0; st->report_us = 0; st->pending = false;
}
void interf_enter(bool keep) {
    if (!mean) {
        mean = heap_caps_malloc(PLOT_W * sizeof(float), MALLOC_CAP_SPIRAM); mx = heap_caps_malloc(PLOT_W * sizeof(float), MALLOC_CAP_SPIRAM);
        duty = heap_caps_malloc(PLOT_W * sizeof(float), MALLOC_CAP_SPIRAM); scratch = heap_caps_malloc(PLOT_W * sizeof(float), MALLOC_CAP_SPIRAM);
        rows = heap_caps_calloc(MAX_ROWS, sizeof(seg_t), MALLOC_CAP_SPIRAM);
        st = heap_caps_calloc(1, sizeof(ist_t), MALLOC_CAP_SPIRAM);
        if (!rows || !st || !mean || !mx || !duty || !scratch) {mean = NULL; return;}
        reset_stats();
    }
    bool fresh = st->report_us && esp_timer_get_time() - st->report_us < KEEP_US;
    if (!keep || !fresh) reset_stats();
    st->scroll = 0; st->pick = false; dirty = true;
}
void interf_redraw(void) { dirty = true; }
void interf_key(int k) { if (k == 'G' && mean) {reset_stats(); st->scroll = 0; dirty = true;} }
void interf_pick(bool on) { if (st) {st->pick = on; dirty = true;} }
void interf_scroll(int px) { if (st && st->scroll != px) {st->scroll = px; dirty = true;} }
int interf_list_h(void) { return (nrows + (bt_bursts ? 1 : 0)) * ROWH; }
int interf_list_area(void) { return PLOT_H - LIST_Y; }
int interf_row_at(int y) {
    if (!st || y < PLOT_Y + LIST_Y || y >= PLOT_Y + PLOT_H) return -1;
    int r = (y - PLOT_Y - LIST_Y + st->scroll) / ROWH;
    return r >= 0 && r < nrows ? r : -1;
}
bool interf_get(int i, float *lo, float *hi, int *kind) {
    if (!rows || i < 0 || i >= nrows) return false;
    *lo = rows[i].lo; *hi = rows[i].hi; *kind = rows[i].kind;
    return true;
}
void interf_set_mychan(int c) { if (st) {st->mychan = c >= 1 && c <= 13 ? c : 0; dirty = true;} }
bool interf_has_report(void) { return st && rows && st->report_us; }
static bool wifi_kind(int k) { return k == S_IF_K_WIFI20 || k == S_IF_K_WIFI40 || k == S_IF_K_FPV; }
/* Чи зачіпає джерело смугу «моєї мережі» (20 МГц навколо її каналу): 0 — ні, 1 — заважає, 2 — Wi-Fi саме на її каналі
 * (найімовірніше, це вона сама або мережа на тому ж каналі — не перешкода в звичному сенсі). */
static int my_hit(const seg_t *g) {
    if (!st->mychan) return 0;
    float fc = 2407 + 5 * st->mychan, a = g->lo > fc - 10 ? g->lo : fc - 10, b = g->hi < fc + 10 ? g->hi : fc + 10;
    if (b - a < 2) return 0;
    if (wifi_kind(g->kind) && fabsf((g->lo + g->hi) / 2 - fc) <= 3) return 2;
    return 1;
}

static void classify(void) {
    /* шум — 10-й процентиль середнього по бінах */
    memcpy(scratch, mean, PLOT_W * sizeof(float));
    for (int i = 0; i <= PLOT_W / 10; i++) for (int j = i + 1; j < PLOT_W; j++) if (scratch[j] < scratch[i]) {float t = scratch[i]; scratch[i] = scratch[j]; scratch[j] = t;}
    floor_db = scratch[PLOT_W / 10];
    nrows = 0; bt_bursts = 0;
    int i = 0;
    while (i < PLOT_W) {
        if (!(duty[i] > 0.05f && mx[i] > floor_db + 8)) {i++; continue;}
        int a = i; float dsum = 0, pk = -200;
        while (i < PLOT_W && duty[i] > 0.05f && mx[i] > floor_db + 8) {dsum += duty[i]; if (mx[i] > pk) pk = mx[i]; i++;}
        int n = i - a; float d = dsum / n;
        float lo = sv_bin_mhz(BAND_MHZ, 0, (float)a) - BIN_MHZ / 2, hi = sv_bin_mhz(BAND_MHZ, 0, (float)(i - 1)) + BIN_MHZ / 2; /* межі ділянки, а не центри крайніх бінів */
        int kind;
        if (n <= 3 && d > 0.7f) kind = S_IF_K_CARRIER;
        else if (n <= 9 && d <= 0.7f) {bt_bursts++; continue;}
        else if (n <= 9) kind = S_IF_K_NARROW;
        else if (n <= 36 && d > 0.6f) kind = S_IF_K_VIDEO;
        else if (n <= 36) kind = S_IF_K_BURSTS;
        else if (n <= 84) kind = (d > 0.8f) ? S_IF_K_FPV : S_IF_K_WIFI20; /* широкий постійний цифровий — відео/FPV, а не Wi-Fi */
        else if (n <= 135) kind = S_IF_K_WIFI40;
        else if (d > 0.5f) kind = S_IF_K_WIDE;
        else kind = S_IF_K_BURSTS;
        if (nrows < MAX_ROWS) rows[nrows++] = (seg_t){lo, hi, d, pk, kind};
    }
    /* за частотою — порядок рядків не стрибає від звіту до звіту */
    for (int x = 0; x < nrows; x++) for (int y = x + 1; y < nrows; y++) if (rows[y].lo < rows[x].lo) {seg_t t = rows[x]; rows[x] = rows[y]; rows[y] = t;}
    st->report_us = esp_timer_get_time();
    int maxs = interf_list_h() - (PLOT_H - LIST_Y);
    if (st->scroll > (maxs > 0 ? maxs : 0)) st->scroll = maxs > 0 ? maxs : 0;
}

static void draw(void) {
    uint16_t *b = cp_lcd_strip();
    char s[128], ch[32];
    const int area = PLOT_H - LIST_Y, total = interf_list_h();
    for (int y0 = 0; y0 < PLOT_H; y0 += CP_STRIP_H) {
        int h = PLOT_H - y0 < CP_STRIP_H ? PLOT_H - y0 : CP_STRIP_H;
        cp_fill(b, VIEW_W, h, cp_rgb(8, 10, 20));
        /* список (прокручується), потім рядок стану поверх його верху */
        for (int r = 0; r < nrows + (bt_bursts ? 1 : 0); r++) {
            int top = LIST_Y + r * ROWH - st->scroll;
            if (top + ROWH <= LIST_Y || top >= PLOT_H || top >= y0 + h || top + ROWH <= y0) continue;
            for (int yy = 0; yy < h; yy++) { /* роздільник рядків */
                int y = y0 + yy;
                if (y == top + ROWH - 1 && y >= LIST_Y) for (int x = 4; x < VIEW_W - 8; x++) b[yy * VIEW_W + x] = cp_rgb(34, 40, 64);
            }
            if (r < nrows) {
                const seg_t *g = &rows[r];
                int hit = my_hit(g);
                bool always = wt_if_constant(g->kind);
                if (always || hit == 1) for (int yy = 0; yy < h; yy++) for (int xx = 0; xx < 9; xx++) { /* крапка: червона — заважає вашій мережі, помаранчева — «заважає постійно» */
                    int dy = y0 + yy - (top + 10), dx = xx - 4;
                    if (dx * dx + dy * dy <= 16 && y0 + yy >= LIST_Y) b[yy * VIEW_W + 6 + xx] = hit == 1 ? cp_rgb(255, 70, 60) : cp_rgb(255, 140, 40);
                }
                cp_text(b, VIEW_W, h, 20, top + 2 - y0, hit == 2 ? T(S_IFN_MINE) : T(wt_if_name(g->kind)),
                        hit == 1 ? cp_rgb(255, 110, 100) : hit == 2 ? cp_rgb(80, 210, 235) : cp_rgb(230, 240, 255), &f16);
                bool wifi_like = wifi_kind(g->kind);
                wt_channels(g->lo, g->hi, wifi_like, ch, sizeof(ch));
                snprintf(s, sizeof(s), T(S_IF_ROW2), ch, (int)lroundf(g->duty * 100), wt_strength(g->peak_db - floor_db));
                cp_text(b, VIEW_W, h, 20, top + 21 - y0, s, cp_rgb(150, 160, 190), &f12);
            } else {
                snprintf(s, sizeof(s), T(S_IF_SPOTS), bt_bursts);
                cp_text(b, VIEW_W, h, 20, top + 10 - y0, s, cp_rgb(150, 160, 190), &f16);
            }
        }
        for (int yy = 0; yy < h; yy++) { /* смуга прокрутки й тло рядка стану */
            int y = y0 + yy;
            if (y < LIST_Y) for (int x = 0; x < VIEW_W; x++) b[yy * VIEW_W + x] = cp_rgb(8, 10, 20);
            else if (total > area) {
                int th = area * area / total; if (th < 12) th = 12;
                int ty = LIST_Y + (int)((long)st->scroll * (area - th) / (total - area));
                uint16_t c = y >= ty && y < ty + th ? cp_rgb(120, 130, 160) : cp_rgb(30, 34, 50);
                b[yy * VIEW_W + VIEW_W - 3] = c; b[yy * VIEW_W + VIEW_W - 2] = c;
            }
        }
        if (st->pick) cp_text(b, VIEW_W, h, 4, 1 - y0, T(S_IF_PICK), cp_rgb(255, 210, 0), &f16);
        else if (frames < FRAMES_PER_REPORT) {snprintf(s, sizeof(s), T(S_IF_LISTEN), frames * 100 / FRAMES_PER_REPORT); cp_text(b, VIEW_W, h, 4, 1 - y0, s, cp_rgb(255, 210, 0), &f16);}
        else if (!nrows && !bt_bursts) cp_text(b, VIEW_W, h, 4, 1 - y0, T(S_IF_CLEAR), cp_rgb(60, 255, 120), &f16);
        else if (st->mychan) { /* вибрано «мою мережу» — скільки джерел зачіпає саме її канал */
            int k = 0;
            for (int r = 0; r < nrows; r++) if (my_hit(&rows[r]) == 1) k++;
            if (k) snprintf(s, sizeof(s), T(S_IF_FOUND_MY), nrows, k); else snprintf(s, sizeof(s), T(S_IF_FOUND_MY0), nrows);
            cp_text(b, VIEW_W, h, 4, 1 - y0, s, k ? cp_rgb(255, 110, 100) : cp_rgb(230, 240, 255), &f16);
        } else {snprintf(s, sizeof(s), T(S_IF_FOUND), nrows); cp_text(b, VIEW_W, h, 4, 1 - y0, s, cp_rgb(230, 240, 255), &f16);}
        if (frames < FRAMES_PER_REPORT) for (int yy = 0; yy < h; yy++) { /* смуга ходу збору */
            int y = y0 + yy;
            if (y < 18 || y > 19) continue;
            int w = frames * (VIEW_W - 8) / FRAMES_PER_REPORT;
            for (int x = 0; x < VIEW_W - 8; x++) b[yy * VIEW_W + 4 + x] = x < w ? cp_rgb(255, 210, 0) : cp_rgb(30, 34, 50);
        }
        cp_lcd_blit(0, PLOT_Y + y0, VIEW_W, h, b);
    }
}

void interf_paint(void) { if (mean && rows) {dirty = false; draw();} }

bool interf_step(void) {
    if (!mean || !rows) return false;
    if (st->pending && !cp_touch_down()) {st->pending = false; classify(); dirty = true;}
    sdr_local_tune(BAND_MHZ);
    const float *db = sv_measure(0, true);
    if (db) {
        float fl = sv_floor(db, PLOT_W, scratch);
        for (int i = 0; i < PLOT_W; i++) {
            mean[i] += (db[i] - mean[i]) / (frames + 1 < 64 ? frames + 1 : 64);
            if (db[i] > mx[i]) mx[i] = db[i];
            duty[i] += ((db[i] > fl + 6 ? 1.0f : 0.0f) - duty[i]) / (frames + 1 < 64 ? frames + 1 : 64);
        }
        frames++;
        if (frames % FRAMES_PER_REPORT == 0) {if (cp_touch_down()) st->pending = true; else {classify(); dirty = true;}}
        else if (frames < FRAMES_PER_REPORT && frames % 4 == 0) dirty = true;
    }
    if (dirty) {dirty = false; draw(); return true;}
    return false;
}

/* Звіт у журнал на картці: рядок на кожне джерело (uptime_s;frames;floor_db;lo_mhz;hi_mhz;duty_pct;peak_db;kind;label),
 * підпис — англійською незалежно від мови меню (стабільний стовпець), короткі пачки Bluetooth — окремим рядком bt_bursts,
 * «джерел не видно» — рядком none. Заголовок пишеться лише в новий файл. */
int interf_log_csv(void) {
    if (!mean || !rows) return -1;
    int fd = sd_open_append("INTF.CSV", "uptime_s;frames;floor_db;lo_mhz;hi_mhz;duty_pct;peak_db;kind;label\n");
    if (fd < 0) return -1;
    char s[128];
    int written = 0;
    unsigned long up = (unsigned long)(esp_timer_get_time() / 1000000);
    for (int r = 0; r < nrows; r++) {
        const seg_t *g = &rows[r];
        snprintf(s, sizeof(s), "%lu;%d;%.1f;%.2f;%.2f;%.0f;%.1f;%d;%s\n", up, frames, floor_db, g->lo, g->hi, g->duty * 100,
                 g->peak_db, g->kind - S_IF_K_CARRIER, ui_strings[1][g->kind]);
        if (sd_write_line(fd, s)) written++;
    }
    if (bt_bursts) {
        snprintf(s, sizeof(s), "%lu;%d;%.1f;0;0;0;0;-1;bt_bursts %d\n", up, frames, floor_db, bt_bursts);
        if (sd_write_line(fd, s)) written++;
    }
    if (!nrows && !bt_bursts) {
        snprintf(s, sizeof(s), "%lu;%d;%.1f;0;0;0;0;-2;none\n", up, frames, floor_db);
        if (sd_write_line(fd, s)) written++;
    }
    sd_close(fd);
    return written;
}
