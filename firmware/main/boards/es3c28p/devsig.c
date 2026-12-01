/* Розділ «Розумний дім» — див. devsig.h. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "devsig.h"
#include "es3c28p.h"
#include "lang.h"
#include "sdcard.h"
#include "wifi_text.h"
#include "oui_tab.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

#define W CP_LCD_W
#define VY 20                 /* поле — під шапкою */
#define VH 166                /* до рядка підказки (y186) */
#define STRIP 20
#define DV_MAX 48
#define AP_MAX 48
#define HIST_N 120            /* графік: 120 відрізків по 0,5 с = хвилина */
#define BIN_US 500000
#define MARKS_MAX 24
#define CARD_Y 16             /* картка «Поруч» */
#define CARD_H 44
#define LIST_Y 62             /* перелік під карткою */
#define ROWH 36
#define DWELL_BUSY_US 320000  /* канал, де є мережі чи пристрої */
#define DWELL_IDLE_US 110000  /* порожній — коротко, лише щоб помітити нові */
#define SUG_MIN_DBM -75       /* «поруч» — сильніше за це */
#define SUG_GAP_DB 3          /* інший пристрій забирає картку «Поруч», лише якщо сильніший на стільки */
#define LOST_US 20000000      /* стежимо, а пристрою не чути 20 с — шукати на інших каналах */
#define RESORT_US 10000000    /* перелік пересортовується не частіше (і не за 5 с після дотику) — дотик влучає в намальоване */
#define GRAPH_X 34
#define GRAPH_Y 86
#define GRAPH_H 62
#define C_BG cp_rgb(8, 10, 20)
#define C_TEXT cp_rgb(230, 240, 255)
#define C_DIM cp_rgb(120, 130, 160)
#define C_GREEN cp_rgb(60, 255, 120)
#define C_SMART cp_rgb(140, 235, 170)
#define C_YEL cp_rgb(255, 210, 0)
#define C_RED cp_rgb(255, 60, 60)
#define C_TILE cp_rgb(26, 32, 56)
#define C_ROW_A cp_rgb(14, 18, 32)
#define C_ROW_B cp_rgb(22, 27, 46)
#define C_EDGE cp_rgb(60, 70, 100)

enum { DF_DATA = 1, DF_PROBE = 2, DF_RANDOM = 4, DF_BSSID = 8 };
typedef struct {
    uint8_t mac[6], bssid[6];
    uint8_t chan, flags;
    int8_t last, best;
    float avg;                /* ковзне середнє рівня, дБм */
    uint32_t frames;
    int64_t first_us, last_us;
    uint16_t win[6];          /* кадрів за кожні 10 с останньої хвилини */
    uint8_t wi;
    int64_t wi_us;
    char probe[24];           /* мережа, яку пристрій кличе (запити пошуку) — коли він не підключений */
} dv_t;
typedef struct { uint8_t bssid[6], chan; int8_t rssi; char ssid[33]; int64_t last_us; } ap_t;
typedef struct { int8_t avg, mn, mx; uint16_t fpm; } mark_t;
typedef struct {
    dv_t dv[DV_MAX];
    int ndv;
    ap_t ap[AP_MAX];
    int nap;
    uint8_t ord[DV_MAX];      /* порядок рядків (за силою), сталий між пересортуваннями; нові — у кінець */
    int nord;
    uint8_t prev_ord[DV_MAX]; /* попередній порядок: дотик за 0,7 с після пересортування — ще по ньому (людина цілилась у старе) */
    int prev_nord;
    int64_t sort_us, touch_us;
    bool on, tracking, lost;
    unsigned chan, rr, hops;  /* канал зараз, наступний за колом, лічильник кроків */
    int64_t hop_us, restart_us, sug_us, draw_us;
    int sug;                  /* запропонований «Поруч» (номер у dv) або −1 */
    bool sug_clear;           /* явно найближчий: сильніший за інших щонайменше на 8 дБ */
    uint8_t tmac[6];          /* за ким стежимо */
    volatile uint32_t t_frames;
    volatile int32_t t_sum;
    volatile int16_t t_cnt;
    volatile int8_t t_last;
    volatile uint8_t t_chan;
    volatile int64_t t_last_us;
    int64_t follow_us, bin_us, shown_us;
    int8_t hist[HIST_N];      /* середнє за кожні 0,5 с; −128 — не чути */
    int hist_n;
    int8_t shown, tbest, tworst;
    bool shown_ok, tany;
    uint32_t clicked;         /* для тону: скільки кадрів уже «проклацано» */
    mark_t marks[MARKS_MAX];
    int nmarks, mark_no;
    bool mark_wait;           /* позначку натиснуто, коли пристрій мовчав: заповнить перший же кадр */
    int64_t mark_us;
    int64_t sweep_us;         /* загубили: раз на 8 с — швидкий обхід інших каналів */
    int sweep_left;
    unsigned lost_n;          /* скільки разів губили (для DEV?) */
    bool tone;
    uint8_t led;              /* який колір зараз на світлодіоді (щоб не оновлювати щокадру) */
    int64_t beep_off_us;
    uint32_t total;
    int scroll;
    bool dirty;
} ds_t;
static ds_t *ds;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED; /* таблиці пише задача драйвера Wi-Fi, читає інтерфейс */

/* ---------- виробник за адресою ---------- */
static int vendor(const uint8_t *m) {
    uint32_t key = (uint32_t)m[0] << 16 | (uint32_t)m[1] << 8 | m[2];
    int lo = 0, hi = OUI_N - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        uint32_t k = oui_tab[mid] >> 8;
        if (k == key) return (int)(oui_tab[mid] & 255);
        if (k < key) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}
static void name_of(const dv_t *d, char *buf, int n) {
    if (d->flags & DF_RANDOM) {snprintf(buf, (size_t)n, "%s …%02X:%02X", T(S_DV_PHONE), d->mac[4], d->mac[5]); return;}
    int v = vendor(d->mac);
    snprintf(buf, (size_t)n, "%s …%02X:%02X:%02X", v >= 0 ? oui_names[v] : T(S_DV_UNKNOWN), d->mac[3], d->mac[4], d->mac[5]);
}
static bool smart_vendor(const dv_t *d) { int v = vendor(d->mac); return !(d->flags & DF_RANDOM) && v >= 0 && oui_smart[v]; }

