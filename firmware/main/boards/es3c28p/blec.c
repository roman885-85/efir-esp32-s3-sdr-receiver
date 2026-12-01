/* Безперервний приймач реклами BLE: див. blec.h. Бюджет ядра 1 при 16 MS/s — 15 тактів на пару відліків кільця, з них
 * ~6 бере перший каскад FIR (PIE), тож на кожен вихідний відлік 2 MS/s лишається ~70 тактів: дискримінатор без atan і
 * без ділень (знак Im), чотири регістри зсуву, перевірка «0 або 1 біт різниці» як (x & (x−1)) == 0. Розгортання і CRC —
 * на ядрі 0 після прогону (ble.c), у флеші. */
#include "blec.h"
#include <math.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "sdr_local.h"
#include "ring_capture.h"
#else
#define IRAM_ATTR
#endif

#define AA 0x8E89BED6u
#define FULL_SCALE_SQ (8192.0f * 8192.0f) /* 10-бітний відлік × 16 */

unsigned blec_state_bytes(unsigned nslots) { return (unsigned)(((sizeof(blec_state_t) + 15u) & ~15u) + nslots * sizeof(blec_slot_t)); }

blec_state_t *blec_init(void *mem, unsigned bytes) {
    unsigned head = (unsigned)((sizeof(blec_state_t) + 15u) & ~15u);
    if (!mem || bytes < head + sizeof(blec_slot_t)) return NULL;
    blec_state_t *s = (blec_state_t *)mem;
    memset(s, 0, sizeof(*s));
    s->slots = (blec_slot_t *)((uint8_t *)mem + head);
    s->nslots = (bytes - head) / (unsigned)sizeof(blec_slot_t);
    if (s->nslots > 127) s->nslots = 127; /* col[] — int8 */
    uint32_t pat = 0; /* AA передається від молодшого біта; у регістрі зсуву перший прийнятий біт стає старшим */
    for (int i = 0; i < 32; i++) pat = (pat << 1) | ((AA >> i) & 1u);
    s->pat = pat;
    blec_reset(s);
    return s;
}

void blec_reset(blec_state_t *s) {
    s->pi = s->pq = s->im_prev = 0;
    for (int k = 0; k < 4; k++) { s->sh[k] = 0; s->col[k] = -1; s->col_n[k] = 0; s->col_pw[k] = 0; s->col_im[k] = 0; }
    s->used = s->matches = s->overflow = 0;
}

/* Ядро 1. Гаряча гілка на відлік: 2 завантаження, 4 множення, зсув регістра фази, перевірка AA — без звернень до пам'яті
 * стану (регістри фаз і номери слотів — у локальних змінних, суми потужності рахуються лише під час збору).
 * BLEC_PHASES 2 — лише фази парності (2 відліки на біт), 4 — ще й півфази (сума сусідніх Im): чутливіше, але вдвічі
 * дорожче; бюджет ядра 1 при 16 MS/s ≈ 70 тактів на відлік разом із FIR. */
#ifndef BLEC_PHASES
#define BLEC_PHASES 2
#endif
#define BLEC_PHASE(IDX, SHV, COLV, BIT)                                                                      \
    do {                                                                                                     \
        SHV = (SHV << 1) | (BIT);                                                                            \
        if (COLV >= 0) {                                                                                     \
            blec_slot_t *sl = &s->slots[COLV];                                                               \
            unsigned m = s->col_n[IDX];                                                                      \
            sl->bits[m >> 5] |= (BIT) << (m & 31u);                                                          \
            s->col_pw[IDX] += re > 0 ? (uint32_t)re >> 8 : 0u; s->col_im[IDX] += im >> 8;                   \
            if (++m >= BLEC_BITS) { sl->nbits = (uint16_t)BLEC_BITS; sl->pw = s->col_pw[IDX]; sl->sim = s->col_im[IDX]; COLV = -1; } \
            else s->col_n[IDX] = (uint16_t)m;                                                                \
        } else {                                                                                             \
            uint32_t x = SHV ^ pat;                                                                          \
            if ((x & (x - 1u)) == 0u) { /* 0 або 1 помилковий біт у AA */                                    \
                if (s->used < s->nslots) {                                                                   \
                    blec_slot_t *sl = &s->slots[s->used];                                                    \
                    for (unsigned w = 0; w < BLEC_SLOT_WORDS; w++) sl->bits[w] = 0;                          \
                    sl->t = t; sl->phase = (IDX); sl->aa_err = x != 0u; sl->nbits = 0; sl->pw = 0; sl->sim = 0; \
                    COLV = (int)s->used; s->used++;                                                          \
                    s->col_n[IDX] = 0; s->col_pw[IDX] = 0; s->col_im[IDX] = 0; s->matches++;                 \
                } else s->overflow++;                                                                        \
            }                                                                                                \
        }                                                                                                    \
    } while (0)

