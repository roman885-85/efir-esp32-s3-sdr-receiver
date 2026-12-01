/* Перегляд файла картки на самому пристрої — див. card_view.h. */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "card_view.h"
#include "sdcard.h"
#include "es3c28p.h"
#include "lang.h"
#include "wifi_text.h"
#include "esp_heap_caps.h"
#include "miniz.h" /* розпаковувач zlib із ПЗУ чипа (tinfl) — для PNG */

#define W CP_LCD_W
#define VY 20                /* поле перегляду — під шапкою */
#define STRIP 20
#define TXT_MAX 49152        /* скільки тексту читаємо: кінець великого журналу */
#define FMT_MAX 98304        /* відформатований текст */
#define LN_MAX 4000          /* рядків після перенесення */
#define LH 14                /* висота рядка тексту f12 */
#define COLS ((W - 14) / 6)  /* символів f12 у рядку */
#define PNG_MAX (1536u * 1024u)
#define IMG_MAX 1024         /* найбільша сторона картинки */
/* знімок IQ: підпис, спектр, шкала частот, водоспад */
#define SP_Y 16
#define SP_H 74
#define AX_Y 92
#define WF_Y 106
#define WF_H (CV_H - WF_Y)
#define BIN0 ((SV_FFT_N - SV_BINS) / 2)
#define C_BG cp_rgb(8, 10, 20)
#define DROP(p) do { if (p) {heap_caps_free(p); (p) = NULL;} } while (0)

typedef struct { uint32_t off; uint16_t len; uint8_t style; } line_t; /* style: 0 звичайний, 1 заголовок, 2 сірий, 3 зелений, 4 червоний */
typedef struct {
    int kind;
    char name[SD_NAME_MAX];
    char head[112], hint[128];
    bool dirty;
    uint16_t *img; int iw, ih;      /* картинка — RGB565 як на екрані */
    float spec[SV_BINS];            /* знімок IQ: середній спектр, водоспад (дБ по сегментах), частоти країв */
    int8_t *wf; int wf_rows;
    float f0, f1;
    int8_t ref, range;
    uint16_t lut[256];
    char *txt; int tlen;            /* текст: логічні рядки (перший байт 1..3 — стиль), рядки після перенесення */
    line_t *ln; int nln;
    int scroll;
} cv_t;
static cv_t *cv;

static void *ps(size_t n) { return heap_caps_malloc(n ? n : 1, MALLOC_CAP_SPIRAM); }
static void bufs_free(void) { DROP(cv->img); DROP(cv->wf); DROP(cv->txt); DROP(cv->ln); }
void cv_close(void) { if (cv) {bufs_free(); cv->kind = CV_NONE;} }
int cv_kind(void) { return cv ? cv->kind : CV_NONE; }
const char *cv_hint(void) { return cv && cv->kind ? cv->hint : ""; }
void cv_redraw(void) { if (cv) cv->dirty = true; }
int cv_text_h(void) { return cv && cv->kind == CV_TEXT ? cv->nln * LH + 6 : 0; }
void cv_scroll(int pos) { if (cv && pos != cv->scroll) {cv->scroll = pos; cv->dirty = true;} }
static bool ext_is(const char *e) { const char *d = strrchr(cv->name, '.'); return d && !strcasecmp(d, e); }