/* ---------- кадри (задача драйвера Wi-Fi; коротко, під замком) ---------- */
static int find_ap(const uint8_t *b) {
    for (int i = 0; i < ds->nap; i++) if (!memcmp(ds->ap[i].bssid, b, 6)) return i;
    return -1;
}
static void note_ap(const uint8_t *bssid, const uint8_t *ie, int n, int rssi, unsigned chan, int64_t now) {
    int i = find_ap(bssid);
    if (i < 0) {
        if (ds->nap < AP_MAX) i = ds->nap++;
        else {i = 0; for (int k = 1; k < ds->nap; k++) if (ds->ap[k].last_us < ds->ap[i].last_us) i = k;}
        memset(&ds->ap[i], 0, sizeof(ap_t));
        memcpy(ds->ap[i].bssid, bssid, 6);
    }
    ap_t *a = &ds->ap[i];
    a->rssi = (int8_t)rssi; a->last_us = now; a->chan = (uint8_t)chan;
    for (int p = 0; p + 2 <= n;) {
        int t = ie[p], l = ie[p + 1];
        if (p + 2 + l > n) break;
        if (t == 0 && l > 0 && l <= 32 && !a->ssid[0] && ie[p + 2]) {memcpy(a->ssid, ie + p + 2, (size_t)l); a->ssid[l] = 0;}
        if (t == 3 && l == 1 && ie[p + 2] >= 1 && ie[p + 2] <= 14) a->chan = ie[p + 2]; /* справжній канал мережі (сусідній канал теж чути) */
        p += 2 + l;
    }
}
static void note_sta(const uint8_t *mac, const uint8_t *bssid, unsigned flags, const uint8_t *probe, int plen, int rssi, unsigned chan, int64_t now) {
    int i;
    for (i = 0; i < ds->ndv; i++) if (!memcmp(ds->dv[i].mac, mac, 6)) break;
    if (i == ds->ndv) {
        if (ds->ndv < DV_MAX) ds->ndv++;
        else { /* витіснити найдавніше чутий (крім того, за яким стежимо) */
            int old = -1;
            for (int k = 0; k < ds->ndv; k++)
                if (!(ds->tracking && !memcmp(ds->dv[k].mac, ds->tmac, 6)) && (old < 0 || ds->dv[k].last_us < ds->dv[old].last_us)) old = k;
            i = old < 0 ? 0 : old;
        }
        dv_t *d = &ds->dv[i];
        memset(d, 0, sizeof(*d));
        memcpy(d->mac, mac, 6);
        d->first_us = d->wi_us = now; d->best = -127; d->avg = (float)rssi;
        if (mac[0] & 2) d->flags |= DF_RANDOM; /* місцево призначена адреса — так ховаються телефони й ноутбуки */
    }
    dv_t *d = &ds->dv[i];
    d->flags |= (uint8_t)flags;
    if (bssid && ((flags & DF_DATA) || !(d->flags & DF_BSSID))) {memcpy(d->bssid, bssid, 6); d->flags |= DF_BSSID;}
    if (probe && plen > 0 && plen < (int)sizeof(d->probe)) {memcpy(d->probe, probe, (size_t)plen); d->probe[plen] = 0;}
    if (flags & DF_DATA) { /* дані — на каналі мережі; сусідній канал теж чути, тож канал беремо з маяка роутера */
        int a = find_ap(d->bssid);
        chan = a >= 0 && ds->ap[a].chan ? ds->ap[a].chan : chan;
    }
    if ((flags & DF_DATA) || !d->chan) d->chan = (uint8_t)chan; /* запити пошуку йдуть на всіх каналах */
    d->last = (int8_t)rssi;
    if (rssi > d->best) d->best = (int8_t)rssi;
    d->avg += ((float)rssi - d->avg) * 0.3f;
    d->frames++; d->last_us = now;
    if (now - d->wi_us > 70000000) {memset(d->win, 0, sizeof(d->win)); d->wi_us = now;}
    while (now - d->wi_us >= 10000000) {d->wi = (uint8_t)((d->wi + 1) % 6); d->win[d->wi] = 0; d->wi_us += 10000000;}
    if (d->win[d->wi] < 65535) d->win[d->wi]++;
    if (ds->tracking && !memcmp(mac, ds->tmac, 6)) {
        ds->t_frames++; ds->t_sum += rssi; ds->t_cnt++; ds->t_last = (int8_t)rssi; ds->t_last_us = now; ds->t_chan = (uint8_t)chan;
    }
}
static void on_frame(const uint8_t *f, unsigned len, int rssi, unsigned chan) {
    if (!ds || !ds->on || len < 24) return;
    unsigned type = (f[0] >> 2) & 3, sub = f[0] >> 4, to = f[1] & 1, from = (f[1] >> 1) & 1;
    const uint8_t *a1 = f + 4, *a2 = f + 10, *a3 = f + 16;
    if (a2[0] & 1) return; /* адреса передавача не може бути груповою */
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&lock);
    ds->total++;
    if (type == 0) {                                  /* керування */
        if ((sub == 8 || sub == 5) && len >= 40) note_ap(a3, f + 36, (int)len - 40, rssi, chan, now); /* маяк / відповідь роутера */
        else if (sub == 4) {                          /* запит пошуку: пристрій кличе мережу */
            const uint8_t *ie = f + 24, *ss = NULL;
            int n = (int)len - 28, sl = 0;
            if (n >= 2 && ie[0] == 0 && ie[1] <= 32 && 2 + ie[1] <= n) {ss = ie + 2; sl = ie[1];}
            if (find_ap(a2) < 0) note_sta(a2, NULL, DF_PROBE, ss, sl, rssi, chan, now);
        } else if (memcmp(a2, a3, 6) && find_ap(a2) < 0) note_sta(a2, a3, 0, NULL, 0, rssi, chan, now); /* автентифікація, дії */
    } else if (type == 2 && to && !from && find_ap(a2) < 0) note_sta(a2, a1, DF_DATA, NULL, 0, rssi, chan, now); /* дані пристрій → роутер */
    portEXIT_CRITICAL(&lock);
}