IRAM_ATTR void blec_sink_feed(blec_state_t *s, const int16_t *ii, const int16_t *qq, unsigned n) {
    if (!s || !s->slots || !s->nslots) return; /* стан затерто — не писати в нікуди (ядро 1 без обробника винятків) */
    int32_t pi = s->pi, pq = s->pq, imp = s->im_prev;
    const uint32_t pat = s->pat;
    uint32_t t = s->sample;
    uint32_t sh0 = s->sh[0], sh1 = s->sh[1], sh2 = s->sh[2], sh3 = s->sh[3];
    int c0 = s->col[0], c1 = s->col[1], c2 = s->col[2], c3 = s->col[3];
    (void)sh2; (void)sh3; (void)c2; (void)c3; (void)imp;
    for (unsigned k = 0; k < n; k++, t++) {
        int32_t i = ii[k], q = -(int32_t)qq[k]; /* S3: сигнал вище гетеродина приходить на від'ємній частоті */
        int32_t re = i * pi + q * pq, im = q * pi - i * pq;
        pi = i; pq = q;
        uint32_t bit = (uint32_t)(im > 0);
#if BLEC_PHASES == 4
        uint32_t bith = (uint32_t)(im + imp > 0);
        imp = im;
#endif
        if ((t & 1u) == 0u) {
            BLEC_PHASE(0, sh0, c0, bit);
#if BLEC_PHASES == 4
            BLEC_PHASE(2, sh2, c2, bith);
#endif
        } else {
            BLEC_PHASE(1, sh1, c1, bit);
#if BLEC_PHASES == 4
            BLEC_PHASE(3, sh3, c3, bith);
#endif
        }
    }
    s->pi = pi; s->pq = pq; s->im_prev = imp; s->sample = t;
    s->sh[0] = sh0; s->sh[1] = sh1; s->sh[2] = sh2; s->sh[3] = sh3;
    s->col[0] = (int8_t)c0; s->col[1] = (int8_t)c1; s->col[2] = (int8_t)c2; s->col[3] = (int8_t)c3;
}

void blec_finish(blec_state_t *s) {
    for (int ph = 0; ph < 4; ph++) {
        int c = s->col[ph];
        if (c < 0) continue;
        s->slots[c].nbits = s->col_n[ph]; s->slots[c].pw = s->col_pw[ph]; s->slots[c].sim = s->col_im[ph]; s->col[ph] = -1;
    }
}

int blec_collect(const blec_state_t *s, unsigned chan, ble_adv_t *out, int max, int *offs_hz) {
    int n = 0;
    for (unsigned k = 0; k < s->used && n < max; k++) {
        const blec_slot_t *sl = &s->slots[k];
        unsigned avail = sl->nbits;
        if (avail < 16 + 24) continue;
        uint8_t raw[BLEC_BITS];
        for (unsigned b = 0; b < avail; b++) raw[b] = (uint8_t)((sl->bits[b >> 5] >> (b & 31u)) & 1u);
        ble_adv_t a;
        if (!ble_parse_bits(raw, avail, chan, &a)) continue;
        unsigned used_bits = 16 + a.len * 8 + 24; /* потужність — за відліками самого пакета */
        unsigned cnt = avail < used_bits ? avail : used_bits;
        a.level_db = 10 * log10f(((float)sl->pw * 256.0f / (cnt ? cnt : 1)) / FULL_SCALE_SQ + 1e-12f);
        a.bit_pos = sl->t;
        /* розстроювання: середній крок фази за пакет (біти ±45° урівноважені, лишається зсув) × 2 MS/s / 2π */
        int off = (int)lrintf(atan2f((float)sl->sim, (float)sl->pw) * (2e6f / (2 * (float)M_PI)));
        bool dup = false; /* той самий пакет, спійманий іншою фазою: ті самі байти, старт у межах ±2 біт */
        for (int j = 0; j < n; j++) {
            if (out[j].len == a.len && out[j].pdu_type == a.pdu_type && !memcmp(out[j].payload, a.payload, a.len) &&
                (uint32_t)(out[j].bit_pos - a.bit_pos + 4u) <= 8u) {
                if (a.level_db > out[j].level_db) { out[j].level_db = a.level_db; if (offs_hz) offs_hz[j] = off; }
                dup = true; break;
            }
        }
        if (!dup) { if (offs_hz) offs_hz[n] = off; out[n++] = a; }
    }
    return n;
}

