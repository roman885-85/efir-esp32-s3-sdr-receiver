/* Сторінка «Декодер» — чотири режими (вибір — «Режим», зберігається в NVS "dec"; типово «Bluetooth — швидко»):
 *  0 BLE у знімках («економно») — знімок 16380 відліків при 16 MS/s, гетеродин на 1 МГц нижче каналу, ble.c; ~2 % часу в ефірі;
 *  1 BLE безперервно («швидко») — ядро 1 слухає канал без пауз (blec.c: кільце → FIR ×8 → sink), прогони по RUN_MS, між ними
 *    малювання й дотики; АПЧ за медіаною зсувів прийнятих пакетів («Ще…» → АПЧ);
 *  2 802.15.4 / Zigbee («розумний дім») — знімок 2,3 мс (snap.c) на каналі 11–26, кадри zig.c (тип, PAN, адреси, FCS);
 *  3 LoRa 2,4 ГГц — детектор чірпів lora24.c у вікнах ±8 МГц навколо 2401/2421/2441/2461/2481.
 * Канали/вікна — «усі по черзі» або один вибраний («Канал»). Відображення простими словами (переробка 19.10 за зауваженням
 * користувача «Декодер незрозумілий»): рядок у два рядки — що це і подробиці; дотик — картка з підписаними полями; прокрутка.
 * Рушії (ble/blec/zig/lora24/snap) не змінювались — лише як їх результати показано. Буфери — у PSRAM; поки палець на екрані,
 * крок рушія пропускається (прокрутка плавна, дотик влучає в намальоване). Під час пошуку мереж Wi-Fi радіо зайняте — крок
 * пропускається. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "decode.h"
#include "ble.h"
#include "blec.h"
#include "zig.h"
#include "lora24.h"
#include "snap.h"
#include "nrf.h"
#include "sdcard.h"
#include "es3c28p.h"
#include "lang.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "nvs.h"

#define N 16380
#define MAX_DEV 20
#define MAX_ROWS 12
#define PLOT_W 320
#define PLOT_Y 20
#define PLOT_H 166 /* до y185: рядок підказки 186–199 лишається видимим */
#define LIST_Y 18  /* список під рядком стану (відносно поля вмісту) */
#define ROWH 36    /* рядок: що це + подробиці */
#define FRAMES_PER_CHAN 20
#define RUNS_PER_CHAN 8          /* безперервно: прогонів по RUN_MS на канал (2 с) */
#define RUN_MS 250
#define ZIG_SNAPS_PER_CHAN 30    /* авто-перебір каналів 802.15.4: ~3 с на канал */
#define LORA_SNAPS_PER_WIN 20    /* авто-перебір вікон LoRa */

enum { MODE_SNAP, MODE_CONT, MODE_ZIG, MODE_LORA, MODE_REMOTE, MODES };

typedef struct {
    uint8_t addr[6], txadd, pdu_type, len;
    char name[24];
    uint16_t company;
    float level_db;
    uint32_t count;
    int64_t last_us;
    uint8_t chan;
} dev_t;
typedef struct { uint8_t chan, type, dst_mode, src_mode, len, seq; bool fcs_ok, trunc; uint16_t pan; uint64_t dst, src; } zrow_t;
typedef struct { float f_mhz, bw_khz, snr, dur_ms; int sf; } lrow_t;
typedef struct { float mhz; int64_t us; uint8_t n; } ucand_t; /* «невідомий передавач»: кандидат, поки його не почули вдруге */
#define UCAND 6
#define RC_DWELL 6               /* знімків на каналі, де щойно знайшли пульт */
typedef struct { int scroll; bool ble_auto, lora_auto; unsigned lora_frames; uint32_t tcap, tdec, ttune; uint8_t rc_phase, rc_par, rc_found, rc_dwell;
                 nrf_survey_t sv; ucand_t uc[UCAND]; nrf_hint_t hints[8]; } dst_t;
/* t* — найдовші частини кроку «пультів», мкс (UP?); rc_par — парні/непарні канали свіпу; rc_dwell — скільки ще знімків лишатись на
 * каналі, де щойно знайшли пульт; hints — пам'ять формату пакета за адресою для nrf.c (ShockBurst / Enhanced ShockBurst) */

static int16_t *bi, *bq;
static void *scratch;
static dev_t *devs;              /* MAX_DEV, у PSRAM; порядок сталий (дотик влучає в той рядок, що намальовано) */
static zrow_t *zrows;            /* MAX_ROWS кадрів 802.15.4, найновіший — [0], у PSRAM */
static lrow_t *lrows;            /* MAX_ROWS сигналів LoRa, найновіший — [0], у PSRAM */
typedef struct { uint8_t kind, rate, aw, plen; uint16_t mhz; uint8_t addr[5], pay[NRF_MAX_PAYLOAD]; uint16_t count; int8_t level; int64_t last_us;
                 uint16_t khz, burst_us, dev_khz; uint8_t duty;
                 uint8_t esb, pid, noack, sure; uint16_t acks, codes, recent[8]; uint8_t rpos; uint16_t chs[4]; uint8_t nch; } nrow_t;
/* khz…duty — для невідомого передавача (kind NRF_KIND_UNKNOWN). Рядок — пульт (адреса), не окремий код (01.12: пульт шле
 * безперервно, і дані змінюються — рядки по коду забили б список одним пультом): pay — останній код, codes — скільки різних,
 * recent — відбитки останніх кодів (новий — у RC.CSV), acks — порожні пакети Enhanced ShockBurst (підтвердження приймача),
 * esb/pid/noack — формат і поле керування, sure — формат підтверджено однозначним пакетом, chs — частоти, де чули (пульт може
 * перемикати канали; частота — за несучою пакета, тож пакет, розібраний із сусіднього каналу, не дає «іншої» частоти). */
/* mhz — частота, де почули (свіп іде в МГц, 1840–2720); канал nRF24 = mhz − 2400 лише в 2400–2525. Раніше тут був uint8_t
 * «chan» — 2402 обрізалось до 98, і на екрані виходило «2498 МГц» (до 01.12 живого пульта поруч не було — не помітили). */
static nrow_t *nrfs;             /* MAX_ROWS пультів 2,4 ГГц (унікальний код — рядок), у PSRAM */
static float nrow_mhz(const nrow_t *d) { return d->kind == NRF_KIND_UNKNOWN ? (float)d->mhz + d->khz / 1000.0f : (float)d->mhz; }
static bool ble_adv_mhz(float f) { return fabsf(f - 2402.0f) < 0.45f || fabsf(f - 2426.0f) < 0.45f || fabsf(f - 2480.0f) < 0.45f; }
static int nnrf, nrf_ch;         /* скільки пультів знайдено й яку частоту (МГц) скануємо зараз */
static bool demo_fill;           /* DECDEMO: зразкові рядки не писати на картку */
#define RC_FULL_LO 1840          /* межі придатного діапазону приладу (як у клавіатурі частоти / панорамі pano.h) */
#define RC_FULL_HI 2720
static int nrf_lo = 2400, nrf_hi = 2483; /* межі свіпу; типово лише 2,4 ГГц, вручну можна розширити до RC_FULL_* */
static dst_t *ds;                /* стан сторінки, у PSRAM */
static int ndev, nrows;
static int mode = MODE_CONT, chan_idx, lora_idx;   /* chan_idx: 0..2 → 37/38/39 */
static unsigned zig_chan = 11;
static bool zig_auto = true, cont_ok, nomem;
static unsigned frames_on_chan, snapshots, packets, aa_matches, lost;
static uint64_t pairs_total, pairs_lost; /* безперервно: скільки пар кільця ядро 1 обробило / не встигло */
static uint32_t last_ms;         /* тривалість останнього декодування знімка */
static int last_status;
static bool paused, dirty = true;
static const unsigned chan_mhz[3] = {2402, 2426, 2480};
static const uint8_t chan_num[3] = {37, 38, 39};
static const unsigned lora_centres[5] = {2401, 2421, 2441, 2461, 2481};
/* Виробники за кодом із реклами (AD 0xFF) — за переліком Bluetooth SIG «Company Identifiers» (звірено 19.10.2026). */
static const struct { uint16_t id; const char *name; } makers[] = {
    {0x004C, "Apple"}, {0x0006, "Microsoft"}, {0x0075, "Samsung"}, {0x00E0, "Google"}, {0x0087, "Garmin"}, {0x0059, "Nordic"},
    {0x02E5, "Espressif"}, {0x0157, "Amazfit"}, {0x038F, "Xiaomi"}, {0x0499, "Ruuvi"}, {0x0171, "Amazon"}, {0x000D, "TI"},
    {0x0030, "ST"}, {0x012D, "Sony"}, {0x0002, "Intel"}, {0x000F, "Broadcom"}, {0x0131, "Cypress"}, {0x00C4, "LG"},
    {0x027D, "Huawei"}, {0x0001, "Nokia"}, {0x009E, "Bose"}, {0x0057, "Harman"}, {0x000A, "Qualcomm"}, {0x001D, "Qualcomm"},
    {0x0969, "SwitchBot"}, {0x08AA, "DJI"},
};
static const char *maker(uint16_t id) {
    if (!id) return NULL;
    for (unsigned i = 0; i < sizeof(makers) / sizeof(makers[0]); i++) if (makers[i].id == id) return makers[i].name;
    return NULL;
}