/* ---------- канали ---------- */
static bool chan_busy(unsigned c) {
    for (int i = 0; i < ds->nap; i++) if (ds->ap[i].chan == c) return true;
    for (int i = 0; i < ds->ndv; i++) if (ds->dv[i].chan == c && (ds->dv[i].flags & DF_DATA)) return true;
    return false;
}
static void start_listen(void) {
    ds->on = sdr_local_sniff_start(ds->chan ? ds->chan : 1, on_frame);
    if (ds->on && !ds->chan) ds->chan = 1;
}
static unsigned home_chan(void) { /* канал, де має бути пристрій, за яким стежимо: канал його роутера, інакше — де чули */
    for (int i = 0; i < ds->ndv; i++) if (!memcmp(ds->dv[i].mac, ds->tmac, 6)) {
        int a = (ds->dv[i].flags & DF_BSSID) ? find_ap(ds->dv[i].bssid) : -1;
        if (a >= 0 && ds->ap[a].chan) return ds->ap[a].chan;
        break;
    }
    return ds->t_chan;
}
static void hop(int64_t now) {
    if (now < ds->hop_us) return;
    unsigned c;
    if (ds->tracking && !ds->lost) {ds->hop_us = now + 1000000; return;} /* стоїмо на каналі пристрою */
    if (ds->tracking) { /* загубили: слухаємо канал роутера пристрою, раз на 8 с — швидкий обхід інших (роутер міг змінити канал) */
        unsigned home = home_chan();
        if (!ds->sweep_left && now - ds->sweep_us >= 8000000) {ds->sweep_us = now; ds->sweep_left = 13;}
        if (ds->sweep_left || !home) {ds->sweep_left -= ds->sweep_left > 0; ds->rr = ds->rr % 13 + 1; c = ds->rr; ds->hop_us = now + DWELL_IDLE_US;}
        else {c = home; ds->hop_us = now + 1000000;}
        if (c != ds->chan && sdr_local_sniff_chan(c)) ds->chan = c;
        return;
    }
    ds->rr = ds->rr % 13 + 1;
    c = ds->rr;
    if (!ds->tracking && ds->sug >= 0 && (ds->hops & 1) && ds->dv[ds->sug].chan) c = ds->dv[ds->sug].chan; /* до найближчого — частіше */
    ds->hops++;
    if (sdr_local_sniff_chan(c)) ds->chan = c;
    ds->hop_us = now + (chan_busy(c) ? DWELL_BUSY_US : DWELL_IDLE_US);
}

/* ---------- найближчий пристрій і порядок рядків ---------- */
static float sort_key(const dv_t *d, int64_t now) {
    return (d->flags & DF_RANDOM ? -1000.0f : 0.0f) + d->avg - (now - d->last_us > 60000000 ? 500.0f : 0.0f);
}
static void pick_suggestion(int64_t now) {
    int best = -1;
    float bv = -200, second = -200, cur = -200;
    portENTER_CRITICAL(&lock);
    for (int i = 0; i < ds->ndv; i++) {
        const dv_t *d = &ds->dv[i];
        if ((d->flags & DF_RANDOM) || now - d->last_us > 15000000 || d->frames < 2 || find_ap(d->mac) >= 0) continue;
        if (i == ds->sug) cur = d->avg;
        if (d->avg > bv) {second = bv; bv = d->avg; best = i;} else if (d->avg > second) second = d->avg;
    }
    portEXIT_CRITICAL(&lock);
    int pick = best;
    float pv = bv;
    if (ds->sug >= 0 && cur > -200 && best != ds->sug && bv < cur + SUG_GAP_DB) {pick = ds->sug; pv = cur;} /* не стрибати між двома рівними */
    float other = pick == best ? second : bv;  /* найсильніший серед решти */
    ds->sug = pick >= 0 && pv >= SUG_MIN_DBM ? pick : -1;
    ds->sug_clear = ds->sug >= 0 && pv - other >= 8;
}
static void append_new(void) { /* нові пристрої — у кінець переліку, решта рядків не рухається */
    uint8_t in[DV_MAX] = {0};
    for (int r = 0; r < ds->nord; r++) if (ds->ord[r] < DV_MAX) in[ds->ord[r]] = 1;
    portENTER_CRITICAL(&lock);
    int n = ds->ndv;
    portEXIT_CRITICAL(&lock);
    for (int i = 0; i < n && ds->nord < DV_MAX; i++) if (!in[i] && find_ap(ds->dv[i].mac) < 0) ds->ord[ds->nord++] = (uint8_t)i;
}
static void resort(int64_t now) {
    float key[DV_MAX];
    int n = 0;
    memcpy(ds->prev_ord, ds->ord, sizeof(ds->ord)); ds->prev_nord = ds->nord;
    portENTER_CRITICAL(&lock);
    for (int i = 0; i < ds->ndv; i++) if (find_ap(ds->dv[i].mac) < 0) {ds->ord[n] = (uint8_t)i; key[n] = sort_key(&ds->dv[i], now); n++;}
    portEXIT_CRITICAL(&lock);
    for (int a = 1; a < n; a++) { /* вставкою — до 48 рядків */
        uint8_t v = ds->ord[a];
        float kv = key[a];
        int b = a - 1;
        while (b >= 0 && key[b] < kv) {ds->ord[b + 1] = ds->ord[b]; key[b + 1] = key[b]; b--;}
        ds->ord[b + 1] = v; key[b + 1] = kv;
    }
    ds->nord = n;
    ds->sort_us = now;
}

/* ---------- стеження ---------- */
static void mark_finish(int64_t now);
static unsigned home_chan(void);
static void track_tick(int64_t now) {
    if (now - ds->bin_us >= BIN_US) {
        int32_t sum;
        int16_t cnt;
        portENTER_CRITICAL(&lock);
        sum = ds->t_sum; cnt = ds->t_cnt; ds->t_sum = 0; ds->t_cnt = 0;
        portEXIT_CRITICAL(&lock);
        int8_t v = cnt ? (int8_t)lroundf((float)sum / cnt) : -128;
        if (ds->hist_n == HIST_N) {memmove(ds->hist, ds->hist + 1, HIST_N - 1); ds->hist_n--;}
        ds->hist[ds->hist_n++] = v;
        ds->bin_us += BIN_US;
        if (now - ds->bin_us > BIN_US) ds->bin_us = now;
        if (v > -128) {
            if (!ds->tany || v > ds->tbest) ds->tbest = v;
            if (!ds->tany || v < ds->tworst) ds->tworst = v;
            ds->tany = true;
        }
        ds->dirty = true;
    }
    if (now - ds->shown_us >= 1000000) { /* велике число — середнє за 3 с, раз на секунду: не мерехтить */
        ds->shown_us = now;
        int s = 0, k = 0;
        for (int i = ds->hist_n - 1; i >= 0 && i >= ds->hist_n - 6; i--) if (ds->hist[i] > -128) {s += ds->hist[i]; k++;}
        if (k) {ds->shown = (int8_t)lroundf((float)s / k); ds->shown_ok = true;}
        ds->dirty = true;
    }
    int64_t last = ds->t_last_us;
    if (!ds->lost && now - ds->follow_us > LOST_US && (!last || now - last > LOST_US)) {ds->lost = true; ds->lost_n++; ds->hop_us = 0; ds->sweep_us = now; ds->sweep_left = 0;}
    if (ds->lost && last && now - last < 1000000) { /* знову чути — назад на канал його роутера */
        unsigned c = home_chan();
        ds->lost = false; ds->sweep_left = 0;
        if (c && sdr_local_sniff_chan(c)) ds->chan = c;
    }
    if (ds->mark_wait && ds->hist_n && ds->hist[ds->hist_n - 1] > -128 && last > ds->mark_us) mark_finish(now); /* перший кадр після натискання */
    else if (ds->mark_wait && now - ds->mark_us > 60000000) {ds->mark_wait = false; ds->mark_no--; ds->dirty = true;} /* хвилину мовчить — точку не ставимо */
    bool fresh = last && now - last < 5000000;
    int r = ds->shown;
    uint8_t led = !fresh ? 4 : r >= -67 ? 1 : r >= -78 ? 2 : 3;
    if (led != ds->led) {
        ds->led = led;
        if (led == 4) cp_led_set(0, 0, 30);           /* синій — пристрою зараз не чути */
        else if (led == 1) cp_led_set(0, 50, 0);
        else if (led == 2) cp_led_set(50, 40, 0);
        else cp_led_set(60, 0, 0);
    }
}
static void tone_tick(int64_t now) {
    if (!ds->tone) return;
    if (ds->beep_off_us && now >= ds->beep_off_us) {ds->beep_off_us = 0; cp_audio_tone(0, 0);}
    uint32_t f = ds->t_frames;
    if (ds->tracking && f != ds->clicked) { /* клацання на кожен кадр пристрою, вище — сильніше */
        ds->clicked = f;
        int hz = 300 + (ds->t_last + 100) * 30;
        hz = hz < 300 ? 300 : hz > 2600 ? 2600 : hz;
        cp_audio_tone((unsigned)hz, 7000);
        ds->beep_off_us = now + 45000;
    }
}