/* ---------- текст ---------- */
static bool text_begin(void) {
    if (!cv->txt) cv->txt = ps(FMT_MAX + 1);
    if (!cv->ln) cv->ln = ps(LN_MAX * sizeof(line_t));
    if (!cv->txt || !cv->ln) {DROP(cv->txt); DROP(cv->ln); return false;}
    cv->tlen = 0; cv->txt[0] = 0; cv->nln = 0; cv->scroll = 0; cv->kind = CV_TEXT;
    snprintf(cv->hint, sizeof(cv->hint), "%s", T(S_CV_HINT_TXT));
    return true;
}
static void tput(int style, const char *fmt, ...) {
    if (!cv->txt) return;
    int room = FMT_MAX - cv->tlen - 2;
    if (room < 8) return;
    char *p = cv->txt + cv->tlen;
    if (style) {*p++ = (char)style; room--;}
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(p, (size_t)room, fmt, ap);
    va_end(ap);
    if (k < 0) k = 0;
    if (k > room - 1) k = room - 1;
    p[k] = '\n'; p[k + 1] = 0;
    cv->tlen = (int)(p + k + 1 - cv->txt);
}
static int u8n(unsigned char c) { return c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1; }
static void wrap(void) { /* по словах, ширина — COLS літер (не байтів: кирилиця по 2 байти) */
    cv->nln = 0;
    const char *s = cv->txt, *end = cv->txt + cv->tlen;
    while (s < end && cv->nln < LN_MAX) {
        const char *e = memchr(s, '\n', (size_t)(end - s));
        if (!e) e = end;
        int style = 0;
        if (s < e && *s >= 1 && *s <= 4) style = *s++;
        if (s == e) cv->ln[cv->nln++] = (line_t){(uint32_t)(s - cv->txt), 0, (uint8_t)style};
        while (s < e && cv->nln < LN_MAX) {
            const char *p = s, *sp = NULL;
            for (int n = 0; p < e && n < COLS; n++) {if (*p == ' ') sp = p; p += u8n((unsigned char)*p);}
            if (p > e) p = e;
            if (p < e && sp && sp > s) p = sp + 1;
            cv->ln[cv->nln++] = (line_t){(uint32_t)(s - cv->txt), (uint16_t)(p - s), (uint8_t)style};
            s = p;
        }
        s = e + 1;
    }
}
static void say_text(const char *fmt, ...) { /* пояснення замість вмісту (помилка, непідтримуваний файл) */
    char m[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m, sizeof(m), fmt, ap);
    va_end(ap);
    if (!text_begin()) return;
    tput(0, "%s", m);
    wrap();
}
static void draw_text(void) {
    uint16_t *b = cp_lcd_strip();
    char t[COLS * 4 + 4];
    int total = cv_text_h();
    for (int y0 = 0; y0 < CV_H; y0 += STRIP) {
        int h = CV_H - y0 < STRIP ? CV_H - y0 : STRIP;
        cp_fill(b, W, h, C_BG);
        int i0 = (cv->scroll + y0 - 4) / LH;
        for (int i = i0 < 0 ? 0 : i0; i < cv->nln; i++) {
            int y = 3 + i * LH - cv->scroll - y0;
            if (y >= h) break;
            const line_t *l = &cv->ln[i];
            int n = l->len < (int)sizeof(t) - 1 ? l->len : (int)sizeof(t) - 1;
            memcpy(t, cv->txt + l->off, (size_t)n);
            t[n] = 0;
            uint16_t c = l->style == 1 ? cp_rgb(255, 210, 0) : l->style == 2 ? cp_rgb(140, 150, 175) : l->style == 3 ? cp_rgb(90, 230, 140)
                       : l->style == 4 ? cp_rgb(255, 110, 100) : cp_rgb(225, 235, 250);
            cp_text(b, W, h, 6, y, t, c, &f12);
        }
        if (total > CV_H) { /* смуга прокрутки праворуч */
            int th = CV_H * CV_H / total, max = total - CV_H;
            if (th < 12) th = 12;
            int ty = (int)((long)(cv->scroll < 0 ? 0 : cv->scroll > max ? max : cv->scroll) * (CV_H - th) / max);
            for (int yy = 0; yy < h; yy++) {
                uint16_t c = y0 + yy >= ty && y0 + yy < ty + th ? cp_rgb(120, 130, 160) : cp_rgb(30, 34, 50);
                b[yy * W + W - 3] = c; b[yy * W + W - 2] = c;
            }
        }
        cp_lcd_blit(0, VY + y0, W, h, b);
    }
}