unsigned decode_page_chan_mhz(void) {
    return mode == MODE_ZIG ? zig_chan_mhz(zig_chan) : mode == MODE_LORA ? lora_centres[lora_idx] : chan_mhz[chan_idx];
}
const char *decode_page_mode_name(void) { return mode < MODE_REMOTE ? T((str_id_t)(S_DMN_SNAP + mode)) : T(S_DMN_REMOTE); }
const char *decode_page_mode_short(void) { return mode < MODE_REMOTE ? T((str_id_t)(S_DMS_SNAP + mode)) : T(S_DMS_REMOTE); }
int decode_page_mode(void) { return mode; }
bool decode_page_paused(void) { return paused; }
bool decode_page_afc_on(void) { return blec_afc_on(); }
int decode_page_offset_khz(void) { return blec_offset_khz(); }

static void mode_leave(void) { if (mode == MODE_CONT) {blec_end(); cont_ok = false;} }
static void mode_enter(void) {
    frames_on_chan = 0; last_status = 0; dirty = true;
    if (mode == MODE_SNAP) {sdr_local_set_bandwidth(0); sdr_local_tune(chan_mhz[chan_idx] - 1);} /* сигнал на +1 МГц від гетеродина */
    else if (mode == MODE_CONT) {cont_ok = blec_begin(); if (cont_ok) blec_tune((unsigned)chan_idx);}
    else if (mode == MODE_REMOTE) {sdr_local_set_bandwidth(0); nrf_ch = nrf_lo; sdr_local_tune(nrf_ch - 1); if (ds) {ds->rc_phase = 0; ds->rc_par = 0; ds->rc_dwell = 0;}}
    /* 802.15.4 і LoRa строять гетеродин самі на кожен знімок (snap.c) */
}
static void reset_lists(void) {
    ndev = 0; nrows = 0; nnrf = 0; packets = snapshots = aa_matches = lost = 0; pairs_total = pairs_lost = 0; last_status = 0; nomem = false;
    if (ds) ds->scroll = 0;
}

void decode_page_load(void) { /* під час старту: режим, вибраний минулого разу */
    nvs_handle_t h; uint8_t m = MODE_CONT;
    if (nvs_open("es3c28p", NVS_READONLY, &h) == ESP_OK) {if (nvs_get_u8(h, "dec", &m) != ESP_OK || m >= MODES) m = MODE_CONT; nvs_close(h);}
    mode = m;
}
static void save_mode(void) {
    nvs_handle_t h;
    if (nvs_open("es3c28p", NVS_READWRITE, &h) == ESP_OK) {nvs_set_u8(h, "dec", (uint8_t)mode); nvs_commit(h); nvs_close(h);}
}

void decode_page_enter(void) {
    if (!bi) {
        bi = heap_caps_malloc(N * sizeof(int16_t), MALLOC_CAP_SPIRAM);
        bq = heap_caps_malloc(N * sizeof(int16_t), MALLOC_CAP_SPIRAM);
        {unsigned sb = ble_scratch_bytes(N), sn = nrf_scratch_bytes(N); scratch = heap_caps_malloc(sb > sn ? sb : sn, MALLOC_CAP_SPIRAM);} /* спільний для BLE і пультів */
        devs = heap_caps_calloc(MAX_DEV, sizeof(dev_t), MALLOC_CAP_SPIRAM);
        zrows = heap_caps_calloc(MAX_ROWS, sizeof(zrow_t), MALLOC_CAP_SPIRAM);
        lrows = heap_caps_calloc(MAX_ROWS, sizeof(lrow_t), MALLOC_CAP_SPIRAM);
        ds = heap_caps_calloc(1, sizeof(dst_t), MALLOC_CAP_SPIRAM);
        nrfs = heap_caps_calloc(MAX_ROWS, sizeof(nrow_t), MALLOC_CAP_SPIRAM);
        if (ds) {ds->ble_auto = true; ds->lora_auto = true; nrf_set_hints(ds->hints, 8);}
    }
    if (ds) ds->scroll = 0;
    mode_enter();
}
void decode_page_leave(void) { mode_leave(); }
void decode_page_redraw(void) { dirty = true; }

/* Вибір режиму зі списку (зберігається): той самий порядок виходу й входу рушіїв, що й раніше. */
void decode_page_set_mode(int m) {
    if (m < 0 || m >= MODES) return;
    if (m != mode) {mode_leave(); mode = m; reset_lists(); mode_enter();}
    save_mode();
    dirty = true;
}
int decode_page_chan_count(void) { return mode == MODE_REMOTE ? 1 : mode == MODE_ZIG ? 16 : mode == MODE_LORA ? 5 : 3; }
void decode_page_chan_label(int i, char *buf, int n) {
    if (mode == MODE_REMOTE) snprintf(buf, n, T(S_RC_BANDSEL), (unsigned)nrf_lo, (unsigned)nrf_hi);
    else if (mode == MODE_ZIG) snprintf(buf, n, T(S_DEC_CH_FMT), 11u + (unsigned)i, (unsigned)zig_chan_mhz(11 + i));
    else if (mode == MODE_LORA) snprintf(buf, n, T(S_DEC_WIN_FMT), lora_centres[i]);
    else snprintf(buf, n, T(S_DEC_CH_FMT), (unsigned)chan_num[i], chan_mhz[i]);
}
int decode_page_chan_sel(void) { /* −1 — усі по черзі */
    if (!ds) return -1;
    if (mode == MODE_REMOTE) return (nrf_lo == RC_FULL_LO && nrf_hi == RC_FULL_HI) ? -1 : (nrf_lo == 2400 && nrf_hi == 2483) ? 0 : -1;
    if (mode == MODE_ZIG) return zig_auto ? -1 : (int)zig_chan - 11;
    if (mode == MODE_LORA) return ds->lora_auto ? -1 : lora_idx;
    return ds->ble_auto ? -1 : chan_idx;
}
static void sweep_apply(void) { if (!ds) return; nrf_ch = nrf_lo; sdr_local_tune((unsigned)(nrf_ch - 1)); nnrf = 0; ds->rc_phase = 0; ds->rc_par = 0; ds->rc_dwell = 0; dirty = true; }
void decode_page_set_chan(int i) {
    if (!ds || i >= decode_page_chan_count()) return;
    if (mode == MODE_REMOTE) { /* пресети діапазону: −1 — увесь діапазон приладу, 0 — лише 2,4 ГГц */
        if (i < 0) {nrf_lo = RC_FULL_LO; nrf_hi = RC_FULL_HI;} else {nrf_lo = 2400; nrf_hi = 2483;}
        sweep_apply(); return;
    }
    if (mode == MODE_ZIG) {zig_auto = i < 0; if (i >= 0) zig_chan = 11u + (unsigned)i; frames_on_chan = 0;}
    else if (mode == MODE_LORA) {ds->lora_auto = i < 0; if (i >= 0) lora_idx = i; ds->lora_frames = 0;}
    else {
        ds->ble_auto = i < 0;
        if (i >= 0) {
            chan_idx = i; frames_on_chan = 0;
            if (mode == MODE_CONT) {if (cont_ok) blec_tune((unsigned)chan_idx);} else sdr_local_tune(chan_mhz[chan_idx] - 1);
        }
    }
    dirty = true;
}
/* Ручний вибір меж свіпу (клавіатура частоти): межі в придатному діапазоні приладу, lo < hi. */
void decode_page_set_sweep_lo(int mhz) { if (mhz < RC_FULL_LO) mhz = RC_FULL_LO; if (mhz > RC_FULL_HI - 2) mhz = RC_FULL_HI - 2; nrf_lo = mhz; if (nrf_hi < nrf_lo + 2) nrf_hi = nrf_lo + 2; sweep_apply(); }
void decode_page_set_sweep_hi(int mhz) { if (mhz > RC_FULL_HI) mhz = RC_FULL_HI; if (mhz < RC_FULL_LO + 2) mhz = RC_FULL_LO + 2; nrf_hi = mhz; if (nrf_lo > nrf_hi - 2) nrf_lo = nrf_hi - 2; sweep_apply(); }
int decode_page_sweep_lo(void) { return nrf_lo; }
int decode_page_sweep_hi(void) { return nrf_hi; }