/* ---------- малювання ---------- */
static void bars(uint16_t *b, int h, int x0, int ytop, int rssi) { /* смужки сили, як у переліку мереж */
    int n = wt_bars(rssi);
    uint16_t on = n >= 3 ? C_GREEN : n == 2 ? C_YEL : C_RED;
    for (int k = 0; k < 4; k++) {
        int bh = 5 + k * 4, x = x0 + k * 6;
        for (int yy = 0; yy < h; yy++) {
            int y = yy - ytop;
            if (y < 22 - bh || y >= 22) continue;
            for (int xx = 0; xx < 4; xx++) b[yy * W + x + xx] = k < n ? on : C_EDGE;
        }
    }
}
static void fit(char *s, int maxw, const cfont_t *f) { /* обрізати по літерах і поставити «…», щоб умістилось у maxw px */
    if (cp_text_w(s, f) <= maxw) return;
    int n = (int)strlen(s);
    while (n > 0) {
        do n--; while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80);
        memcpy(s + n, "…", 4);
        if (cp_text_w(s, f) <= maxw) return;
    }
}
static const char *ago(int64_t us, char *buf, int n) {
    int s = (int)(us / 1000000);
    if (s < 2) snprintf(buf, (size_t)n, "%s", T(S_DV_JUST));
    else if (s < 120) snprintf(buf, (size_t)n, T(S_DV_AGO_SEC), s);
    else snprintf(buf, (size_t)n, T(S_DV_AGO_MIN), s / 60);
    return buf;
}
static unsigned fpm_of(const dv_t *d, int64_t now) { /* кадрів за останню хвилину: відрізки по 10 с, старші за хвилину — не рахуються */
    int adv = (int)((now - d->wi_us) / 10000000);
    if (adv >= 6) return 0;
    unsigned s = 0;
    for (int k = 0; k < 6 - adv; k++) s += d->win[(d->wi + 6 - k) % 6];
    return s;
}
static const char *net_of(const dv_t *d) {
    if (!(d->flags & DF_BSSID)) return "";
    int a = find_ap(d->bssid);
    return a < 0 ? "" : ds->ap[a].ssid[0] ? ds->ap[a].ssid : T(S_U_HIDDEN);
}
static void row2_text(const dv_t *d, int64_t now, char *s, int n) {
    char ag[24];
    const char *net = net_of(d);
    if (!(d->flags & DF_DATA) && (d->flags & DF_PROBE)) { /* лише кличе мережу — не підключений */
        if (d->probe[0]) snprintf(s, (size_t)n, T(S_DV_PROBE), (int)lroundf(d->avg), d->probe);
        else snprintf(s, (size_t)n, T(S_DV_PROBE_ANY), (int)lroundf(d->avg));
        return;
    }
    (void)ag;
    snprintf(s, (size_t)n, T(S_DV_ROW2), (int)lroundf(d->avg), (unsigned)d->chan, net[0] ? " · " : "", net, fpm_of(d, now));
}
static void draw_list(int64_t now) {
    uint16_t *b = cp_lcd_strip();
    char s[160], nm[48];
    const dv_t *sg = ds->sug >= 0 ? &ds->dv[ds->sug] : NULL;
    int vis = 0;
    for (int i = 0; i < ds->nord; i++) if (!(ds->dv[ds->ord[i]].flags & DF_RANDOM)) vis++;
    for (int y0 = 0; y0 < VH; y0 += STRIP) {
        int h = VH - y0 < STRIP ? VH - y0 : STRIP;
        cp_fill(b, W, h, C_BG);
        /* рядок стану: що слухаємо */
        snprintf(s, sizeof(s), T(S_DV_STATUS), ds->chan, vis, ds->nap);
        cp_text(b, W, h, 4, 1 - y0, ds->on ? s : T(S_DV_NOLISTEN), ds->on ? C_DIM : C_RED, &f12);
        /* картка «Поруч» */
        for (int yy = 0; yy < h; yy++) {
            int y = y0 + yy;
            if (y < CARD_Y || y >= CARD_Y + CARD_H) continue;
            bool edge = y == CARD_Y || y == CARD_Y + CARD_H - 1;
            for (int x = 2; x < W - 2; x++) b[yy * W + x] = edge || x == 2 || x == W - 3 ? (sg ? C_GREEN : C_EDGE) : C_TILE;
        }
        if (sg) {
            name_of(sg, nm, sizeof(nm));
            snprintf(s, sizeof(s), T(S_DV_NEAR), nm);
            cp_text(b, W, h, 8, CARD_Y + 4 - y0, s, C_GREEN, &f16b);
            const char *net = net_of(sg);
            snprintf(s, sizeof(s), T(S_DV_NEAR2), (int)lroundf(sg->avg), (unsigned)sg->chan, net[0] ? " · " : "", net);
            int fw = cp_text_w(T(S_DV_FOLLOW_TAP), &f12);
            fit(s, W - 24 - fw - 14, &f12);
            cp_text(b, W, h, 8, CARD_Y + 26 - y0, s, C_TEXT, &f12);
            cp_text(b, W, h, W - 16 - fw, CARD_Y + 26 - y0, T(S_DV_FOLLOW_TAP), C_GREEN, &f12); /* картка — кнопка: стежити ▸ */
            for (int yy = 0; yy < h; yy++) for (int k = 0; k < 5; k++) {
                int y = yy + y0 - (CARD_Y + 27);
                if (y >= k && y <= 9 - k) b[yy * W + W - 12 + k] = C_GREEN;
            }
            bars(b, h, W - 32, CARD_Y + 1 - y0, (int)lroundf(sg->avg));
        } else {
            cp_text(b, W, h, 8, CARD_Y + 5 - y0, T(S_DV_NONE1), C_YEL, &f12);
            cp_text(b, W, h, 8, CARD_Y + 23 - y0, T(S_DV_NONE2), C_DIM, &f12);
        }
        /* перелік */
        for (int r = 0; r < ds->nord; r++) {
            int top = LIST_Y + r * ROWH - ds->scroll;
            if (top >= y0 + h || top + ROWH <= y0 || top + ROWH <= LIST_Y) continue;
            const dv_t *d = &ds->dv[ds->ord[r]];
            uint16_t rbg = (r & 1) ? C_ROW_B : C_ROW_A;
            for (int yy = 0; yy < h; yy++) {
                int y = y0 + yy;
                if (y < top || y >= top + ROWH || y < LIST_Y) continue;
                for (int x = 0; x < W - 4; x++) b[yy * W + x] = y == top + ROWH - 1 ? C_EDGE : rbg;
            }
            if (top < LIST_Y) continue; /* частково під карткою — лише тло (текст не налазить на картку) */
            bool rnd = d->flags & DF_RANDOM;
            char ag[24];
            ago(now - d->last_us, ag, sizeof(ag));
            int aw = cp_text_w(ag, &f12);
            name_of(d, nm, sizeof(nm));
            fit(nm, W - 44 - aw - 12, &f16);
            cp_text(b, W, h, 6, top + 3 - y0, nm, rnd ? C_DIM : smart_vendor(d) ? C_SMART : C_TEXT, &f16);
            cp_text(b, W, h, W - 40 - aw, top + 6 - y0, ag, now - d->last_us < 5000000 ? C_GREEN : C_DIM, &f12); /* «щойно» — живий */
            row2_text(d, now, s, sizeof(s));
            fit(s, W - 48, &f12); /* праворуч — смужки сигналу */
            cp_text(b, W, h, 6, top + 21 - y0, s, C_DIM, &f12);
            bars(b, h, W - 32, top + 6 - y0, (int)lroundf(d->avg));
        }
        int total = ds->nord * ROWH, area = VH - LIST_Y;
        if (total > area) { /* смуга прокрутки */
            int th = area * area / total, max = total - area, sc = ds->scroll < 0 ? 0 : ds->scroll > max ? max : ds->scroll;
            if (th < 12) th = 12;
            int ty = LIST_Y + sc * (area - th) / max;
            for (int yy = 0; yy < h; yy++) {
                int y = y0 + yy;
                if (y < LIST_Y) continue;
                uint16_t c = y >= ty && y < ty + th ? C_DIM : cp_rgb(30, 34, 50);
                b[yy * W + W - 3] = c; b[yy * W + W - 2] = c;
            }
        }
        cp_lcd_blit(0, VY + y0, W, h, b);
    }
}
static int graph_y(int v) { int y = GRAPH_Y + (-30 - v) * GRAPH_H / 70; return y < GRAPH_Y ? GRAPH_Y : y > GRAPH_Y + GRAPH_H ? GRAPH_Y + GRAPH_H : y; }
static void draw_track(int64_t now) {
    uint16_t *b = cp_lcd_strip();
    char s[128], nm[48], ag[24];
    int i = -1;
    for (int k = 0; k < ds->ndv; k++) if (!memcmp(ds->dv[k].mac, ds->tmac, 6)) {i = k; break;}
    const dv_t *d = i >= 0 ? &ds->dv[i] : NULL;
    int64_t last = ds->t_last_us;
    bool live = last && now - last < 2000000, fresh = last && now - last < 5000000;
    int r = ds->shown, bar = (r + 95) * (W - 8) / 60, bestx = (ds->tbest + 95) * (W - 8) / 60;
    bar = !ds->shown_ok || bar < 0 ? 0 : bar > W - 8 ? W - 8 : bar;
    bestx = bestx < 0 ? 0 : bestx > W - 9 ? W - 9 : bestx;
    uint16_t qc = r >= -67 ? C_GREEN : r >= -78 ? C_YEL : C_RED;
    for (int y0 = 0; y0 < VH; y0 += STRIP) {
        int h = VH - y0 < STRIP ? VH - y0 : STRIP;
        cp_fill(b, W, h, C_BG);
        if (d) {
            name_of(d, nm, sizeof(nm));
            const char *net = net_of(d);
            snprintf(s, sizeof(s), T(S_DV_TRK_TOP), (unsigned)(ds->t_chan ? ds->t_chan : d->chan), net[0] ? " · " : "", net);
            cp_text(b, W, h, 4, 1 - y0, s, C_DIM, &f12);
        }
        const char *st = ds->lost ? T(S_DV_SEARCH) : live ? T(S_NS_LIVE) : last ? ago(now - last, ag, sizeof(ag)) : "";
        cp_text(b, W, h, W - 4 - cp_text_w(st, &f12), 1 - y0, st, ds->lost ? C_YEL : live ? C_GREEN : C_DIM, &f12);
        if (!ds->shown_ok) cp_text(b, W, h, 4, 40 - y0, T(S_DV_WAIT), C_YEL, &f16);
        else {
            snprintf(s, sizeof(s), "%d", r);
            cp_text(b, W, h, 4, 16 - y0, s, fresh ? C_TEXT : C_DIM, &f28b);
            cp_text(b, W, h, 8 + cp_text_w(s, &f28b), 26 - y0, T(S_U_DBM), C_DIM, &f16);
            const char *q = wt_quality(r);
            cp_text(b, W, h, W - 4 - cp_text_w(q, &f20b), 22 - y0, q, fresh ? qc : C_DIM, &f20b);
            for (int yy = 0; yy < h; yy++) { /* смуга −95…−35 дБм; біла риска — найкраще за стеження */
                int y = y0 + yy;
                if (y < 52 || y > 66) continue;
                for (int x = 0; x < W - 8; x++)
                    b[yy * W + 4 + x] = y == 52 || y == 66 ? cp_rgb(70, 80, 100) : (ds->tany && x == bestx) ? cp_rgb(255, 255, 255)
                                      : x < bar ? (x < (W - 8) * 17 / 60 ? C_RED : x < (W - 8) * 28 / 60 ? C_YEL : C_GREEN) : 0;
            }
            str_id_t v = r >= -67 ? S_DV_V_OK : r >= -78 ? S_DV_V_FAIR : r >= -85 ? S_DV_V_EDGE : S_DV_V_OUT;
            cp_text(b, W, h, 4, 70 - y0, T(v), fresh ? qc : C_DIM, &f12);
            if (d) {snprintf(s, sizeof(s), T(S_DV_FPM), fpm_of(d, now)); cp_text(b, W, h, W - 4 - cp_text_w(s, &f12), 70 - y0, s, C_DIM, &f12);}
        }
        /* графік хвилини: −30 (верх) … −100 дБм (низ); межі −67 і −80 */
        for (int yy = 0; yy < h; yy++) {
            int y = y0 + yy;
            if (y < GRAPH_Y || y > GRAPH_Y + GRAPH_H) continue;
            uint16_t *row = b + yy * W;
            bool g67 = y == graph_y(-67), g80 = y == graph_y(-80), edge = y == GRAPH_Y + GRAPH_H;
            for (int x = GRAPH_X; x < GRAPH_X + HIST_N * 2; x++) if (edge || ((g67 || g80) && (x & 3) < 2)) row[x] = edge ? C_EDGE : g67 ? cp_rgb(40, 110, 60) : cp_rgb(120, 40, 40);
            for (int k = 0; k < ds->hist_n; k++) {
                int v = ds->hist[k];
                if (v <= -128) continue;
                int top = graph_y(v), x = GRAPH_X + (HIST_N - ds->hist_n + k) * 2;
                if (y >= top) row[x] = row[x + 1] = y == top ? (v >= -67 ? C_GREEN : v >= -78 ? C_YEL : C_RED) : cp_rgb(30, 70, 50);
            }
        }
        cp_text(b, W, h, 2, graph_y(-67) - 6 - y0, "-67", cp_rgb(60, 150, 90), &f12);
        cp_text(b, W, h, 2, graph_y(-80) - 6 - y0, "-80", cp_rgb(170, 70, 70), &f12);
        snprintf(s, sizeof(s), "%s", T(S_DV_MIN1));
        cp_text(b, W, h, GRAPH_X + HIST_N * 2 + 4, GRAPH_Y + GRAPH_H - 12 - y0, s, C_DIM, &f12);
        /* позначки місць */
        if (ds->nmarks || ds->mark_wait) {
            int p = snprintf(s, sizeof(s), "%s", T(S_DV_MARKS)), done = ds->mark_no - (ds->mark_wait ? 1 : 0);
            for (int k = ds->nmarks > 4 ? ds->nmarks - 4 : 0; k < ds->nmarks && p < (int)sizeof(s) - 16; k++)
                p += snprintf(s + p, sizeof(s) - (size_t)p, "  %d: %d", done - ds->nmarks + k + 1, ds->marks[k].avg);
            if (ds->mark_wait) snprintf(s + p, sizeof(s) - (size_t)p, "  %d: %s", ds->mark_no, T(S_DV_MARK_WAIT_SHORT));
            fit(s, W - 8, &f12);
            cp_text(b, W, h, 4, 152 - y0, s, C_TEXT, &f12);
        } else cp_text(b, W, h, 4, 152 - y0, T(S_DV_MARK_HINT), C_DIM, &f12);
        cp_lcd_blit(0, VY + y0, W, h, b);
    }
}
static void draw(void) {
    int64_t now = esp_timer_get_time();
    if (ds->tracking) draw_track(now); else draw_list(now);
}