/* ---------- журнали CSV і опис знімка IQ простими словами ---------- */
static char *next_line(char **pp) {
    char *s = *pp;
    if (!s || !*s) return NULL;
    char *e = strchr(s, '\n');
    if (e) {*e = 0; *pp = e + 1;} else *pp = s + strlen(s);
    size_t l = strlen(s);
    if (l && s[l - 1] == '\r') s[l - 1] = 0;
    return s;
}
static int csv_split(char *s, char **f, int max) { /* роздільник «;», поле в лапках — лапки всередині подвоєні */
    int n = 0;
    while (n < max) {
        f[n++] = s;
        if (*s == '"') {
            char *w = s, *r = s + 1;
            while (*r) {
                if (*r == '"') {if (r[1] == '"') {*w++ = '"'; r += 2; continue;} r++; break;}
                *w++ = *r++;
            }
            while (*r && *r != ';') r++;
            bool more = *r == ';';
            *w = 0;
            if (!more) break;
            s = r + 1;
        } else {
            char *e = strchr(s, ';');
            if (!e) break;
            *e = 0;
            s = e + 1;
        }
    }
    return n;
}
static void dur(unsigned long sec, char *out, int n) { /* годинника немає — час від увімкнення */
    if (sec >= 3600) snprintf(out, (size_t)n, T(S_CV_DUR_H), (int)(sec / 3600), (int)(sec % 3600 / 60));
    else if (sec >= 60) snprintf(out, (size_t)n, T(S_CV_DUR_M), (int)(sec / 60), (int)(sec % 60));
    else snprintf(out, (size_t)n, T(S_CV_DUR_S), (int)sec);
}
static void fmt_nets(char *body) { /* uptime_s;ssid;channel;width_mhz;rssi_dbm;bssid;auth */
    char *p = body, *ln, *f[8], d[32];
    unsigned long last = 0;
    bool any = false;
    while ((ln = next_line(&p))) {
        if (!*ln || !strncmp(ln, "uptime_s", 8) || csv_split(ln, f, 8) < 7) continue;
        unsigned long up = strtoul(f[0], NULL, 10);
        if (!any || up != last) {dur(up, d, sizeof(d)); tput(1, T(S_CV_NETS_HDR), d); last = up; any = true;}
        int ch = atoi(f[2]), rssi = atoi(f[4]);
        if (!ch && !f[1][0]) {tput(2, "%s", T(S_CV_NETS_NONE)); continue;}
        tput(0, T(S_CV_NETS_ROW), f[1][0] ? f[1] : T(S_U_HIDDEN), ch, rssi, wt_quality(rssi), wt_sec(atoi(f[6])));
    }
}
static void fmt_chan(char *body) { /* uptime_s;frames;channel;mhz;busy_pct;networks;advice;my_network */
    char *p = body, *ln, *f[10], d[32], row[96];
    unsigned long last = 0;
    bool any = false;
    while ((ln = next_line(&p))) {
        if (!*ln || !strncmp(ln, "uptime_s", 8) || csv_split(ln, f, 10) < 8) continue;
        unsigned long up = strtoul(f[0], NULL, 10);
        if (!any || up != last) {dur(up, d, sizeof(d)); tput(1, T(S_CV_CHAN_HDR), d, strtoul(f[1], NULL, 10)); last = up; any = true;}
        bool adv = atoi(f[6]) != 0, my = atoi(f[7]) != 0;
        snprintf(row, sizeof(row), T(S_CV_CHAN_ROW), atoi(f[2]), atoi(f[3]), f[4], atoi(f[5]));
        tput(adv ? 3 : 0, "%s%s%s", row, adv ? T(S_CV_CHAN_ADV) : "", my ? T(S_CV_CHAN_MY) : "");
    }
}
static bool if_known(int k) {
    return k == S_IF_K_CARRIER || k == S_IF_K_NARROW || k == S_IF_K_BURSTS || k == S_IF_K_VIDEO || k == S_IF_K_WIFI20 ||
           k == S_IF_K_WIFI40 || k == S_IF_K_WIDE || k == S_IF_K_FPV;
}
static void fmt_intf(char *body) { /* uptime_s;frames;floor_db;lo_mhz;hi_mhz;duty_pct;peak_db;kind;label */
    char *p = body, *ln, *f[10], d[32], ch[40], lo[16], hi[16];
    unsigned long last = 0;
    bool any = false;
    while ((ln = next_line(&p))) {
        if (!*ln || !strncmp(ln, "uptime_s", 8) || csv_split(ln, f, 10) < 9) continue;
        unsigned long up = strtoul(f[0], NULL, 10);
        if (!any || up != last) {dur(up, d, sizeof(d)); tput(1, T(S_CV_INTF_HDR), d, f[2]); last = up; any = true;}
        int kind = atoi(f[7]);
        if (kind == -1) {const char *n = strchr(f[8], ' '); tput(0, T(S_CV_INTF_BT), n ? n + 1 : "?"); continue;}
        if (kind == -2) {tput(2, "%s", T(S_CV_INTF_NONE)); continue;}
        int k = S_IF_K_CARRIER + kind; /* у журналі — номер від S_IF_K_CARRIER */
        float flo = strtof(f[3], NULL), fhi = strtof(f[4], NULL);
        wt_channels(flo, fhi, k == S_IF_K_WIFI20 || k == S_IF_K_WIFI40, ch, sizeof(ch));
        snprintf(lo, sizeof(lo), "%.0f", flo); snprintf(hi, sizeof(hi), "%.0f", fhi);
        tput(0, T(S_CV_INTF_ROW), lo, hi, ch, if_known(k) ? T(wt_if_name(k)) : f[8], f[5], wt_strength(strtof(f[6], NULL) - strtof(f[2], NULL)));
    }
}
static void fmt_devsig(char *body) { /* позначки «Розумного дому»: uptime_s;mac;vendor;network;channel;point;avg_dbm;min_dbm;max_dbm;frames_per_min */
    char *p = body, *ln, *f[12], d[32], nm[40], last[20] = "";
    while ((ln = next_line(&p))) {
        if (!*ln || !strncmp(ln, "uptime_s", 8) || csv_split(ln, f, 12) < 10) continue;
        if (strcmp(f[1], last)) { /* інший пристрій — заголовок: виробник, кінець адреси, мережа */
            snprintf(last, sizeof(last), "%s", f[1]);
            size_t ml = strlen(f[1]);
            snprintf(nm, sizeof(nm), "%s …%s", strcmp(f[2], "?") ? f[2] : T(S_DV_UNKNOWN), ml >= 8 ? f[1] + ml - 8 : f[1]);
            for (char *c = nm; *c; c++) if (*c >= 'a' && *c <= 'f') *c = (char)(*c - 32);
            tput(1, T(S_CV_DEV_HDR), nm, f[3][0] ? " · " : "", f[3]);
        }
        int avg = atoi(f[6]);
        dur(strtoul(f[0], NULL, 10), d, sizeof(d));
        tput(avg >= -67 ? 3 : avg >= -78 ? 0 : 4, T(S_CV_DEV_ROW), f[5], f[6], wt_quality(avg), f[7], f[8], f[9], d);
    }
}
static void gain_text(const char *g, char *out, int n) {
    if (!strncmp(g, "agc", 3)) snprintf(out, (size_t)n, "%s", T(S_CV_GAIN_AUTO));
    else if (!strncmp(g, "manual ", 7)) snprintf(out, (size_t)n, T(S_CV_GAIN_MAN), g + 7);
    else snprintf(out, (size_t)n, "%s", g);
}
static const char *origin_text(const char *o) {
    if (!strcmp(o, "spectrum")) return T(S_CV_OR_SPEC);
    if (!strcmp(o, "ui")) return T(S_CV_OR_MENU);
    if (!strcmp(o, "panorama")) return T(S_CV_OR_PANO);
    if (!strcmp(o, "host")) return T(S_CV_OR_HOST);
    return o;
}
static void fmt_iqtxt(char *body) { /* ключ=значення; рядки «#» — технічні примітки для програм на комп'ютері */
    char *p = body, *ln, freq[16] = "", rate[12] = "", smp[16] = "", gain[24] = "", bw[12] = "", lvl[16] = "", up[24] = "",
                     org[24] = "", ser[8] = "", win[8] = "", wc[12] = "", lo[8] = "", fw[48] = "", file[16] = "";
    while ((ln = next_line(&p))) {
        char *eq = strchr(ln, '=');
        if (*ln == '#' || !eq) continue;
        *eq = 0;
        const char *k = ln, *v = eq + 1;
#define KV(key, dst) else if (!strcmp(k, key)) snprintf(dst, sizeof(dst), "%s", v)
        if (0) {}
        KV("freq_mhz", freq); KV("rate_msps", rate); KV("samples", smp); KV("gain", gain); KV("bandwidth", bw); KV("level_dbfs", lvl);
        KV("uptime_ms", up); KV("origin", org); KV("series", ser); KV("window", win); KV("window_centre_mhz", wc);
        KV("lo_offset_mhz", lo); KV("firmware", fw); KV("file", file);
#undef KV
    }
    char t[48];
    if (file[0]) tput(1, T(S_CV_K_FILE), file);
    if (freq[0]) tput(0, T(S_CV_K_FREQ), freq);
    if (rate[0]) {snprintf(t, sizeof(t), "%.0f", atof(rate) * SV_BINS / SV_FFT_N); tput(0, T(S_CV_K_RATE), rate, t);}
    if (smp[0]) tput(0, T(S_CV_K_SAMPLES), smp);
    if (gain[0]) {gain_text(gain, t, sizeof(t)); tput(0, T(S_CV_K_GAIN), t);}
    if (bw[0]) {
        if (!strcmp(bw, "auto")) snprintf(t, sizeof(t), "%s", T(S_CV_GAIN_AUTO));
        else if (!strcmp(bw, "wide")) snprintf(t, sizeof(t), "%s", T(S_CV_BW_WIDE));
        else snprintf(t, sizeof(t), "%s %s", bw, T(S_MHZ));
        tput(0, T(S_CV_K_BW), t);
    }
    if (lvl[0]) tput(0, T(S_CV_K_LEVEL), lvl);
    if (up[0]) {dur(strtoul(up, NULL, 10) / 1000, t, sizeof(t)); tput(0, T(S_CV_K_UP), t);}
    if (org[0]) tput(0, T(S_CV_K_ORIGIN), origin_text(org));
    if (ser[0]) tput(0, T(S_CV_K_SERIES), ser, win, wc, lo);
    if (fw[0]) tput(2, T(S_CV_K_FW), fw);
}
static void fmt_csv(char *body) { /* інший CSV: поля через « · », перший рядок — заголовок */
    char *p = body, *ln, *f[24], row[400];
    bool first = true;
    while ((ln = next_line(&p))) {
        if (!*ln) continue;
        int nf = csv_split(ln, f, 24), k = 0;
        row[0] = 0;
        for (int i = 0; i < nf && k < (int)sizeof(row) - 8; i++) k += snprintf(row + k, sizeof(row) - (size_t)k, "%s%s", i ? " · " : "", f[i]);
        tput(first ? 1 : 0, "%s", row);
        first = false;
    }
}
static void fmt_plain(char *body) {
    char *p = body, *ln;
    while ((ln = next_line(&p))) {
        for (char *c = ln; *c; c++) if ((unsigned char)*c < 0x20) *c = ' ';
        tput(0, "%s", ln);
    }
}
static void open_text(uint32_t size) {
    uint32_t n = size > TXT_MAX ? TXT_MAX : size, off = size - n;
    char *raw = ps(n + 1);
    if (!raw || !text_begin()) {DROP(raw); return;}
    int got = sd_read(cv->name, off, raw, (int)n);
    if (got < 0) {DROP(raw); say_text(T(S_CV_ERR_READ), sd_error_text()); return;}
    raw[got] = 0;
    char *body = raw;
    if (off) {char *nl = strchr(raw, '\n'); body = nl ? nl + 1 : raw; tput(2, T(S_CV_TAIL), (int)(n / 1024));} /* перший рядок — неповний */
    if (!strcasecmp(cv->name, "NETS.CSV")) fmt_nets(body);
    else if (!strcasecmp(cv->name, "CHAN.CSV")) fmt_chan(body);
    else if (!strcasecmp(cv->name, "INTF.CSV")) fmt_intf(body);
    else if (!strcasecmp(cv->name, "DEVSIG.CSV")) fmt_devsig(body);
    else if (!strncasecmp(cv->name, "IQ", 2) && ext_is(".TXT")) fmt_iqtxt(body);
    else if (ext_is(".CSV")) fmt_csv(body);
    else fmt_plain(body);
    if (!cv->tlen) tput(2, "—");
    DROP(raw);
    wrap();
}