void decode_page_key(int k) { /* клавіші хоста й кнопок: 'M'/'c' — по колу (для перевірок), на екрані — списки вибору в ui.c */
    switch (k) {
    case 'M': decode_page_set_mode((mode + 1) % MODES); break;
    case 'c':
        if (mode == MODE_ZIG) decode_page_set_chan(zig_chan >= 26 ? 0 : (int)zig_chan - 11 + 1);
        else if (mode == MODE_LORA) decode_page_set_chan((lora_idx + 1) % 5);
        else decode_page_set_chan((chan_idx + 1) % 3);
        break;
    case 'x': reset_lists(); dirty = true; break;
    case ' ': paused = !paused; dirty = true; break;
    case 'F': blec_afc(!blec_afc_on()); if (!blec_afc_on()) blec_set_offset(0); dirty = true; break;
    }
}

static void remember(const ble_adv_t *a) {
    int i;
    for (i = 0; i < ndev; i++) if (!memcmp(devs[i].addr, a->addr, 6)) break;
    if (i == ndev) {
        if (ndev == MAX_DEV) { /* витіснити найстаріший — на його ж місці, порядок решти не змінюється */
            int old = 0;
            for (int j = 1; j < ndev; j++) if (devs[j].last_us < devs[old].last_us) old = j;
            i = old;
        } else ndev++;
        memset(&devs[i], 0, sizeof(devs[i]));
        memcpy(devs[i].addr, a->addr, 6);
    }
    dev_t *d = &devs[i];
    d->txadd = a->txadd; d->pdu_type = a->pdu_type; d->len = a->len; if (a->company) d->company = a->company;
    if (a->name[0]) snprintf(d->name, sizeof(d->name), "%s", a->name);
    d->level_db = a->level_db; d->count++; d->last_us = esp_timer_get_time(); d->chan = chan_num[chan_idx];
    dirty = true;
}
static void push_zig(const zig_frame_t *f) {
    if (nrows < MAX_ROWS) nrows++;
    memmove(zrows + 1, zrows, (size_t)(nrows - 1) * sizeof(zrow_t));
    zrows[0] = (zrow_t){(uint8_t)zig_chan, f->frame_type, f->dst_mode, f->src_mode, f->len, f->seq, f->fcs_ok, f->truncated, f->dst_pan, f->dst, f->src};
    dirty = true;
}
static void push_lora(const lora24_det_t *d) {
    if (nrows < MAX_ROWS) nrows++;
    memmove(lrows + 1, lrows, (size_t)(nrows - 1) * sizeof(lrow_t));
    float bw = d->bw_mhz > 0 ? d->bw_mhz : d->f_hi_mhz - d->f_lo_mhz;
    lrows[0] = (lrow_t){lora_centres[lora_idx] + (d->f_lo_mhz + d->f_hi_mhz) / 2, bw * 1000, d->snr_db, d->slices * 8 / 1000.0f, d->sf};
    dirty = true;
}

static void push_nrf(unsigned mhz, const nrf_pkt_t *pk);
/* Службова перевірка екрана (команда порту DECDEMO): зразкові рядки поточного режиму — коли поруч немає жодного пристрою.
 * Ідуть тим самим шляхом, що й справжні (remember/push_*), тож перевіряються рядки, картки й прокрутка. */
int decode_page_demo(void) {
    if (!devs || !zrows || !lrows || !nrfs) return 0;
    int n = 0;
    if (mode == MODE_REMOTE) { /* частоти — і в каналах nRF24, і поза ними (свіп тепер 1840–2720) */
        static const struct { uint16_t mhz; uint8_t kind, rate, aw, plen; int8_t db; } r[] = {
            {2402, NRF_KIND_NRF24, NRF_RATE_1M, 5, 8, -31}, {2441, NRF_KIND_XN297, NRF_RATE_1M, 4, 10, -38},
            {2476, NRF_KIND_NRF24, NRF_RATE_2M, 5, 6, -45}, {2510, NRF_KIND_NRF24, NRF_RATE_250K, 3, 4, -52},
            {1890, NRF_KIND_XN297, NRF_RATE_1M, 4, 12, -40},
        };
        demo_fill = true;
        for (unsigned i = 0; i < sizeof(r) / sizeof(r[0]); i++) {
            nrf_pkt_t p;
            memset(&p, 0, sizeof(p));
            p.kind = r[i].kind; p.rate = r[i].rate; p.aw = r[i].aw; p.plen = r[i].plen; p.crc_ok = true; p.level_db = r[i].db;
            for (int k = 0; k < 5; k++) p.addr[k] = (uint8_t)(0xE7 - 0x11 * k + i);
            for (int k = 0; k < r[i].plen; k++) p.pay[k] = (uint8_t)(0x10 * i + k);
            for (unsigned c = 0; c < 1 + i * 2; c++) push_nrf(r[i].mhz, &p);
            n++;
        }
        demo_fill = false;
    } else if (mode == MODE_SNAP || mode == MODE_CONT) {
        static const struct { const char *name; uint16_t co; uint8_t txadd, pdu; int8_t db; } s[] = {
            {"", 0x004C, 1, 0, -22}, {"Galaxy Buds2 Pro", 0x0075, 0, 0, -30}, {"", 0x004C, 1, 2, -35}, {"Mi Smart Band 7", 0x038F, 1, 0, -41},
            {"", 0x0006, 0, 2, -38}, {"", 0, 1, 6, -45}, {"Forerunner 255", 0x0087, 0, 0, -33}, {"", 0x00E0, 1, 2, -48},
            {"ESP32-S3 датчик", 0x02E5, 0, 0, -27}, {"", 0, 1, 4, -50}, {"JBL Flip 6", 0x0057, 0, 0, -36}, {"", 0x0969, 1, 0, -44},
            {"", 0, 1, 7, -52}, {"Ruuvi 3A1F", 0x0499, 0, 2, -40},
        };
        for (unsigned i = 0; i < sizeof(s) / sizeof(s[0]); i++) {
            ble_adv_t a;
            memset(&a, 0, sizeof(a));
            a.pdu_type = s[i].pdu; a.txadd = s[i].txadd; a.len = 20; a.company = s[i].co; a.flags = -1; a.level_db = s[i].db;
            const uint8_t ad[6] = {(uint8_t)(0xA0 + i), 0x5C, 0x3E, 0x71, 0x2B, (uint8_t)(0xC0 | i)};
            memcpy(a.addr, ad, 6);
            snprintf(a.name, sizeof(a.name), "%s", s[i].name);
            for (unsigned r = 0; r < 1 + i % 4 * 3; r++) {remember(&a); packets++;}
            n++;
        }
    } else if (mode == MODE_ZIG) {
        static const struct { uint8_t type, dm, sm, len; bool ok, cut; uint16_t pan; uint64_t dst, src; } z[] = {
            {1, 2, 2, 45, true, false, 0x1A62, 0x4F21, 0x0000}, {2, 0, 0, 5, true, false, 0, 0, 0},
            {0, 0, 2, 26, true, false, 0x1A62, 0, 0x0000}, {3, 2, 3, 18, true, false, 0x1A62, 0x0000, 0x00124B0012345678ull},
            {1, 2, 2, 52, false, false, 0x1A62, 0xFFFF, 0x4F21}, {1, 2, 2, 98, true, true, 0x1A62, 0x0000, 0x7C03},
        };
        for (unsigned i = 0; i < sizeof(z) / sizeof(z[0]); i++) {
            zig_frame_t f;
            memset(&f, 0, sizeof(f));
            f.frame_type = z[i].type; f.dst_mode = z[i].dm; f.src_mode = z[i].sm; f.len = z[i].len; f.fcs_ok = z[i].ok; f.truncated = z[i].cut;
            f.dst_pan = z[i].pan; f.dst = z[i].dst; f.src = z[i].src; f.seq = (uint8_t)(40 + i);
            push_zig(&f); packets++; n++;
        }
    } else {
        static const struct { float lo, hi, bw; int sf; unsigned slices; float snr; } l[] = {
            {1.6f, 2.4f, 0.8125f, 7, 380, 14}, {-5.3f, -4.9f, 0.406f, 9, 1500, 9}, {5.5f, 7.1f, 1.625f, 6, 150, 18}, {-0.1f, 0.1f, 0.203f, 0, 900, 6},
        };
        for (unsigned i = 0; i < sizeof(l) / sizeof(l[0]); i++) {
            lora24_det_t d;
            memset(&d, 0, sizeof(d));
            d.f_lo_mhz = l[i].lo; d.f_hi_mhz = l[i].hi; d.bw_mhz = l[i].bw; d.sf = l[i].sf; d.slices = l[i].slices; d.snr_db = l[i].snr;
            push_lora(&d); packets++; n++;
        }
    }
    dirty = true;
    return n;
}