/* ---------- для ui.c ---------- */
void devsig_enter(void) {
    if (!ds) {ds = heap_caps_calloc(1, sizeof(ds_t), MALLOC_CAP_SPIRAM); if (!ds) return; ds->sug = -1;}
    ds->tracking = ds->lost = false;
    ds->scroll = 0; ds->dirty = true; ds->hop_us = 0;
    start_listen();
}
void devsig_leave(void) {
    if (!ds) return;
    ds->on = false;
    sdr_local_sniff_stop();
    devsig_tone(false);
    cp_led_set(0, 0, 0); ds->led = 0;
}
bool devsig_step(void) {
    if (!ds) return false;
    int64_t now = esp_timer_get_time();
    if (!sdr_local_sniffing() && now - ds->restart_us > 1000000) {ds->restart_us = now; start_listen(); ds->dirty = true;} /* знімок IQ зупинив — знову */
    if (ds->on) hop(now);
    if (ds->tracking) track_tick(now);
    else if (now - ds->sug_us >= 500000) {
        ds->sug_us = now;
        pick_suggestion(now);
        if (now - ds->sort_us >= RESORT_US && now - ds->touch_us > 5000000 && !cp_touch_down()) resort(now);
        else append_new();
        ds->dirty = true;
    }
    tone_tick(now);
    if (now - ds->draw_us >= 500000) ds->dirty = true; /* «N с тому», канал — рухаються */
    if (!ds->dirty) return false;
    ds->dirty = false; ds->draw_us = now;
    draw();
    return true;
}
void devsig_redraw(void) { if (ds) ds->dirty = true; }
void devsig_paint(void) { if (ds) {ds->dirty = false; draw();} }
bool devsig_tracking(void) { return ds && ds->tracking; }
bool devsig_has_suggestion(void) { return ds && !ds->tracking && ds->sug >= 0; }
void devsig_touch(void) { if (ds) ds->touch_us = esp_timer_get_time(); }
bool devsig_follow(int dev) {
    if (!ds) return false;
    int i = dev < 0 ? ds->sug : dev;
    if (i < 0 || i >= ds->ndv) return false;
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&lock);
    memcpy(ds->tmac, ds->dv[i].mac, 6);
    ds->t_frames = 0; ds->t_sum = 0; ds->t_cnt = 0; ds->t_last_us = 0; ds->t_chan = ds->dv[i].chan;
    ds->tracking = true;
    portEXIT_CRITICAL(&lock);
    ds->hist_n = 0; ds->bin_us = ds->shown_us = now; ds->follow_us = now; ds->lost = false; ds->tany = false;
    ds->shown = (int8_t)lroundf(ds->dv[i].avg); ds->shown_ok = now - ds->dv[i].last_us < 5000000; /* одразу — останнє відоме */
    ds->nmarks = 0; ds->mark_no = 0; ds->mark_wait = false; ds->clicked = 0;
    if (ds->t_chan && sdr_local_sniff_chan(ds->t_chan)) ds->chan = ds->t_chan;
    ds->dirty = true;
    return true;
}
void devsig_unfollow(void) {
    if (!ds) return;
    ds->tracking = false; ds->lost = false; ds->hop_us = 0; ds->dirty = true;
    if (ds->tone) cp_audio_tone(0, 0);
    cp_led_set(0, 0, 0); ds->led = 0;
}
int devsig_tap(int y) {
    if (!ds || ds->tracking) return -1;
    int yy = y - VY;
    if (yy >= CARD_Y && yy < CARD_Y + CARD_H) return ds->sug >= 0 ? -2 : -1;
    if (yy < LIST_Y || yy >= VH) return -1;
    int r = (yy - LIST_Y + ds->scroll) / ROWH;
    bool old = esp_timer_get_time() - ds->sort_us < 700000; /* щойно пересортували — людина цілилась у попередній порядок */
    const uint8_t *ord = old ? ds->prev_ord : ds->ord;
    int nord = old ? ds->prev_nord : ds->nord;
    return r >= 0 && r < nord ? ord[r] : -1;
}
void devsig_scroll(int px) { if (ds && ds->scroll != px) {ds->scroll = px; ds->dirty = true;} }
int devsig_list_h(void) { return ds ? ds->nord * ROWH : 0; }
int devsig_list_area(void) { return VH - LIST_Y; }
const char *devsig_title(char *buf, int n) {
    if (!ds || !ds->tracking) {snprintf(buf, (size_t)n, "%s", T(S_PAGE_DEV)); return buf;}
    char nm[48];
    int i = -1;
    for (int k = 0; k < ds->ndv; k++) if (!memcmp(ds->dv[k].mac, ds->tmac, 6)) {i = k; break;}
    if (i >= 0) name_of(&ds->dv[i], nm, sizeof(nm)); else snprintf(nm, sizeof(nm), "%02X:%02X:%02X", ds->tmac[3], ds->tmac[4], ds->tmac[5]);
    snprintf(buf, (size_t)n, T(S_NS_HDR), nm);
    return buf;
}
const char *devsig_hint(void) { return T(ds && ds->tracking ? S_DV_HINT_TRACK : S_DV_HINT_LIST); }
static void mark_store(int avg, int mn, int mx) { /* точка в перелік і на картку */
    int di = -1;
    for (int j = 0; j < ds->ndv; j++) if (!memcmp(ds->dv[j].mac, ds->tmac, 6)) {di = j; break;}
    unsigned fpm = di >= 0 ? fpm_of(&ds->dv[di], esp_timer_get_time()) : 0;
    if (ds->nmarks == MARKS_MAX) {memmove(ds->marks, ds->marks + 1, (MARKS_MAX - 1) * sizeof(mark_t)); ds->nmarks--;}
    ds->marks[ds->nmarks++] = (mark_t){(int8_t)avg, (int8_t)mn, (int8_t)mx, (uint16_t)(fpm > 65535 ? 65535 : fpm)};
    { /* на картку (змонтує сама; картки немає — не пише): видно в «Картці» й на комп'ютері */
        int fd = sd_open_append("DEVSIG.CSV", "uptime_s;mac;vendor;network;channel;point;avg_dbm;min_dbm;max_dbm;frames_per_min\n");
        if (fd >= 0) {
            char line[160];
            int v = vendor(ds->tmac);
            const char *net = di >= 0 ? net_of(&ds->dv[di]) : "";
            snprintf(line, sizeof(line), "%lu;%02x:%02x:%02x:%02x:%02x:%02x;%s;\"%s\";%u;%d;%d;%d;%d;%u\n", (unsigned long)(esp_timer_get_time() / 1000000),
                     ds->tmac[0], ds->tmac[1], ds->tmac[2], ds->tmac[3], ds->tmac[4], ds->tmac[5], v >= 0 ? oui_names[v] : "?", net,
                     home_chan(), ds->mark_no, avg, mn, mx, fpm);
            sd_write_line(fd, line);
            sd_close(fd);
        }
    }
    ds->dirty = true;
}
static void mark_finish(int64_t now) { /* позначка «в очікуванні»: заповнює перший кадр після натискання */
    (void)now;
    int v = ds->hist[ds->hist_n - 1];
    ds->mark_wait = false;
    mark_store(v, v, v);
}
int devsig_mark(char *note, int n) {
    if (!ds || !ds->tracking) return -1;
    if (ds->mark_wait) {snprintf(note, (size_t)n, T(S_DV_MARK_WAIT), ds->mark_no); return ds->mark_no;}
    int s = 0, k = 0, mn = 0, mx = 0;
    for (int i = ds->hist_n - 1; i >= 0 && i >= ds->hist_n - 20; i--) { /* останні 10 с */
        int v = ds->hist[i];
        if (v <= -128) continue;
        if (!k || v < mn) mn = v;
        if (!k || v > mx) mx = v;
        s += v; k++;
    }
    int no = ++ds->mark_no;
    if (!k) { /* пристрій зараз мовчить — точку заповнить перший його кадр */
        ds->mark_wait = true; ds->mark_us = esp_timer_get_time(); ds->dirty = true;
        snprintf(note, (size_t)n, T(S_DV_MARK_WAIT), no);
        return no;
    }
    int avg = (int)lroundf((float)s / k);
    mark_store(avg, mn, mx);
    snprintf(note, (size_t)n, T(S_DV_MARKED), no, avg, wt_quality(avg));
    return no;
}
void devsig_clear(void) {
    if (!ds) return;
    portENTER_CRITICAL(&lock);
    ds->ndv = 0; ds->nap = 0; ds->total = 0;
    portEXIT_CRITICAL(&lock);
    ds->nord = 0; ds->sug = -1; ds->scroll = 0; ds->dirty = true;
}
bool devsig_tone(bool on) {
    if (!ds) return false;
    if (on && !ds->tone) {if (!cp_audio_start()) return false; ds->tone = true; ds->clicked = ds->t_frames;}
    else if (!on && ds->tone) {ds->tone = false; ds->beep_off_us = 0; cp_audio_tone(0, 0); cp_audio_stop();}
    return true;
}
bool devsig_tone_on(void) { return ds && ds->tone; }
int devsig_debug(char *out, int n) {
    if (!ds) return snprintf(out, (size_t)n, "DEV off\n");
    int64_t now = esp_timer_get_time();
    int p = snprintf(out, (size_t)n, "DEV on=%d ch=%u n=%d ap=%d frames=%lu sug=%d trk=%d home=%u shown=%d lost=%d/%u marks=%d%s:", ds->on, ds->chan, ds->nord,
                     ds->nap, (unsigned long)ds->total, ds->sug, ds->tracking, ds->tracking ? home_chan() : 0, ds->shown_ok ? ds->shown : 0, ds->lost,
                     ds->lost_n, ds->nmarks, ds->mark_wait ? "+w" : "");
    for (int r = 0; r < ds->nord && p < n - 48; r++) {
        const dv_t *d = &ds->dv[ds->ord[r]];
        int v = vendor(d->mac);
        p += snprintf(out + p, (size_t)(n - p), " %02X%02X%02X/%s/%d/c%u/f%lu/%c%c", d->mac[3], d->mac[4], d->mac[5], v >= 0 ? oui_names[v] : "?",
                      (int)lroundf(d->avg), (unsigned)d->chan, (unsigned long)d->frames, d->flags & DF_DATA ? 'D' : d->flags & DF_PROBE ? 'P' : 'M',
                      d->flags & DF_RANDOM ? 'r' : now - d->last_us < 15000000 ? '+' : '-');
    }
    p += snprintf(out + p, (size_t)(n - p), "\n");
    return p;
}