#ifdef ESP_PLATFORM
static blec_state_t *g;
static void *g_mem; static unsigned g_bytes;
static unsigned g_chan;
static int g_off_khz;
static bool g_afc = true;
static const unsigned chan_mhz[3] = {2402, 2426, 2480};
static const uint8_t chan_num[3] = {37, 38, 39};
#define BLEC_MEM 6144u /* 96+ слотів: достатньо на прогін 250 мс; решту буфера SPEC не чіпаємо */

IRAM_ATTR static void blec_sink(const int16_t *i, const int16_t *q, unsigned n) { blec_sink_feed(g, i, q, n); }

bool blec_begin(void) {
    unsigned bytes = 0;
    void *mem = ring_capture_scratch(&bytes);
    if (bytes > BLEC_MEM) bytes = BLEC_MEM;
    g_mem = mem; g_bytes = bytes;
    g = blec_init(mem, bytes);
    return g != NULL;
}
void blec_tune(unsigned chan_idx) {
    g_chan = chan_idx % 3;
    sdr_local_set_bandwidth(0); /* калібрований фільтр PHY (~±10 МГц): менше шуму, канал на +4 МГц усередині */
    sdr_local_tune_khz((chan_mhz[g_chan] - 4) * 1000u + (unsigned)(1000 + g_off_khz) - 1000u);
}
void blec_set_offset(int khz) { if (khz > 300) khz = 300; if (khz < -300) khz = -300; g_off_khz = khz; blec_tune(g_chan); }
int blec_offset_khz(void) { return g_off_khz; }
void blec_afc(bool on) { g_afc = on; }
bool blec_afc_on(void) { return g_afc; }
int blec_run(uint32_t ms, bool (*stop_poll)(void), blec_run_info_t *info) {
    if (!g_mem) return -1;
    g = blec_init(g_mem, g_bytes); /* робоча пам'ять спільна з хостом — стан заново перед кожним прогоном */
    if (!g) return -1;
    const ring_config_t c = {.mode = RING_MODE_IQ, .rate = 6, .iq_dec = 8, .iq_bits = 16, .iq_shift = 0, .iq_rot = true,
                             .duration_ms = ms, .iq_block_sink = blec_sink, .stop_poll = stop_poll};
    ring_result_t r;
    sdr_local_iq_run(&c, &r);
    blec_finish(g);
    if (info) {
        info->status = r.status; info->abandoned = r.abandoned; info->pairs = r.pairs; info->elapsed_us = r.elapsed_us; info->lost_pairs = r.ffts;
        info->stopped_by_host = r.stopped_by_host; info->matches = g->matches; info->overflow = g->overflow; info->slots = g->used;
    }
    return r.status ? -(int)r.status : (int)g->used;
}
int blec_packets(ble_adv_t *out, int max) {
    if (!g) return 0;
    int offs[32];
    int n = blec_collect(g, chan_num[g_chan], out, max < 32 ? max : 32, offs);
    if (g_afc && n >= 2) { /* медіана розстроювань → поправка гетеродина (крок не більше 60 кГц за прогін) */
        for (int i = 1; i < n; i++) for (int j = i; j > 0 && offs[j - 1] > offs[j]; j--) { int t = offs[j]; offs[j] = offs[j - 1]; offs[j - 1] = t; }
        int med = offs[n / 2] / 1000;
        if (med > 60) med = 60;
        if (med < -60) med = -60;
        if (med > 15 || med < -15) blec_set_offset(g_off_khz + med);
    }
    return n;
}
unsigned blec_chan_mhz(void) { return chan_mhz[g_chan]; }
unsigned blec_chan_num(void) { return chan_num[g_chan]; }
void blec_end(void) { g = NULL; }
#endif