/* ---------- знімок IQ: спектр і водоспад ---------- */
static const char *kv(const char *t, const char *key) { /* значення ключа на початку рядка опису */
    size_t kl = strlen(key);
    for (const char *p = strstr(t, key); p; p = strstr(p + 1, key)) if (p == t || p[-1] == '\n') return p + kl;
    return NULL;
}
static void kv_str(const char *t, const char *key, char *out, int n) {
    const char *v = kv(t, key);
    int k = 0;
    while (v && v[k] && v[k] != '\n' && v[k] != '\r' && k < n - 1) {out[k] = v[k]; k++;}
    out[k] = 0;
}
static void open_iq(void) {
    int8_t *iq = ps(2 * SD_IQ_N);
    char *t = ps(2048);
    if (!iq || !t) {DROP(iq); DROP(t); say_text("%s", T(S_CV_ERR_MEM)); return;}
    int got = sd_read(cv->name, 0, iq, 2 * SD_IQ_N), nseg = got / 2 / SV_FFT_N;
    if (nseg < 1) {say_text(T(S_CV_ERR_READ), got < 0 ? sd_error_text() : "<1"); DROP(iq); DROP(t); return;}
    char tn[SD_NAME_MAX], gain[24], org[24], v[24];
    snprintf(tn, sizeof(tn), "%.8s.TXT", cv->name); /* опис — той самий номер */
    int tg = sd_read(tn, 0, t, 2047);
    t[tg > 0 ? tg : 0] = 0;
    kv_str(t, "freq_mhz=", v, sizeof(v)); unsigned freq = (unsigned)strtoul(v, NULL, 10);
    kv_str(t, "rate_msps=", v, sizeof(v)); unsigned msps = (unsigned)strtoul(v, NULL, 10);
    kv_str(t, "uptime_ms=", v, sizeof(v)); unsigned long up = strtoul(v, NULL, 10) / 1000;
    char lvl[16]; kv_str(t, "level_dbfs=", lvl, sizeof(lvl));
    kv_str(t, "gain=", gain, sizeof(gain)); kv_str(t, "origin=", org, sizeof(org));
    const float *s = sv_measure_cs8(iq, 0, nseg, true);
    if (!s) {say_text("%s", T(S_CV_ERR_MEM)); DROP(iq); DROP(t); return;}
    memcpy(cv->spec, s, sizeof(cv->spec));
    cv->wf = ps((size_t)nseg * SV_BINS);
    cv->wf_rows = cv->wf ? nseg : 0;
    for (int r = 0; r < cv->wf_rows; r++) { /* кожен сегмент — рядок водоспаду: як сигнал мінявся за час знімка */
        s = sv_measure_cs8(iq, r, 1, true);
        for (int k = 0; k < SV_BINS; k++) {int x = (int)lroundf(s[k]); cv->wf[r * SV_BINS + k] = (int8_t)(x < -128 ? -128 : x > 127 ? 127 : x);}
    }
    sv_autoscale(cv->spec, SV_BINS, (float *)t, &cv->ref, &cv->range); /* опис уже розібрано — буфер стає чернеткою */
    sv_waterfall_lut(cv->lut);
    cv->f0 = cv->f1 = 0;
    if (freq && msps) {
        cv->f0 = freq + (float)(BIN0 - SV_FFT_N / 2) * msps / SV_FFT_N;
        cv->f1 = freq + (float)(BIN0 + SV_BINS - SV_FFT_N / 2) * msps / SV_FFT_N;
        snprintf(cv->head, sizeof(cv->head), T(S_CV_IQ_HEAD), freq, (int)lroundf(cv->f1 - cv->f0), (int)((got / 2) / msps), lvl[0] ? lvl : "?");
    } else snprintf(cv->head, sizeof(cv->head), "%s", T(S_CV_IQ_NODESC));
    if (up) {char d[32], g[32]; dur(up, d, sizeof(d)); gain_text(gain, g, sizeof(g)); snprintf(cv->hint, sizeof(cv->hint), T(S_CV_IQ_HINT), org[0] ? origin_text(org) : "?", d, g);}
    cv->kind = CV_IQ;
    DROP(iq); DROP(t);
}
static void draw_iq(void) {
    uint16_t *b = cp_lcd_strip();
    int16_t top[W];
    char s[32];
    int range = cv->range > 0 ? cv->range : 40, ref = cv->ref;
    for (int x = 0; x < W; x++) top[x] = (int16_t)(SP_Y + (int)((ref - cv->spec[x * SV_BINS / W]) * SP_H / range));
    for (int y0 = 0; y0 < CV_H; y0 += STRIP) {
        int h = CV_H - y0 < STRIP ? CV_H - y0 : STRIP;
        cp_fill(b, W, h, C_BG);
        for (int yy = 0; yy < h; yy++) {
            int y = y0 + yy;
            uint16_t *row = b + yy * W;
            if (y >= SP_Y && y < SP_Y + SP_H) { /* спектр: заливка під кривою, сітка — чверті висоти */
                bool grid = (y - SP_Y) % (SP_H / 4) == 0;
                for (int x = 0; x < W; x++) row[x] = y > top[x] + 1 ? cp_rgb(20, 110, 60) : y >= top[x] ? cp_rgb(80, 255, 140) : grid ? cp_rgb(30, 36, 56) : C_BG;
            } else if (y >= WF_Y && cv->wf_rows) { /* водоспад: перші відліки знімка — угорі */
                const int8_t *r = cv->wf + (size_t)((y - WF_Y) * cv->wf_rows / WF_H) * SV_BINS;
                for (int x = 0; x < W; x++) {
                    int v = (r[x * SV_BINS / W] - (ref - range)) * 255 / range;
                    row[x] = cv->lut[v < 0 ? 0 : v > 255 ? 255 : v];
                }
            } else if (y >= AX_Y && y < AX_Y + 3 && cv->f1 > cv->f0) {
                for (int k = 0; k <= 4; k++) row[k * (W - 1) / 4] = cp_rgb(150, 160, 190); /* риски шкали */
            }
        }
        cp_text(b, W, h, 3, 1 - y0, cv->head, cp_rgb(255, 210, 0), &f12);
        if (cv->f1 > cv->f0) {
            uint16_t c = cp_rgb(170, 180, 205);
            snprintf(s, sizeof(s), "%.1f", cv->f0); cp_text(b, W, h, 2, AX_Y + 2 - y0, s, c, &f12);
            snprintf(s, sizeof(s), "%.1f", (cv->f0 + cv->f1) / 2); cp_text(b, W, h, (W - cp_text_w(s, &f12)) / 2, AX_Y + 2 - y0, s, c, &f12);
            snprintf(s, sizeof(s), "%.1f %s", cv->f1, T(S_MHZ)); cp_text(b, W, h, W - 2 - cp_text_w(s, &f12), AX_Y + 2 - y0, s, c, &f12);
        }
        cp_lcd_blit(0, VY + y0, W, h, b);
    }
}