/* ---------- тексти рядків і карток ---------- */
/* обрізати рядок до maxc символів (моноширинний шрифт) з «…», не розриваючи символ UTF-8 */
static void fitc(char *s, int cap, int maxc) {
    int n = 0; char *p = s;
    while (*p) {unsigned char c = (unsigned char)*p; int l = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1; if (++n > maxc - 1 && p[l]) {if (p - s + 4 <= cap) memcpy(p, "…", 4); return;} p += l;}
}
static const char *dev_title(const dev_t *d, char *buf, int n) {
    const char *m = maker(d->company);
    if (d->name[0]) snprintf(buf, n, "%s", d->name);
    else if (m) snprintf(buf, n, T(S_BLE_MAKER), m);
    else snprintf(buf, n, "%s", T(S_BLE_UNKNOWN));
    return buf;
}
static str_id_t pdu_plain(unsigned t) {
    switch (t) {
    case 0: case 1: return S_PDU_CONN;     /* ADV_IND, ADV_DIRECT_IND */
    case 2: case 6: return S_PDU_ADV;      /* ADV_NONCONN_IND, ADV_SCAN_IND */
    case 3: return S_PDU_REQ;              /* SCAN_REQ */
    case 4: return S_PDU_SCAN;             /* SCAN_RSP */
    case 5: return S_PDU_CONNREQ;          /* CONNECT_IND */
    case 7: return S_PDU_EXT;              /* ADV_EXT_IND */
    default: return S_PDU_OTHER;
    }
}
static str_id_t strength(float db) { return db >= -25 ? S_SIG_STRONG : db >= -40 ? S_SIG_MID : S_SIG_WEAK; } /* дБFS — відносно */
static const char *ago(int64_t us, char *buf, int n) {
    int s = (int)((esp_timer_get_time() - us) / 1000000);
    if (s < 3) snprintf(buf, n, "%s", T(S_AGO_NOW));
    else if (s < 60) snprintf(buf, n, T(S_AGO_S), s);
    else snprintf(buf, n, T(S_AGO_M), s / 60);
    return buf;
}
static const char *zaddr(unsigned am, uint64_t a, char *buf, int n) {
    if (am == 2 && (a & 0xFFFF) == 0xFFFF) snprintf(buf, n, "%s", T(S_ZIG_ALL)); /* розсилка всім */
    else if (am == 2) snprintf(buf, n, "%04X", (unsigned)(a & 0xFFFF));
    else if (am == 3) snprintf(buf, n, "…%08X", (unsigned)(a & 0xFFFFFFFFu));
    else snprintf(buf, n, "%s", T(S_ZIG_NONE));
    return buf;
}
static str_id_t ztype(unsigned t) { return t <= 3 ? (str_id_t)(S_ZT_BEACON + t) : S_ZT_DATA; }
static str_id_t zint(const zrow_t *z) { return z->trunc ? S_ZIG_CUT : z->fcs_ok ? S_ZIG_OK : S_ZIG_BAD; }
static int row_count(void) { return mode == MODE_REMOTE ? nnrf : mode == MODE_SNAP || mode == MODE_CONT ? ndev : nrows; }

static void status_text(char *s, int n) {
    char ch[40];
    if (mode == MODE_REMOTE) {snprintf(ch, sizeof(ch), "%u %s", (unsigned)nrf_ch, T(S_MHZ)); snprintf(s, n, T(S_DEC_ST_RC), (unsigned)nrf_lo, (unsigned)nrf_hi, ch, nnrf); return;}
    if (mode == MODE_ZIG) snprintf(ch, sizeof(ch), zig_auto ? T(S_DEC_ST_CH_AUTO) : T(S_DEC_ST_CH), zig_chan);
    else if (mode == MODE_LORA) snprintf(ch, sizeof(ch), ds->lora_auto ? T(S_DEC_ST_WIN_AUTO) : T(S_DEC_ST_WIN), lora_centres[lora_idx]);
    else snprintf(ch, sizeof(ch), ds->ble_auto ? T(S_DEC_ST_CH_AUTO) : T(S_DEC_ST_CH), (unsigned)chan_num[chan_idx]);
    if (mode == MODE_ZIG) snprintf(s, n, T(S_DEC_ST_ZIG), ch, packets);
    else if (mode == MODE_LORA) snprintf(s, n, T(S_DEC_ST_LORA), ch, packets);
    else snprintf(s, n, T(S_DEC_ST_BLE), ch, packets, ndev);
}

static str_id_t rc_rate_id(int r) { return r == NRF_RATE_2M ? S_RC_R2M : r == NRF_RATE_250K ? S_RC_R250 : S_RC_R1M; }
static void hexstr(const uint8_t *b, int n, char *o, int cap) {
    int p = 0;
    for (int i = 0; i < n && p + 3 < cap; i++) p += snprintf(o + p, cap - p, i ? " %02X" : "%02X", b[i]);
}
static void rc_row_text(const nrow_t *d, char *t1, int n1, char *l2, int n2) { /* рядок пульта: що це + подробиці */
    if (d->kind == NRF_KIND_UNKNOWN) {
        float f = nrow_mhz(d);
        snprintf(t1, n1, T(ble_adv_mhz(f) ? S_RC_BLE_ROW1 : S_RC_UNK_ROW1), (double)f);
        snprintf(l2, n2, T(S_RC_UNK_ROW2), (unsigned)d->burst_us, (unsigned)d->duty, (unsigned)d->dev_khz, (unsigned)d->count);
        return;
    }
    char ah[20]; hexstr(d->addr, d->aw, ah, sizeof(ah));
    snprintf(t1, n1, T(S_RC_ROW1), ah);
    snprintf(l2, n2, T(S_RC_ROW2), (unsigned)d->mhz, T(rc_rate_id(d->rate)), (unsigned)d->plen, (unsigned)d->count);
}
static void rc_save(const nrow_t *d) { /* повний код на картку — щоб перенести протокол */
    if (!sd_mounted() || demo_fill) return;
    int fd = sd_open_append("RC.CSV", "uptime_s;channel;mhz;rate;chip;address;code\n");
    if (fd < 0) return;
    char a[20], c[100], line[180], ch[8] = "";
    hexstr(d->addr, d->aw, a, sizeof(a)); hexstr(d->pay, d->plen, c, sizeof(c));
    if (d->mhz >= 2400 && d->mhz <= 2525) snprintf(ch, sizeof(ch), "%u", (unsigned)(d->mhz - 2400));
    snprintf(line, sizeof(line), "%lu;%s;%u;%s;%s;%s;%s\n", (unsigned long)(esp_timer_get_time() / 1000000), ch, (unsigned)d->mhz,
             d->rate == NRF_RATE_2M ? "2M" : d->rate == NRF_RATE_250K ? "250K" : "1M", d->kind == NRF_KIND_XN297 ? "XN297" : d->esb ? "nRF24-ESB" : "nRF24", a, c);
    sd_write_line(fd, line); sd_close(fd);
}
/* ---------- невідомий передавач (01.12) ----------
 * Пульт на іншому чипі (A7105, CC2500, BK…) чи спотворений завадою пакет nRF24 не розбирається, але сигнал видно на Спектрі.
 * Тоді за оглядом знімка (nrf_survey: вузький сигнал на каналі, ≥ 3 % часу, пачка ≥ 30 мкс, ≤ 450 кГц від каналу) показуємо
 * «Невідомий передавач · частота» з довжиною пачок, часткою часу й девіацією. Рядок — коли той самий сигнал почули вдруге
 * за хвилину (на рекламних каналах Bluetooth — утретє): поодинокі пакети Bluetooth чи Wi-Fi рядків не плодять. */
