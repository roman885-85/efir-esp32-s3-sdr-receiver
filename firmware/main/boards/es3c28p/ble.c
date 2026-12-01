/* Декодер реклами BLE: див. ble.h. Алгоритм перевірено прототипом tools/ble_decode.py на записах з плати
 * (канал 39: 15 вірних CRC з 27 кандидатів), конвенції: розгортання за специфікацією Vol 6 Part B 3.2
 * (позиція 0 = 1, канал від старшого біта в позиціях 1..6, вихід — позиція 6), CRC24 x^24+x^10+x^9+x^6+x^4+x^3+x+1,
 * init 0x555555, біти CRC передаються від старшого. */
#include "ble.h"
#include <math.h>
#include <string.h>

#define FS 16000000.0f
#define DEC 4                 /* 16 → 4 MS/s, 4 відліки на біт */
#define TAPS 32
#define AA 0x8E89BED6u
#define AVG 64                /* ковзне середнє дискримінатора: знімає розстроювання */

/* ФНЧ ±700 кГц при 16 MS/s: sinc × Гемінг, 32 відводи (ті самі, що в прототипі, але 32 замість 63 — удвічі дешевше) */
static float lpf[TAPS];
static float mix_c[16], mix_s[16];
static bool tables_ready;
static void make_tables(void) {
    float sum = 0;
    for (int k = 0; k < TAPS; k++) {
        float x = k - (TAPS - 1) / 2.0f, fc = 0.7e6f / FS;
        float s = x == 0 ? 2 * fc : sinf(2 * (float)M_PI * fc * x) / ((float)M_PI * x);
        lpf[k] = s * (0.54f - 0.46f * cosf(2 * (float)M_PI * k / (TAPS - 1)));
        sum += lpf[k];
    }
    for (int k = 0; k < TAPS; k++) lpf[k] /= sum;
    for (int k = 0; k < 16; k++) {mix_c[k] = cosf(-2 * (float)M_PI * k / 16); mix_s[k] = sinf(-2 * (float)M_PI * k / 16);}
    tables_ready = true;
}

unsigned ble_scratch_bytes(unsigned n) {
    unsigned m = n / DEC;
    return m * (2 * sizeof(float) + sizeof(float)) + (m + 8) * 2; /* I,Q після децимації; дискримінатор; біти (4 фази) */
}

static uint32_t crc24(const uint8_t *bits, unsigned n) {
    uint32_t crc = 0x555555;
    for (unsigned i = 0; i < n; i++) {
        uint32_t fb = ((crc >> 23) & 1) ^ bits[i];
        crc = (crc << 1) & 0xFFFFFF;
        if (fb) crc ^= 0x00065B;
    }
    return crc;
}

const char *ble_pdu_name(unsigned t) {
    static const char *const names[] = {"ADV_IND", "ADV_DIRECT", "ADV_NONCONN", "SCAN_REQ", "SCAN_RSP", "CONNECT", "ADV_SCAN", "ADV_EXT"};
    return t < 8 ? names[t] : "?";
}

/* Розбір одного кандидата: raw — біти після AA, доступно avail біт. */
static bool parse(const uint8_t *raw, unsigned avail, unsigned chan, ble_adv_t *o) {
    uint8_t p[8 * 42];
    unsigned n = avail < sizeof(p) ? avail : sizeof(p);
    uint32_t lfsr = 0x40 | (chan & 0x3F);
    for (unsigned i = 0; i < n; i++) {
        uint32_t w = lfsr & 1;
        lfsr = (lfsr >> 1) | (w << 6);
        if (w) lfsr ^= 0x04;
        p[i] = raw[i] ^ w;
    }
    if (n < 16 + 24) return false;
    unsigned type = p[0] | p[1] << 1 | p[2] << 2 | p[3] << 3, txadd = p[6];
    unsigned len = 0;
    for (int i = 0; i < 8; i++) len |= (unsigned)p[8 + i] << i;
    if (len > BLE_MAX_PAYLOAD || n < 16 + len * 8 + 24) return false;
    uint32_t calc = crc24(p, 16 + len * 8), rx = 0;
    for (int i = 0; i < 24; i++) rx |= (uint32_t)p[16 + len * 8 + i] << (23 - i);
    if (calc != rx) return false;
    memset(o, 0, sizeof(*o));
    o->pdu_type = (uint8_t)type; o->txadd = (uint8_t)txadd; o->len = (uint8_t)len; o->flags = -1;
    for (unsigned b = 0; b < len; b++) {
        uint8_t v = 0;
        for (int i = 0; i < 8; i++) v |= (uint8_t)(p[16 + b * 8 + i] << i);
        o->payload[b] = v;
    }
    if (len >= 6 && type <= 6) { /* у SCAN_REQ/CONNECT перші 6 байтів — адреса сканера/ініціатора */
        memcpy(o->addr, o->payload, 6);
        /* AD-структури після адреси */
        unsigned i = 6;
        while (i + 1 < len) {
            unsigned L = o->payload[i];
            if (L == 0 || i + 1 + L > len) break;
            unsigned t = o->payload[i + 1];
            const uint8_t *v = o->payload + i + 2; unsigned vl = L - 1;
            if ((t == 0x08 || t == 0x09) && vl) {
                unsigned c = vl < sizeof(o->name) - 1 ? vl : sizeof(o->name) - 1;
                memcpy(o->name, v, c); o->name[c] = 0;
            } else if (t == 0xFF && vl >= 2) o->company = (uint16_t)(v[0] | v[1] << 8);
            else if (t == 0x01 && vl) o->flags = (int8_t)v[0];
            i += 1 + L;
        }
    }
    return true;
}