/* Перелік і стеження для пульта на комп'ютері (DEVL?, 01.12): прилад слухає сам, пульт малює своє. Рядки:
 *   DEVL on=… ch=… n=… ap=… frames=… sug=… trk=… tone=…
 *   ST\t<що слухаємо>  ·  SUG номер\t<назва>\t<рядок картки «Поруч»>
 *   R номер mac рівень канал кадрів свіжий випадкова розумний кадрів_за_хв\t<назва>\t<другий рядок>\t<коли чули>
 *   TRK номер рівень є_рівень наживо загубили найкраще канал кадрів_за_хв\t<назва>\t<канал і мережа>\t<висновок>
 *   H v,v,…  (графік стеження: середнє за кожні 0,5 с, −128 — не чути)  ·  M номер середнє мін макс кадрів_за_хв
 *   END кількість
 * Номер — у таблиці пристроїв (сталий до «Почати заново»); рядки R — у порядку екрана приладу. */
int devsig_find(const uint8_t *mac) {
    if (!ds) return -1;
    for (int i = 0; i < ds->ndv; i++) if (!memcmp(ds->dv[i].mac, mac, 6)) return i;
    return -1;
}
int devsig_dump(bool (*emit)(const char *)) {
    char s[256], nm[48], r2[128], ag[24];
    if (!ds) return emit("DEVL off\nEND 0\n") ? 0 : -1;
    int64_t now = esp_timer_get_time();
    int vis = 0;
    for (int i = 0; i < ds->nord; i++) if (!(ds->dv[ds->ord[i]].flags & DF_RANDOM)) vis++;
    snprintf(s, sizeof(s), "DEVL on=%d ch=%u n=%d ap=%d frames=%lu sug=%d trk=%d tone=%d\n", ds->on, ds->chan, ds->nord, ds->nap,
             (unsigned long)ds->total, ds->sug, ds->tracking, ds->tone);
    if (!emit(s)) return -1;
    snprintf(r2, sizeof(r2), T(S_DV_STATUS), ds->chan, vis, ds->nap);
    snprintf(s, sizeof(s), "ST\t%s\n", ds->on ? r2 : T(S_DV_NOLISTEN));
    if (!emit(s)) return -1;
    if (ds->sug >= 0 && ds->sug < ds->ndv) {
        const dv_t *g = &ds->dv[ds->sug];
        const char *net = net_of(g);
        name_of(g, nm, sizeof(nm));
        snprintf(r2, sizeof(r2), T(S_DV_NEAR2), (int)lroundf(g->avg), (unsigned)g->chan, net[0] ? " · " : "", net);
        snprintf(s, sizeof(s), "SUG %d\t%s\t%s\n", ds->sug, nm, r2);
        if (!emit(s)) return -1;
    }
    for (int r = 0; r < ds->nord; r++) {
        int i = ds->ord[r];
        const dv_t *d = &ds->dv[i];
        name_of(d, nm, sizeof(nm));
        row2_text(d, now, r2, sizeof(r2));
        ago(now - d->last_us, ag, sizeof(ag));
        snprintf(s, sizeof(s), "R %d %02x:%02x:%02x:%02x:%02x:%02x %d %u %lu %d %d %d %u\t%s\t%s\t%s\n", i, d->mac[0], d->mac[1], d->mac[2], d->mac[3],
                 d->mac[4], d->mac[5], (int)lroundf(d->avg), (unsigned)d->chan, (unsigned long)d->frames, now - d->last_us < 5000000 ? 1 : 0,
                 d->flags & DF_RANDOM ? 1 : 0, smart_vendor(d) ? 1 : 0, fpm_of(d, now), nm, r2, ag);
        if (!emit(s)) return -1;
    }
    if (ds->tracking) {
        int i = devsig_find(ds->tmac);
        const dv_t *d = i >= 0 ? &ds->dv[i] : NULL;
        int64_t last = ds->t_last_us;
        bool live = last && now - last < 2000000;
        int rr = ds->shown;
        str_id_t v = rr >= -67 ? S_DV_V_OK : rr >= -78 ? S_DV_V_FAIR : rr >= -85 ? S_DV_V_EDGE : S_DV_V_OUT;
        const char *net = d ? net_of(d) : "";
        if (d) name_of(d, nm, sizeof(nm)); else snprintf(nm, sizeof(nm), "%02X:%02X:%02X", ds->tmac[3], ds->tmac[4], ds->tmac[5]);
        snprintf(r2, sizeof(r2), T(S_DV_TRK_TOP), (unsigned)(ds->t_chan ? ds->t_chan : d ? d->chan : 0), net[0] ? " · " : "", net);
        snprintf(s, sizeof(s), "TRK %d %d %d %d %d %d %u %u\t%s\t%s\t%s\n", i, rr, ds->shown_ok ? 1 : 0, live ? 1 : 0, ds->lost ? 1 : 0,
                 ds->tany ? ds->tbest : -128, (unsigned)ds->t_chan, d ? fpm_of(d, now) : 0u, nm, r2, ds->shown_ok ? T(v) : T(S_DV_WAIT));
        if (!emit(s)) return -1;
        int p = snprintf(s, sizeof(s), "H");
        for (int k = 0; k < ds->hist_n; k++) {
            if (p > (int)sizeof(s) - 8) {s[p++] = '\n'; s[p] = 0; if (!emit(s)) return -1; p = snprintf(s, sizeof(s), "H+");}
            p += snprintf(s + p, sizeof(s) - (size_t)p, k ? ",%d" : " %d", ds->hist[k]);
        }
        snprintf(s + p, sizeof(s) - (size_t)p, "\n");
        if (!emit(s)) return -1;
        int done = ds->mark_no - (ds->mark_wait ? 1 : 0);
        for (int k = 0; k < ds->nmarks; k++) {
            snprintf(s, sizeof(s), "M %d %d %d %d %u\n", done - ds->nmarks + k + 1, ds->marks[k].avg, ds->marks[k].mn, ds->marks[k].mx, (unsigned)ds->marks[k].fpm);
            if (!emit(s)) return -1;
        }
    }
    snprintf(s, sizeof(s), "END %d\n", ds->nord);
    return emit(s) ? ds->nord : -1;
}