static void rc_save_unknown(const nrow_t *d) {
    if (!sd_mounted() || demo_fill) return;
    int fd = sd_open_append("RC.CSV", "uptime_s;channel;mhz;rate;chip;address;code\n");
    if (fd < 0) return;
    char line[160];
    snprintf(line, sizeof(line), "%lu;;%.2f;-;unknown;;burst_us=%u duty=%u%% dev_khz=%u level_db=%d\n", (unsigned long)(esp_timer_get_time() / 1000000),
             (double)nrow_mhz(d), (unsigned)d->burst_us, (unsigned)d->duty, (unsigned)d->dev_khz, (int)d->level);
    sd_write_line(fd, line); sd_close(fd);
}
static bool maybe_unknown(unsigned ch) {
    const nrf_survey_t *v = &ds->sv;
    if (!v->narrow || v->duty < 0.03f || fabsf(v->off_khz) > 450.0f || v->burst_us < 30) return false;
    float f = (float)ch + v->off_khz / 1000.0f;
    float u = f / 48.0f, w = f / 40.0f; /* власні завади плати (кварц 40 МГц, USB 48 МГц) — не передавач */
    if (fabsf(u - roundf(u)) * 48.0f < 0.3f || fabsf(w - roundf(w)) * 40.0f < 0.3f) return false;
    int64_t now = esp_timer_get_time();
    for (int i = 0; i < nnrf; i++) /* тут уже розібраний пульт (цього знімка пакет не склався — завада) — не дублювати рядком «невідомий» */
        if (nrfs[i].kind != NRF_KIND_UNKNOWN && fabsf((float)nrfs[i].mhz - f) < 0.6f && now - nrfs[i].last_us < 60000000) return true;
    int lvl = (int)lroundf(v->level_db), duty = (int)lroundf(v->duty * 100.0f), dev = (int)lroundf(v->dev_khz);
    for (int i = 0; i < nnrf; i++) { /* уже є — оновити */
        nrow_t *d = &nrfs[i];
        if (d->kind != NRF_KIND_UNKNOWN || fabsf(nrow_mhz(d) - f) > 0.35f) continue;
        if (d->count < 65535) d->count++;
        if (lvl > d->level) d->level = (int8_t)lvl;
        d->duty = (uint8_t)((d->duty * 3 + duty) / 4);
        if (v->burst_us > d->burst_us) d->burst_us = (uint16_t)(v->burst_us > 65535 ? 65535 : v->burst_us);
        d->dev_khz = (uint16_t)((d->dev_khz * 3 + dev) / 4);
        d->last_us = now; dirty = true;
        return true;
    }
    int slot = -1, oldest = 0;
    for (int i = 0; i < UCAND; i++) {
        if (ds->uc[i].n && now - ds->uc[i].us < 60000000 && fabsf(ds->uc[i].mhz - f) <= 0.35f) {slot = i; break;}
        if (ds->uc[i].us < ds->uc[oldest].us) oldest = i;
    }
    if (slot < 0) {ds->uc[oldest] = (ucand_t){f, now, 1}; return true;}
    ucand_t *c = &ds->uc[slot];
    c->n++; c->us = now;
    if (c->n < (ble_adv_mhz(f) ? 3 : 2) || nnrf >= MAX_ROWS) return true;
    c->n = 0;
    long k = lroundf(f * 1000.0f); /* кГц */
    nrow_t *d = &nrfs[nnrf++];
    memset(d, 0, sizeof(*d));
    d->kind = NRF_KIND_UNKNOWN; d->mhz = (uint16_t)(k / 1000); d->khz = (uint16_t)(k % 1000);
    d->count = 2; d->level = (int8_t)lvl; d->duty = (uint8_t)duty; d->burst_us = (uint16_t)(v->burst_us > 65535 ? 65535 : v->burst_us); d->dev_khz = (uint16_t)dev;
    d->last_us = now;
    packets++; dirty = true;
    rc_save_unknown(d);
    return true;
}

static uint16_t code_print(const nrf_pkt_t *pk) { /* відбиток коду: формат, довжина, байти */
    uint16_t h = (uint16_t)(0x9E37u ^ (pk->pcf ? 0x5A00u : 0) ^ pk->plen);
    for (int i = 0; i < pk->plen; i++) h = (uint16_t)((h << 5 | h >> 11) ^ pk->pay[i]);
    return h ? h : 1;
}
static void row_code(nrow_t *d, const nrf_pkt_t *pk) { /* останній код рядка; новий (не серед 8 останніх) — у RC.CSV */
    d->esb = pk->pcf; d->pid = pk->pid; d->noack = pk->noack; d->plen = pk->plen;
    memcpy(d->pay, pk->pay, pk->plen);
    uint16_t h = code_print(pk);
    for (int k = 0; k < 8; k++) if (d->recent[k] == h) return;
    d->recent[d->rpos++ & 7] = h;
    if (d->codes < 65535) d->codes++;
    rc_save(d);
}
static void row_chan(nrow_t *d, unsigned mhz) {
    d->mhz = (uint16_t)mhz;
    for (int k = 0; k < d->nch; k++) if (d->chs[k] == mhz) return;
    if (d->nch < 4) d->chs[d->nch++] = (uint16_t)mhz;
}
static void push_nrf(unsigned mhz, const nrf_pkt_t *pk) {
    int64_t now = esp_timer_get_time();
    if (fabsf(pk->off_khz) < 1500.0f) mhz = (unsigned)lroundf((float)mhz + pk->off_khz / 1000.0f); /* частота пульта — за несучою */
    bool ack = pk->pcf && pk->plen == 0; /* порожній пакет Enhanced ShockBurst — підтвердження приймача (та сама адреса) */
    for (int i = 0; i < nnrf; i++) { /* той самий пульт (адреса) — оновити */
        nrow_t *d = &nrfs[i];
        if (d->kind != pk->kind || d->rate != pk->rate || d->aw != pk->aw || memcmp(d->addr, pk->addr, pk->aw)) continue;
        if (d->count < 65535) d->count++;
        d->level = (int8_t)pk->level_db; row_chan(d, mhz); d->last_us = now; dirty = true;
        if (ack) {if (d->acks < 65535) d->acks++; return;}
        if (pk->amb && d->sure && d->esb != pk->pcf) return; /* неоднозначний розбір не в тому форматі, що вже відомий, — лише лічимо */
        if (!pk->amb) d->sure = 1;
        row_code(d, pk);
        return;
    }
    int slot = -1;
    for (int i = 0; i < nnrf && slot < 0; i++) /* «невідомий передавач» на цій частоті виявився цим пультом — рядок стає пультом */
        if (nrfs[i].kind == NRF_KIND_UNKNOWN && fabsf(nrow_mhz(&nrfs[i]) - (float)mhz) < 0.6f) slot = i;
    if (slot < 0) {if (nnrf >= MAX_ROWS) return; slot = nnrf++;}
    nrow_t *d = &nrfs[slot];
    memset(d, 0, sizeof(*d));
    d->kind = pk->kind; d->rate = pk->rate; d->aw = pk->aw; row_chan(d, mhz);
    memcpy(d->addr, pk->addr, 5);
    d->count = 1; d->level = (int8_t)pk->level_db; d->last_us = now; d->sure = !pk->amb;
    packets++; dirty = true;
    if (ack) {d->acks = 1; d->esb = 1; d->pid = pk->pid; return;}
    row_code(d, pk);
}
static void draw(void) {
    uint16_t *b = cp_lcd_strip();
    char s[128], t1[72], t2[24], t3[24];
    int64_t now = esp_timer_get_time();
    const int area = PLOT_H - LIST_Y, rc = row_count(), total = rc * ROWH;
    for (int y0 = 0; y0 < PLOT_H; y0 += CP_STRIP_H) {
        int h = PLOT_H - y0 < CP_STRIP_H ? PLOT_H - y0 : CP_STRIP_H;
        cp_fill(b, PLOT_W, h, cp_rgb(8, 10, 20));
        for (int r = 0; r < rc; r++) {
            int top = LIST_Y + r * ROWH - ds->scroll;
            if (top + ROWH <= LIST_Y || top >= PLOT_H || top >= y0 + h || top + ROWH <= y0) continue;
            for (int yy = 0; yy < h; yy++) if (y0 + yy == top + ROWH - 1) for (int x = 4; x < PLOT_W - 8; x++) b[yy * PLOT_W + x] = cp_rgb(34, 40, 64);
            if (mode == MODE_REMOTE) {
                const nrow_t *d = &nrfs[r];
                if (now - d->last_us < 5000000) for (int yy = 0; yy < h; yy++) for (int xx = 0; xx < 9; xx++) {
                    int dy = y0 + yy - (top + 10), dx = xx - 4;
                    if (dx * dx + dy * dy <= 16) b[yy * PLOT_W + 5 + xx] = cp_rgb(60, 255, 120);
                }
                rc_row_text(d, t1, sizeof(t1), s, sizeof(s)); fitc(t1, sizeof(t1), (PLOT_W - 20 - 8) / 8);
                cp_text(b, PLOT_W, h, 18, top + 2 - y0, t1, d->kind == NRF_KIND_UNKNOWN ? cp_rgb(255, 210, 0) : r == 0 ? cp_rgb(60, 255, 120) : cp_rgb(230, 240, 255), &f16);
                cp_text(b, PLOT_W, h, 18, top + 21 - y0, s, cp_rgb(150, 160, 190), &f12);
            } else if (mode == MODE_SNAP || mode == MODE_CONT) {
                const dev_t *d = &devs[r];
                if (now - d->last_us < 5000000) for (int yy = 0; yy < h; yy++) for (int xx = 0; xx < 9; xx++) { /* зелена крапка — чули щойно */
                    int dy = y0 + yy - (top + 10), dx = xx - 4;
                    if (dx * dx + dy * dy <= 16) b[yy * PLOT_W + 5 + xx] = cp_rgb(60, 255, 120);
                }
                str_id_t sg = strength(d->level_db);
                const char *sw = T(sg);
                dev_title(d, t1, sizeof(t1)); fitc(t1, sizeof(t1), (PLOT_W - 20 - 8 - cp_text_w(sw, &f12) - 8) / 8);
                cp_text(b, PLOT_W, h, 18, top + 2 - y0, t1, cp_rgb(230, 240, 255), &f16);
                cp_text(b, PLOT_W, h, PLOT_W - 8 - cp_text_w(sw, &f12), top + 5 - y0, sw,
                        sg == S_SIG_STRONG ? cp_rgb(60, 255, 120) : sg == S_SIG_MID ? cp_rgb(255, 210, 0) : cp_rgb(150, 160, 190), &f12);
                snprintf(s, sizeof(s), T(S_BLE_ROW2), (unsigned)d->count, ago(d->last_us, t2, sizeof(t2)), T(pdu_plain(d->pdu_type)));
                cp_text(b, PLOT_W, h, 18, top + 21 - y0, s, cp_rgb(150, 160, 190), &f12);
            } else if (mode == MODE_ZIG) {
                const zrow_t *z = &zrows[r];
                snprintf(s, sizeof(s), T(S_ZIG_ROW1), T(ztype(z->type)));
                cp_text(b, PLOT_W, h, 8, top + 2 - y0, s, r == 0 ? cp_rgb(60, 255, 120) : cp_rgb(230, 240, 255), &f16);
                snprintf(s, sizeof(s), T(S_ZIG_ROW2), (unsigned)z->chan, zaddr(z->src_mode, z->src, t2, sizeof(t2)), zaddr(z->dst_mode, z->dst, t3, sizeof(t3)), T(zint(z)));
                cp_text(b, PLOT_W, h, 8, top + 21 - y0, s, cp_rgb(150, 160, 190), &f12);
            } else {
                const lrow_t *l = &lrows[r];
                snprintf(s, sizeof(s), T(S_LORA_ROW1), l->f_mhz);
                cp_text(b, PLOT_W, h, 8, top + 2 - y0, s, r == 0 ? cp_rgb(60, 255, 120) : cp_rgb(230, 240, 255), &f16);
                if (l->sf > 0) snprintf(s, sizeof(s), T(S_LORA_ROW2), l->bw_khz, l->sf, l->dur_ms, l->snr);
                else snprintf(s, sizeof(s), T(S_LORA_ROW2N), l->bw_khz, l->dur_ms, l->snr); /* SF не визначено — без «SF0» */
                cp_text(b, PLOT_W, h, 8, top + 21 - y0, s, cp_rgb(150, 160, 190), &f12);
            }
        }
        if (!rc) { /* порожньо — що відбувається й чого чекати */
            if (nomem) snprintf(s, sizeof(s), "%s", T(S_DEC_NOMEM));
            else if (mode == MODE_CONT && last_status) snprintf(s, sizeof(s), T(S_DEC_ERRRUN), last_status);
            else if ((mode == MODE_ZIG || mode == MODE_LORA) && last_status) snprintf(s, sizeof(s), T(S_DEC_SNAPFAIL), (unsigned)last_status);
            else snprintf(s, sizeof(s), "%s", mode == MODE_REMOTE ? T(S_DEC_EMPTY_RC) : mode == MODE_ZIG ? T(S_DEC_EMPTY_ZIG2) : mode == MODE_LORA ? T(S_DEC_EMPTY_LORA2) : T(S_DEC_EMPTY_BLE));
            cp_text(b, PLOT_W, h, 8, LIST_Y + 8 - y0, s, cp_rgb(120, 130, 160), &f12);
        }
        for (int yy = 0; yy < h; yy++) { /* тло рядка стану й смуга прокрутки */
            int y = y0 + yy;
            if (y < LIST_Y) for (int x = 0; x < PLOT_W; x++) b[yy * PLOT_W + x] = cp_rgb(8, 10, 20);
            else if (total > area) {
                int th = area * area / total; if (th < 12) th = 12;
                int ty = LIST_Y + (int)((long)ds->scroll * (area - th) / (total - area));
                uint16_t c = y >= ty && y < ty + th ? cp_rgb(120, 130, 160) : cp_rgb(30, 34, 50);
                b[yy * PLOT_W + PLOT_W - 3] = c; b[yy * PLOT_W + PLOT_W - 2] = c;
            }
        }
        status_text(s, sizeof(s));
        cp_text(b, PLOT_W, h, 4, 2 - y0, s, paused ? cp_rgb(255, 210, 0) : cp_rgb(230, 240, 255), &f12);
        cp_lcd_blit(0, PLOT_Y + y0, PLOT_W, h, b);
    }
}
void decode_page_paint(void) { if (bi && ds) {dirty = false; draw();} }
void decode_page_scroll(int px) { if (ds && ds->scroll != px) {ds->scroll = px; dirty = true;} }
int decode_page_list_h(void) { return row_count() * ROWH; }
int decode_page_list_area(void) { return PLOT_H - LIST_Y; }
int decode_page_row_at(int y) {
    if (!ds || y < PLOT_Y + LIST_Y || y >= PLOT_Y + PLOT_H) return -1;
    int r = (y - PLOT_Y - LIST_Y + ds->scroll) / ROWH;
    return r >= 0 && r < row_count() ? r : -1;
}