/* ---------- PNG: розбір шматків, zlib — розпаковувачем ПЗУ, фільтри рядків, RGB565 ---------- */
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static int paeth(int a, int b, int c) {
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}
static void open_png(uint32_t size) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    const char *bad = ui_lang ? "unsupported format" : "непідтримуваний формат", *broken = ui_lang ? "damaged data" : "пошкоджені дані";
    if (size > PNG_MAX) {char sz[24]; snprintf(sz, sizeof(sz), "%lu %s", (unsigned long)(size / 1024), ui_lang ? "KB" : "КБ"); say_text(T(S_CV_ERR_BIG), sz); return;}
    uint8_t *f = ps(size), *cat = NULL, *raw = NULL;
    tinfl_decompressor *dc = NULL;
    const char *why = NULL;
    if (!f) {why = T(S_CV_ERR_MEM); goto done;}
    if (sd_read(cv->name, 0, f, (int)size) != (int)size) {say_text(T(S_CV_ERR_READ), sd_error_text()); goto done;}
    if (size < 45 || memcmp(f, sig, 8)) {why = bad; goto done;}
    uint32_t w = 0, h = 0, ilen = 0, nidat = 0, pos;
    int depth = 0, ctype = -1, lace = 0;
    const uint8_t *idat = NULL;
    for (pos = 8; pos + 12 <= size;) { /* перший прохід: розмір, формат, скільки шматків даних */
        uint32_t len = be32(f + pos);
        if (len > size - pos - 12) break;
        const uint8_t *ty = f + pos + 4, *d = f + pos + 8;
        if (!memcmp(ty, "IHDR", 4) && len >= 13) {w = be32(d); h = be32(d + 4); depth = d[8]; ctype = d[9]; lace = d[12];}
        else if (!memcmp(ty, "IDAT", 4)) {if (!nidat) idat = d; nidat++; ilen += len;}
        else if (!memcmp(ty, "IEND", 4)) break;
        pos += 12 + len;
    }
    int ch = ctype == 0 ? 1 : ctype == 2 ? 3 : ctype == 4 ? 2 : ctype == 6 ? 4 : 0;
    if (!w || !h || w > IMG_MAX || h > IMG_MAX || depth != 8 || !ch || lace || !nidat) {why = bad; goto done;}
    if (nidat > 1) { /* кілька шматків IDAT — склеїти (наші знімки — один) */
        if (!(cat = ps(ilen))) {why = T(S_CV_ERR_MEM); goto done;}
        uint32_t k = 0;
        for (pos = 8; pos + 12 <= size;) {
            uint32_t len = be32(f + pos);
            if (len > size - pos - 12) break;
            if (!memcmp(f + pos + 4, "IDAT", 4)) {memcpy(cat + k, f + pos + 8, len); k += len;}
            pos += 12 + len;
        }
        idat = cat;
    }
    size_t st = (size_t)w * ch, rawn = (st + 1) * h;
    raw = ps(rawn);
    dc = heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM);
    cv->img = ps((size_t)w * h * 2);
    if (!raw || !dc || !cv->img) {why = T(S_CV_ERR_MEM); goto done;}
    tinfl_init(dc);
    size_t in = ilen, out = rawn;
    tinfl_status zs = tinfl_decompress(dc, idat, &in, raw, raw, &out, TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    if (zs < TINFL_STATUS_DONE || out != rawn) {why = broken; goto done;}
    for (uint32_t y = 0; y < h; y++) { /* фільтри рядків PNG (у наших знімках — «немає») */
        uint8_t *cur = raw + y * (st + 1) + 1, *prev = y ? cur - (st + 1) : NULL, ft = cur[-1];
        if (ft > 4) {why = broken; goto done;}
        if (ft) for (size_t i = 0; i < st; i++) {
            int a = i >= (size_t)ch ? cur[i - ch] : 0, b = prev ? prev[i] : 0, c = prev && i >= (size_t)ch ? prev[i - ch] : 0;
            cur[i] = (uint8_t)(cur[i] + (ft == 1 ? a : ft == 2 ? b : ft == 3 ? (a + b) / 2 : paeth(a, b, c)));
        }
        uint16_t *o = cv->img + (size_t)y * w;
        for (uint32_t x = 0; x < w; x++) {
            const uint8_t *px = cur + x * ch;
            unsigned r = px[0], g = ch >= 3 ? px[1] : px[0], bl = ch >= 3 ? px[2] : px[0];
            if (ch == 2 || ch == 4) {unsigned al = px[ch - 1]; r = (r * al + 8 * (255 - al)) / 255; g = (g * al + 10 * (255 - al)) / 255; bl = (bl * al + 20 * (255 - al)) / 255;}
            o[x] = cp_rgb(r, g, bl);
        }
    }
    cv->iw = (int)w; cv->ih = (int)h;
    cv->kind = CV_IMG;
    snprintf(cv->hint, sizeof(cv->hint), T(S_CV_HINT_IMG), cv->iw, cv->ih);
done:
    if (cv->kind != CV_IMG) DROP(cv->img);
    DROP(f); DROP(cat); DROP(raw); DROP(dc);
    if (why) say_text(T(S_CV_ERR_PNG), why);
}
static void draw_fit(int ry, int rh, uint16_t bg) { /* картинка цілком у смузі ry…ry+rh, без збільшення */
    float s = fminf(fminf((float)W / cv->iw, (float)rh / cv->ih), 1.0f);
    int dw = (int)lroundf(cv->iw * s), dh = (int)lroundf(cv->ih * s);
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    int x0 = (W - dw) / 2, yo = (rh - dh) / 2;
    uint16_t *b = cp_lcd_strip();
    for (int y0 = 0; y0 < rh; y0 += STRIP) {
        int h = rh - y0 < STRIP ? rh - y0 : STRIP;
        cp_fill(b, W, h, bg);
        for (int yy = 0; yy < h; yy++) {
            int y = y0 + yy - yo;
            if (y < 0 || y >= dh) continue;
            const uint16_t *src = cv->img + (size_t)(y * cv->ih / dh) * cv->iw;
            uint16_t *d = b + yy * W + x0;
            for (int x = 0; x < dw; x++) d[x] = src[x * cv->iw / dw];
        }
        cp_lcd_blit(0, ry + y0, W, h, b);
    }
}