bool ble_parse_bits(const uint8_t *raw, unsigned avail, unsigned chan, ble_adv_t *out) { return parse(raw, avail, chan, out); }

int ble_decode(const int16_t *in_i, const int16_t *in_q, unsigned n, unsigned chan, ble_adv_t *out, int max_out, void *scratch) {
    if (!tables_ready) make_tables();
    unsigned m = n / DEC;
    float *zi = (float *)scratch, *zq = zi + m, *d = zq + m;
    uint8_t *bits = (uint8_t *)(d + m);
    /* зсув на −1 МГц, ФНЧ і децимація ×4 (рахуємо лише потрібні виходи) */
    for (unsigned k = 0; k < m; k++) {
        unsigned c = k * DEC;
        float ai = 0, aq = 0;
        for (int t = 0; t < TAPS; t++) {
            int idx = (int)c + t - TAPS / 2;
            if (idx < 0 || idx >= (int)n) continue;
            /* спряження (сигнал вище гетеродина — на додатній частоті) і множення на e^{-j2πk/16} */
            float xi = in_i[idx], xq = -(float)in_q[idx];
            unsigned ph = (unsigned)idx & 15;
            float mi = xi * mix_c[ph] - xq * mix_s[ph], mq = xi * mix_s[ph] + xq * mix_c[ph];
            ai += mi * lpf[t]; aq += mq * lpf[t];
        }
        zi[k] = ai; zq[k] = aq;
    }
    /* частотний дискримінатор */
    d[0] = 0;
    for (unsigned k = 1; k < m; k++) {
        float re = zi[k] * zi[k - 1] + zq[k] * zq[k - 1], im = zq[k] * zi[k - 1] - zi[k] * zq[k - 1];
        d[k] = atan2f(im, re);
    }
    /* шаблон преамбула + AA, LSB першим */
    uint8_t pat[40];
    for (int i = 0; i < 8; i++) pat[i] = (0xAA >> i) & 1;
    for (int i = 0; i < 32; i++) pat[8 + i] = (AA >> i) & 1;
    int found = 0;
    for (unsigned ph = 0; ph < DEC && found < max_out; ph++) {
        unsigned nb = (m - ph + DEC - 1) / DEC;
        if (nb < 80) continue;
        /* ковзне середнє та зріз */
        float acc = 0;
        for (unsigned j = 0; j < nb; j++) {
            float v = d[ph + j * DEC];
            acc += v;
            if (j >= AVG) acc -= d[ph + (j - AVG) * DEC];
            unsigned cnt = j < AVG ? j + 1 : AVG;
            bits[j] = v - acc / cnt > 0;
        }
        for (unsigned pos = 0; pos + 40 + 40 <= nb && found < max_out; pos++) {
            int score = 0;
            for (int i = 0; i < 40; i++) score += bits[pos + i] == pat[i];
            if (score < 38) continue;
            unsigned start = pos + 40;
            ble_adv_t cand;
            if (!parse(bits + start, nb - start, chan, &cand)) continue;
            cand.bit_pos = (pos * DEC + ph) / 8;
            bool dup = false;
            for (int q = 0; q < found; q++) if (out[q].bit_pos + 1 >= cand.bit_pos && out[q].bit_pos <= cand.bit_pos + 1) dup = true;
            if (dup) continue;
            /* рівень: середня потужність на ділянці пакета (до ФНЧ, 10-бітна шкала 512 = 0 дБFS) */
            unsigned s0 = (pos * DEC + ph) * DEC, s1 = s0 + (40 + 16 + cand.len * 8 + 24) * DEC;
            if (s1 > n) s1 = n;
            double pw = 0;
            for (unsigned k = s0; k < s1; k++) pw += (double)in_i[k] * in_i[k] + (double)in_q[k] * in_q[k];
            pw /= (s1 > s0 ? s1 - s0 : 1);
            cand.level_db = 10 * log10f((float)pw / (512.0f * 512.0f) + 1e-9f);
            out[found++] = cand;
        }
    }
    return found;
}