#define AP(...) do { if (p < n - 1) {int k_ = snprintf(out + p, n - p, __VA_ARGS__); if (k_ > 0) p += k_; if (p > n - 1) p = n - 1;} } while (0)
/* Картка рядка: заголовок у title, текст із підписаними полями в out (перший абзац — заголовок жовтим). */
/* обрізаний snprintf'ом рядок не повинен закінчуватись половиною літери UTF-8 */
static void utf8_tail(char *s) {
    int n = (int)strlen(s), i = n - 1;
    if (n <= 0) return;
    while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80) i--;
    unsigned char c = (unsigned char)s[i];
    int l = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    if (i + l > n) s[i] = 0;
}
int decode_page_detail(int r, char *title, int tn, char *out, int n) {
    char a[40], b2[24], c[24], full[64];
    int p = 0;
    if (r < 0 || r >= row_count()) return 0;
    if (mode == MODE_REMOTE && nrfs[r].kind == NRF_KIND_UNKNOWN) {
        const nrow_t *d = &nrfs[r];
        float f = nrow_mhz(d);
        bool ble = ble_adv_mhz(f);
        snprintf(title, tn, T(ble ? S_RC_BLE_ROW1 : S_RC_UNK_ROW1), (double)f); utf8_tail(title);
        AP("%s\n\n%s\n\n", title, T(ble ? S_DD_WHAT_BLEADV : S_DD_WHAT_UNK));
        AP(T(S_RC_UNK_FREQ), (double)f); AP("\n");
        AP(T(S_RC_UNK_SHAPE), (unsigned)d->burst_us, (unsigned)d->duty); AP("\n");
        AP(T(S_RC_UNK_DEV), (unsigned)d->dev_khz); AP("\n");
        AP(T(S_RC_HEARD), (unsigned)d->count, ago(d->last_us, b2, sizeof(b2))); AP("\n");
        AP(T(S_RC_SIG), T(strength(d->level)), (float)d->level); AP("\n\n");
        AP("%s", T(S_RC_UNK_TIP));
        return p;
    }
    if (mode == MODE_REMOTE) {
        const nrow_t *d = &nrfs[r];
        char ah[20], code[100];
        hexstr(d->addr, d->aw, ah, sizeof(ah)); hexstr(d->pay, d->plen, code, sizeof(code));
        snprintf(title, tn, T(S_RC_ROW1), ah); utf8_tail(title);
        AP("%s\n\n%s\n\n", title, T(S_DD_WHAT_RC));
        AP(T(S_RC_BAND), (unsigned)nrf_lo, (unsigned)nrf_hi); AP("\n");
        if (d->mhz >= 2400 && d->mhz <= 2525) AP(T(S_RC_FREQ), (unsigned)(d->mhz - 2400), (unsigned)d->mhz);
        else AP(T(S_RC_FREQ_MHZ), (unsigned)d->mhz);
        AP("\n");
        AP(T(S_RC_RATE), T(rc_rate_id(d->rate))); AP("\n");
        AP(T(S_RC_KIND), d->kind == NRF_KIND_XN297 ? "XN297" : T(S_RC_KIND_NRF)); AP("\n");
        if (d->kind != NRF_KIND_XN297) {
            if (d->esb) AP(T(S_RC_FMT_ESB), (unsigned)d->pid, T(d->noack ? S_RC_ACK_NO : S_RC_ACK_WAIT));
            else AP("%s", T(S_RC_FMT_SB));
            if (!d->sure) AP("%s", T(S_RC_FMT_GUESS));
            AP("\n");
        }
        AP(T(S_RC_ADDR), ah); AP("\n");
        AP(T(S_RC_CODE), (unsigned)d->plen, code); AP("\n");
        AP(T(S_RC_CODES), (unsigned)d->codes); AP("\n");
        if (d->nch > 1) { /* пульт перемикає канали */
            char fl[32]; int q = 0;
            for (int k = 0; k < d->nch && q < (int)sizeof(fl) - 6; k++) q += snprintf(fl + q, sizeof(fl) - (size_t)q, k ? ", %u" : "%u", (unsigned)d->chs[k]);
            AP(T(S_RC_CHANS), fl); AP("\n");
        }
        if (d->acks) {AP(T(S_RC_ACKS), (unsigned)d->acks); AP("\n");}
        AP("%s", T(S_RC_CRC_OK)); AP("\n");
        AP(T(S_RC_HEARD), (unsigned)d->count, ago(d->last_us, b2, sizeof(b2))); AP("\n");
        AP(T(S_RC_SIG), T(strength(d->level)), (float)d->level);
        return p;
    }
    if (mode == MODE_SNAP || mode == MODE_CONT) {
        const dev_t *d = &devs[r];
        const char *m = maker(d->company);
        dev_title(d, title, tn); utf8_tail(title);
        snprintf(a, sizeof(a), "%02X:%02X:%02X:%02X:%02X:%02X", d->addr[5], d->addr[4], d->addr[3], d->addr[2], d->addr[1], d->addr[0]);
        AP("%s\n\n%s\n\n", title, T(S_DD_WHAT_BLE));
        if (m) {snprintf(b2, sizeof(b2), "%s (0x%04X)", m, d->company); AP(T(S_DD_MAKER), b2);} else AP("%s", T(S_DD_MAKER_UNK));
        AP("\n"); AP(d->txadd ? T(S_DD_ADDR_RND) : T(S_DD_ADDR_PUB), a); AP("\n");
        snprintf(c, sizeof(c), "%s", ble_pdu_name(d->pdu_type));
        {char ty[64]; snprintf(ty, sizeof(ty), "%s (%s)", T(pdu_plain(d->pdu_type)), c); AP(T(S_DD_TYPE), ty);}
        AP("\n"); AP(T(S_DD_SIG), T(strength(d->level_db)), d->level_db); AP("\n");
        AP(T(S_DD_HEARD), (unsigned)d->count, ago(d->last_us, b2, sizeof(b2)), (unsigned)d->chan);
    } else if (mode == MODE_ZIG) {
        const zrow_t *z = &zrows[r];
        snprintf(title, tn, "%s", T(ztype(z->type))); utf8_tail(title); /* у шапці — лише тип: «ДЕКОДЕР · Передача даних» */
        snprintf(full, sizeof(full), T(S_ZIG_ROW1), T(ztype(z->type)));
        AP("%s\n\n%s\n\n", full, T(S_DD_WHAT_ZIG));
        AP(T(S_DD_TYPE), T(ztype(z->type))); AP("\n");
        AP(T(S_DD_ZPAN), (unsigned)z->pan); AP("\n");
        AP(T(S_DD_ZFROM), zaddr(z->src_mode, z->src, b2, sizeof(b2))); AP("\n");
        AP(T(S_DD_ZTO), zaddr(z->dst_mode, z->dst, c, sizeof(c))); AP("\n");
        AP(T(S_DD_ZLEN), (unsigned)z->len); AP("\n");
        AP(T(S_DD_ZINT), T(zint(z))); AP("\n");
        AP(T(S_DD_ZCH), (unsigned)z->chan, (unsigned)zig_chan_mhz(z->chan)); AP("\n");
        AP(T(S_DD_ZSEQ), (unsigned)z->seq); AP("\n\n%s", T(S_DD_ZNOTE));
    } else {
        const lrow_t *l = &lrows[r];
        snprintf(title, tn, "LoRa %.1f %s", l->f_mhz, T(S_MHZ)); utf8_tail(title); /* коротко — вміщається в шапку */
        snprintf(full, sizeof(full), T(S_LORA_ROW1), l->f_mhz);
        AP("%s\n\n%s\n\n", full, T(S_DD_WHAT_LORA));
        AP(T(S_DD_LFREQ), l->f_mhz); AP("\n");
        AP(T(S_DD_LBW), l->bw_khz); AP("\n");
        if (l->sf > 0) AP(T(S_DD_LSF), l->sf, T(l->sf <= 7 ? S_DD_SF_FAST : l->sf <= 9 ? S_DD_SF_MID : S_DD_SF_SLOW)); else AP("%s", T(S_DD_SF_UNK));
        AP("\n"); AP(T(S_DD_LDUR), l->dur_ms); AP("\n");
        AP(T(S_DD_LSNR), l->snr);
    }
    return p;
}
/* Перелік для пульта на комп'ютері (DECL?, 01.12): прилад декодує сам, пульт малює своє. Рядки:
 *   DECL mode=… paused=… sel=… mhz=… n=… lo=… hi=… afc=… snaps=… packets=…
 *   ST\t<рядок стану>  ·  C номер\t<канал чи вікно>  ·  EMPTY\t<що відбувається, коли порожньо>
 *   R номер свіжий рівень_дБ сила(0..2) скільки_разів секунд_тому\t<перший рядок>\t<другий рядок>
 *   END кількість
 * Тексти — ті самі, що на екрані приладу (мова меню приладу). */
