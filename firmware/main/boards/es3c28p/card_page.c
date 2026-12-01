/* Сторінка «Картка» (див. card_page.h) під каркас меню 17.10: поле вмісту 320×166 (під шапкою, над рядком підказки):
 * рядок стану картки, далі до 10 рядків файлів по 15 px (назва ліворуч, розмір праворуч, новіші першими), вибраний рядок
 * підсвічено, праворуч смужка прокрутки. Кнопки внизу — ▲ ▼ «Видалити» «Ще…» (ui.c), решта дій — в аркуші «Ще…».
 * Буфери — у PSRAM (BSS впритул до кільця приймача). */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "card_page.h"
#include "card_view.h"
#include "sdcard.h"
#include "es3c28p.h"
#include "lang.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

#define VIEW_W CP_LCD_W
#define PLOT_Y 20
#define PLOT_H 166
#define STRIP 20
#define ROW_Y 16
#define ROW_H 15
#define ROWS 10
#define NOTE_N 96
#define NOTE_US 4000000
#define WIPE_US 6000000

static int sel, top; /* вибраний рядок і перший видимий */
static bool dirty = true;
static char *note; /* NOTE_N, у PSRAM */
static int64_t note_until, wipe_until;
static uint64_t total_b, free_b;
static int nfiles = -1;
static bool viewing; /* відкрито перегляд вибраного файла */

static void clamp(void) {
    if (nfiles <= 0) {sel = top = 0; return;}
    if (sel >= nfiles) sel = nfiles - 1;
    if (sel < 0) sel = 0;
    if (sel < top) top = sel;
    if (sel >= top + ROWS) top = sel - ROWS + 1;
}
static void refresh(void) {
    nfiles = sd_list();
    if (nfiles >= 0) sd_info(&total_b, &free_b);
    clamp();
    dirty = true;
}
static void sayf(str_id_t id, ...) {
    if (!note) return;
    va_list ap;
    va_start(ap, id);
    vsnprintf(note, NOTE_N, T(id), ap);
    va_end(ap);
    note_until = esp_timer_get_time() + NOTE_US;
    dirty = true;
}

void card_page_enter(void) { /* без картки sd_list() сам пробує змонтувати не частіше, ніж раз на 3 с; «Оновити» — одразу */
    card_page_close();
    if (!note) note = heap_caps_calloc(1, NOTE_N, MALLOC_CAP_SPIRAM);
    wipe_until = 0;
    refresh();
}
void card_page_refresh(void) { refresh(); }
void card_page_redraw(void) { dirty = true; cv_redraw(); }

static void fmt_bytes(char *s, int n, uint64_t b) {
    if (b < 10000) snprintf(s, (size_t)n, "%lu %s", (unsigned long)b, ui_lang ? "B" : "Б");
    else if (b < 1000000) snprintf(s, (size_t)n, "%lu %s", (unsigned long)(b / 1024), ui_lang ? "KB" : "КБ");
    else if (b < 1000000000ull) snprintf(s, (size_t)n, "%.1f %s", (double)b / 1048576.0, ui_lang ? "MB" : "МБ");
    else snprintf(s, (size_t)n, "%.1f %s", (double)b / 1073741824.0, ui_lang ? "GB" : "ГБ");
}

static void draw(void) {
    uint16_t *b = cp_lcd_strip();
    char s[112], sz[24], tot[24], fre[24];
    for (int y0 = 0; y0 < PLOT_H; y0 += STRIP) {
        int h = PLOT_H - y0 < STRIP ? PLOT_H - y0 : STRIP;
        cp_fill(b, VIEW_W, h, cp_rgb(8, 10, 20));
        if (nfiles > 0) { /* підсвітка вибраного рядка */
            int ry = ROW_Y + (sel - top) * ROW_H;
            for (int yy = 0; yy < h; yy++) {
                int y = y0 + yy;
                if (y >= ry && y < ry + ROW_H) for (int x = 0; x < VIEW_W - 4; x++) b[yy * VIEW_W + x] = cp_rgb(40, 50, 90);
            }
        }
        if (sd_mounted()) {
            fmt_bytes(tot, sizeof(tot), total_b); fmt_bytes(fre, sizeof(fre), free_b);
            snprintf(s, sizeof(s), T(S_CARD_INFO), tot, fre, nfiles < 0 ? 0 : nfiles);
        } else snprintf(s, sizeof(s), T(S_CARD_NONE), sd_error_text());
        cp_text(b, VIEW_W, h, 3, 1 - y0, s, sd_mounted() ? cp_rgb(230, 240, 255) : cp_rgb(255, 120, 80), &f12);
        for (int r = 0; r < ROWS && top + r < nfiles; r++) {
            const sd_entry_t *e = sd_entry(top + r);
            if (!e) break;
            int y = ROW_Y + r * ROW_H + 2 - y0;
            cp_text(b, VIEW_W, h, 6, y, e->name, top + r == sel ? cp_rgb(255, 255, 255) : cp_rgb(200, 210, 230), &f12);
            fmt_bytes(sz, sizeof(sz), e->size);
            cp_text(b, VIEW_W, h, VIEW_W - 10 - cp_text_w(sz, &f12), y, sz, cp_rgb(160, 170, 190), &f12);
        }
        if (nfiles > ROWS) { /* смужка прокрутки праворуч, як у списках каркаса */
            int area = ROWS * ROW_H, th = area * ROWS / nfiles, ty = ROW_Y + (int)((long)top * (area - th) / (nfiles - ROWS));
            if (th < 8) th = 8;
            for (int yy = 0; yy < h; yy++) {
                int y = y0 + yy;
                if (y < ROW_Y || y >= ROW_Y + area) continue;
                uint16_t c = y >= ty && y < ty + th ? cp_rgb(120, 130, 160) : cp_rgb(30, 34, 50);
                b[yy * VIEW_W + VIEW_W - 3] = c; b[yy * VIEW_W + VIEW_W - 2] = c;
            }
        }
        cp_lcd_blit(0, PLOT_Y + y0, VIEW_W, h, b);
    }
}