/* ---------- загальне ---------- */
bool cv_open(const char *name, uint32_t size) {
    if (!cv) cv = heap_caps_calloc(1, sizeof(cv_t), MALLOC_CAP_SPIRAM);
    if (!cv) return false;
    bufs_free();
    cv->kind = CV_NONE; cv->head[0] = cv->hint[0] = 0; cv->scroll = 0; cv->wf_rows = 0; cv->iw = cv->ih = 0; cv->dirty = true;
    snprintf(cv->name, sizeof(cv->name), "%s", name);
    if (ext_is(".PNG")) open_png(size);
    else if (ext_is(".CS8")) open_iq();
    else if (ext_is(".TXT") || ext_is(".CSV") || ext_is(".LOG")) open_text(size);
    else say_text("%s", T(S_CV_UNKNOWN));
    return cv->kind != CV_NONE;
}
void cv_paint(void) {
    if (!cv) return;
    cv->dirty = false;
    if (cv->kind == CV_IMG) draw_fit(VY, CV_H, C_BG);
    else if (cv->kind == CV_IQ) draw_iq();
    else if (cv->kind == CV_TEXT) draw_text();
}
bool cv_step(void) {
    if (!cv || !cv->kind || !cv->dirty) return false;
    cv_paint();
    return true;
}
void cv_draw_full(void) { if (cv && cv->kind == CV_IMG) draw_fit(0, CP_LCD_H, cp_rgb(0, 0, 0)); }