int decode_page_dump(bool (*emit)(const char *)) {
    char s[200], t1[64], t2[24], t3[24], l2[128];
    int64_t now = esp_timer_get_time();
    int rc = (bi && ds) ? row_count() : 0;
    snprintf(s, sizeof(s), "DECL mode=%d paused=%d sel=%d mhz=%u n=%d lo=%d hi=%d afc=%d snaps=%u packets=%u\n", mode, paused ? 1 : 0,
             decode_page_chan_sel(), mode == MODE_REMOTE ? (unsigned)nrf_ch : decode_page_chan_mhz(), rc, nrf_lo, nrf_hi, blec_afc_on() ? 1 : 0, snapshots, packets);
    if (!emit(s)) return -1;
    if (ds) {status_text(l2, sizeof(l2)); snprintf(s, sizeof(s), "ST\t%s\n", l2); if (!emit(s)) return -1;}
    for (int i = 0; i < decode_page_chan_count(); i++) { /* вибір каналу: «C номер\t<назва>» */
        decode_page_chan_label(i, t1, sizeof(t1));
        snprintf(s, sizeof(s), "C %d\t%s\n", i, t1);
        if (!emit(s)) return -1;
    }
    if (!rc) {
        const char *e = nomem ? T(S_DEC_NOMEM) : mode == MODE_REMOTE ? T(S_DEC_EMPTY_RC) : mode == MODE_ZIG ? T(S_DEC_EMPTY_ZIG2) : mode == MODE_LORA ? T(S_DEC_EMPTY_LORA2) : T(S_DEC_EMPTY_BLE);
        snprintf(s, sizeof(s), "EMPTY\t%s\n", e);
        if (!emit(s)) return -1;
    }
    for (int r = 0; r < rc; r++) {
        int fresh = 0, lvl = 0, sg = 0, age = 0; unsigned cnt = 0;
        if (mode == MODE_REMOTE) {
            const nrow_t *d = &nrfs[r];
            rc_row_text(d, t1, sizeof(t1), l2, sizeof(l2));
            fresh = now - d->last_us < 5000000; lvl = d->level; cnt = d->count; age = (int)((now - d->last_us) / 1000000);
            str_id_t k = strength(d->level); sg = k == S_SIG_STRONG ? 2 : k == S_SIG_MID ? 1 : 0;
        } else if (mode == MODE_SNAP || mode == MODE_CONT) {
            const dev_t *d = &devs[r];
            dev_title(d, t1, sizeof(t1));
            snprintf(l2, sizeof(l2), T(S_BLE_ROW2), (unsigned)d->count, ago(d->last_us, t2, sizeof(t2)), T(pdu_plain(d->pdu_type)));
            fresh = now - d->last_us < 5000000; lvl = (int)lroundf(d->level_db); cnt = d->count; age = (int)((now - d->last_us) / 1000000);
            str_id_t k = strength(d->level_db); sg = k == S_SIG_STRONG ? 2 : k == S_SIG_MID ? 1 : 0;
        } else if (mode == MODE_ZIG) {
            const zrow_t *z = &zrows[r];
            snprintf(t1, sizeof(t1), T(S_ZIG_ROW1), T(ztype(z->type)));
            snprintf(l2, sizeof(l2), T(S_ZIG_ROW2), (unsigned)z->chan, zaddr(z->src_mode, z->src, t2, sizeof(t2)), zaddr(z->dst_mode, z->dst, t3, sizeof(t3)), T(zint(z)));
            fresh = r == 0; cnt = 1; sg = z->fcs_ok ? 2 : 0;
        } else {
            const lrow_t *l = &lrows[r];
            snprintf(t1, sizeof(t1), T(S_LORA_ROW1), l->f_mhz);
            if (l->sf > 0) snprintf(l2, sizeof(l2), T(S_LORA_ROW2), l->bw_khz, l->sf, l->dur_ms, l->snr);
            else snprintf(l2, sizeof(l2), T(S_LORA_ROW2N), l->bw_khz, l->dur_ms, l->snr);
            fresh = r == 0; cnt = 1; lvl = (int)lroundf(l->snr); sg = l->snr >= 15 ? 2 : l->snr >= 8 ? 1 : 0;
        }
        utf8_tail(t1); utf8_tail(l2);
        int w = snprintf(s, sizeof(s), "R %d %d %d %d %u %d\t%s\t%s\n", r, fresh, lvl, sg, cnt, age, t1, l2);
        if (w >= (int)sizeof(s)) { /* обрізано — дорізати до цілої літери й закінчити рядок */
            s[sizeof(s) - 2] = 0; utf8_tail(s);
            size_t k = strlen(s); s[k] = '\n'; s[k + 1] = 0;
        }
        if (!emit(s)) return -1;
    }
    snprintf(s, sizeof(s), "END %d\n", rc);
    return emit(s) ? rc : -1;
}
/* Найдовші частини кроку «пультів» (мс) з минулого запиту: знімок / розбір / перелаштування — для UP?. */
void decode_page_times(unsigned *cap, unsigned *dec, unsigned *tune) {
    *cap = ds ? ds->tcap / 1000 : 0; *dec = ds ? ds->tdec / 1000 : 0; *tune = ds ? ds->ttune / 1000 : 0;
    if (ds) ds->tcap = ds->tdec = ds->ttune = 0;
}
/* Технічні подробиці (лічильники для перевірки приймача) — з головного екрана їх прибрано. */
int decode_page_diag(char *out, int n) {
    int p = 0;
    AP(T(S_DEC_DIAG_FMT), snapshots, packets, aa_matches, (unsigned)(pairs_total ? pairs_lost * 100 / pairs_total : 0), (unsigned)last_ms, blec_offset_khz());
    return p;
}