bool card_page_step(void) {
    if (note && note[0] && esp_timer_get_time() >= note_until) {note[0] = 0; dirty = true;}
    if (viewing) {dirty = false; return cv_step();}
    if (!dirty) return false;
    dirty = false;
    draw();
    return true;
}

bool card_page_key(int k) {
    switch (k) {
    case 'U': sel--; clamp(); dirty = true; return true;
    case 'u': sel++; clamp(); dirty = true; return true;
    case 'Q':
        sd_remount();
        refresh();
        if (!sd_mounted()) sayf(S_CARD_NONE, sd_error_text());
        return true;
    case 'v': {
        const sd_entry_t *e = sd_entry(sel);
        if (!e) return true;
        char name[SD_NAME_MAX];
        snprintf(name, sizeof(name), "%s", e->name);
        if (sd_delete(name)) sayf(S_CARD_DELETED, name); else sayf(S_SD_FAIL, sd_error_text());
        refresh();
        return true;
    }
    case 'z':
        if (esp_timer_get_time() < wipe_until) {
            int n = sd_wipe();
            wipe_until = 0;
            if (n >= 0) sayf(S_CARD_WIPED, n); else sayf(S_SD_FAIL, sd_error_text());
            refresh();
        } else if (nfiles > 0) {
            wipe_until = esp_timer_get_time() + WIPE_US;
            sayf(S_CARD_WIPE_ASK, nfiles);
        }
        return true;
    default: return false;
    }
}
int card_page_files(void) { return nfiles; }
void card_page_wipe(void) { /* «Так, видалити все» — ui.c уже спитав */
    card_page_close();
    int n = sd_wipe();
    wipe_until = 0;
    if (n >= 0) sayf(S_CARD_WIPED, n); else sayf(S_SD_FAIL, sd_error_text());
    refresh();
}
const char *card_page_note(int64_t *until) {
    if (until) *until = note ? note_until : 0;
    return note && note[0] && esp_timer_get_time() < note_until ? note : NULL;
}

int card_page_tap(int x, int y) {
    (void)x;
    int r = (y - PLOT_Y - ROW_Y) / ROW_H;
    if (y >= PLOT_Y + ROW_Y && r >= 0 && r < ROWS && top + r < nfiles) {sel = top + r; dirty = true; return sel;}
    return -1;
}

/* ---------- перегляд файла (card_view.c) ---------- */
static void view_open(void) {
    const sd_entry_t *e = sd_entry(sel);
    viewing = e && cv_open(e->name, e->size);
    if (!viewing) cv_close();
    dirty = true;
}
bool card_page_open(int i) {
    if (i < 0 || i >= nfiles) return false;
    sel = i; clamp();
    view_open();
    return viewing;
}
void card_page_close(void) { if (viewing) {viewing = false; dirty = true;} cv_close(); }
bool card_page_viewing(void) { return viewing; }
bool card_page_view_rel(int d) {
    if (sel + d < 0 || sel + d >= nfiles) return false;
    sel += d; clamp();
    view_open();
    return true;
}
int card_page_pair(void) {
    const sd_entry_t *e = sd_entry(sel);
    if (!e || strncmp(e->name, "IQ", 2) || strlen(e->name) != 12) return -1;
    char want[SD_NAME_MAX];
    snprintf(want, sizeof(want), "%.8s.%s", e->name, strcmp(e->name + 9, "CS8") ? "CS8" : "TXT");
    for (int i = 0; i < nfiles; i++) {const sd_entry_t *q = sd_entry(i); if (q && !strcmp(q->name, want)) return i;}
    return -1;
}
const char *card_page_sel_name(void) { const sd_entry_t *e = sd_entry(sel); return e ? e->name : ""; }
int card_page_sel(void) { return sel; }
bool card_page_delete_sel(void) {
    const sd_entry_t *e = sd_entry(sel);
    if (!e) return false;
    char name[SD_NAME_MAX], pair[SD_NAME_MAX] = "";
    int pi = card_page_pair();
    snprintf(name, sizeof(name), "%s", e->name);
    if (pi >= 0) snprintf(pair, sizeof(pair), "%s", sd_entry(pi)->name);
    int next = sel - (pi >= 0 && pi < sel ? 1 : 0); /* наступний (старіший) файл стане на це місце */
    bool ok = sd_delete(name);
    if (ok && pair[0]) ok = sd_delete(pair);
    if (!ok) sayf(S_SD_FAIL, sd_error_text());
    else if (pair[0]) sayf(S_CARD_DELETED2, name, pair);
    else sayf(S_CARD_DELETED, name);
    refresh();
    sel = next; clamp();
    if (viewing) {if (nfiles > 0) view_open(); else card_page_close();}
    return ok;
}

const char *card_page_bottom(void) {
    if (note && note[0] && esp_timer_get_time() < note_until) return note;
    if (viewing) return cv_hint();
    if (!sd_mounted()) return T(S_SD_INSERT);
    return nfiles > 0 ? T(S_CARD_HINT) : T(S_CARD_EMPTY);
}