bool decode_page_step(void) {
    if (!bi || !bq || !scratch || !devs || !zrows || !lrows || !ds || !nrfs) return false;
    if (sdr_local_wifi_scanning()) {if (dirty) {dirty = false; draw();} return false;} /* радіо зайняте фоновим скануванням мереж */
    if (cp_touch_down()) {if (dirty) {dirty = false; draw();} return false;}             /* палець на екрані — прокрутка й дотик без смикання */
    if (!paused) switch (mode) {
    case MODE_REMOTE: { /* пульти 2,4 ГГц: знімок і спільна підготовка, далі по одній швидкості за крок, потім наступний канал.
        * Замір 01.12: усі три швидкості за крок — 0,3–0,63 с у щільному ефірі (на знімку з пачками Wi-Fi до 200 кандидатів
        * преамбули на 2 Мбіт/с) — інтерфейс замирав; тепер між частинами рушій встигає обробити дотик і малювання. */
        static const int rates[3] = {NRF_RATE_1M, NRF_RATE_250K, NRF_RATE_2M};
        int64_t t0 = esp_timer_get_time();
        if (ds->rc_phase == 0) {
            const uint32_t *w = sdr_local_capture(N, 6);
            int64_t t1 = esp_timer_get_time();
            if ((uint32_t)(t1 - t0) > ds->tcap) ds->tcap = (uint32_t)(t1 - t0);
            if (!w) return false;
            for (unsigned k = 0; k < N; k++) {bi[k] = (int16_t)((int)(w[k] << 22) >> 22); bq[k] = (int16_t)((int)((w[k] >> 10) << 22) >> 22);}
            nrf_prepare(bi, bq, N, scratch);
            nrf_survey(N, scratch, &ds->sv); ds->rc_found = 0; /* огляд знімка — «невідомий передавач», якщо пакет не розберемо */
            int64_t t2 = esp_timer_get_time();
            if ((uint32_t)(t2 - t1) > ds->tdec) ds->tdec = (uint32_t)(t2 - t1);
            ds->rc_phase = 1;
            break;
        }
        nrf_pkt_t out[8];
        int nn = nrf_decode_rate(bi, bq, N, rates[ds->rc_phase - 1], out, 8, scratch);
        for (int i = 0; i < nn; i++) push_nrf((unsigned)nrf_ch, &out[i]);
        if (nn > 0 && ds->rc_found < 255) ds->rc_found++;
        int64_t t2 = esp_timer_get_time();
        if ((uint32_t)(t2 - t0) > ds->tdec) ds->tdec = (uint32_t)(t2 - t0);
        if (++ds->rc_phase <= 3) break;
        ds->rc_phase = 0;
        snapshots++;
        bool sig = ds->rc_found > 0;
        if (!ds->rc_found) sig = maybe_unknown((unsigned)nrf_ch);
        /* на каналі пульт (чи вузький передавач) — ще RC_DWELL знімків тут: пульт шле безперервно, рядок одразу набирає «чули»
         * й оновлює код, а не чекає наступного проходу свіпу (~25 с; 01.12, тестовий пульт на 2410 МГц) */
        if (ds->rc_dwell) ds->rc_dwell--;
        else if (sig) ds->rc_dwell = RC_DWELL;
        if (ds->rc_dwell) {if (snapshots % 4 == 0) dirty = true; break;}
        /* свіп у вибраному діапазоні кроком 2 МГц, по черзі парні й непарні канали: фільтр каналу ±0,9 МГц, тож пульт на
         * сусідньому (непарному) каналі опинявся на краю смуги й не розбирався (так було з першої версії, 30.11) */
        nrf_ch += 2; if (nrf_ch > nrf_hi) {ds->rc_par ^= 1; nrf_ch = nrf_lo + ds->rc_par;}
        sdr_local_tune((unsigned)(nrf_ch - 1));
        int64_t t3 = esp_timer_get_time();
        if ((uint32_t)(t3 - t2) > ds->ttune) ds->ttune = (uint32_t)(t3 - t2);
        if (snapshots % 4 == 0) dirty = true;
        break;
    }
    case MODE_SNAP: {
        if (ds->ble_auto && ++frames_on_chan > FRAMES_PER_CHAN) {chan_idx = (chan_idx + 1) % 3; frames_on_chan = 0; sdr_local_tune(chan_mhz[chan_idx] - 1); dirty = true;}
        const uint32_t *w = sdr_local_capture(N, 6);
        if (!w) return false;
        for (unsigned k = 0; k < N; k++) { /* 10-бітні I/Q зі слів дампу */
            bi[k] = (int16_t)((int)(w[k] << 22) >> 22);
            bq[k] = (int16_t)((int)((w[k] >> 10) << 22) >> 22);
        }
        int64_t t0 = esp_timer_get_time();
        ble_adv_t out[6];
        int n = ble_decode(bi, bq, N, chan_num[chan_idx], out, 6, scratch);
        last_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
        snapshots++;
        for (int i = 0; i < n; i++) {packets++; remember(&out[i]);}
        if (snapshots % 10 == 0) dirty = true;
        break;
    }
    case MODE_CONT: {
        if (!cont_ok) {cont_ok = blec_begin(); if (!cont_ok) {last_status = -99; dirty = true; break;} blec_tune((unsigned)chan_idx);}
        if (ds->ble_auto && ++frames_on_chan > RUNS_PER_CHAN) {chan_idx = (chan_idx + 1) % 3; frames_on_chan = 0; blec_tune((unsigned)chan_idx);}
        blec_run_info_t info;
        int r = blec_run(RUN_MS, cp_kbd_pending, &info); /* дотик перериває прогін, як у слуханні */
        if (r < 0) last_status = r;
        else {
            last_status = 0; aa_matches += info.matches; lost += info.abandoned; pairs_total += info.pairs; pairs_lost += info.lost_pairs;
            ble_adv_t out[32];
            int n = blec_packets(out, 32);
            for (int i = 0; i < n; i++) {packets++; remember(&out[i]);}
        }
        dirty = true;
        break;
    }
    case MODE_ZIG: {
        if (zig_auto && ++frames_on_chan > ZIG_SNAPS_PER_CHAN) {frames_on_chan = 0; zig_chan = zig_chan >= 26 ? 11 : zig_chan + 1; dirty = true;}
        snap_info_t si; zig_frame_t fr[4];
        int n = zig_run_once(zig_chan, fr, 4, &si);
        snapshots++;
        if (n == -1) nomem = true;
        else if (n == -2) last_status = (int)si.status;
        else {last_status = 0; for (int i = 0; i < n; i++) {push_zig(&fr[i]); packets++;}}
        if (snapshots % 10 == 0) dirty = true;
        break;
    }
    case MODE_LORA: {
        if (ds->lora_auto && ++ds->lora_frames > LORA_SNAPS_PER_WIN) {ds->lora_frames = 0; lora_idx = (lora_idx + 1) % 5; dirty = true;}
        snap_info_t si; lora24_det_t d[6];
        int n = lora24_run_once(lora_centres[lora_idx], d, 6, &si);
        snapshots++;
        if (n == -1) nomem = true;
        else if (n == -2) last_status = (int)si.status;
        else {last_status = 0; for (int i = 0; i < n; i++) {push_lora(&d[i]); packets++;}}
        if (snapshots % 10 == 0) dirty = true;
        break;
    }
    }
    if (dirty) {dirty = false; draw();}
    return true;
}
