/* Декодер кадрів IEEE 802.15.4: див. zig.h. Статичних масивів немає (BSS впритул до кільця): таблиці — на стеку,
 * проміжні масиви — у робочій пам'яті (PSRAM). */
#include "zig.h"
#include <math.h>
#include <string.h>

#define FS 16000000.0f
#define DEC 4u
#define TAPS 32
#define SPC 2u                 /* відліків на чіп після децимації */
#define SYM 32u                /* чіпів у символі */
#define AVG 64u                /* ковзне середнє дискримінатора, відліків (16 чіпів) */
#define ERR_PRE 5u             /* допустимих помилок чіпів у символі преамбули */
#define ERR_SYM 6u             /* …у символі даних (мін. відстань між MSK-послідовностями — 13, див. хост-тест) */
#define PRE_MIN 3u             /* символів 0 поспіль, щоб повірити в преамбулу */

/* Послідовність символу 0 за стандартом (чіп 0 перший); 1..7 — циклічний зсув на 4k чіпів, 8..15 — ті самі з інверсією
 * непарних (Q) чіпів. */
static const char S0[] = "11011001110000110101001000101110";
typedef struct { uint32_t chips[16], msk[16]; float lpf[TAPS]; } zig_tab_t;

static uint32_t chip_seq(unsigned j) {
    uint32_t s0 = 0;
    for (unsigned k = 0; k < SYM; k++) if (S0[k] == '1') s0 |= 1u << k;
    unsigned r = 4 * (j & 7);
    uint32_t s = r ? (s0 << r) | (s0 >> (32 - r)) : s0;
    return j & 8 ? s ^ 0xAAAAAAAAu : s;
}
uint32_t zig_chip_seq(unsigned j) { return chip_seq(j & 15); }
/* MSK-домен: m[k] = c[k] ^ c[k−1] ^ (k & 1); біт 0 лишається 0 — підставляється за попереднім чіпом */
uint32_t zig_msk_seq(unsigned j) { uint32_t c = chip_seq(j & 15); return (c ^ (c << 1) ^ 0xAAAAAAAAu) & ~1u; }

static void make_tables(zig_tab_t *t) {
    for (unsigned j = 0; j < 16; j++) { t->chips[j] = chip_seq(j); t->msk[j] = zig_msk_seq(j); }
    float sum = 0;
    for (int k = 0; k < TAPS; k++) {
        float x = k - (TAPS - 1) / 2.0f, fc = 1.5e6f / FS;
        float s = x == 0 ? 2 * fc : sinf(2 * (float)M_PI * fc * x) / ((float)M_PI * x);
        t->lpf[k] = s * (0.54f - 0.46f * cosf(2 * (float)M_PI * k / (TAPS - 1)));
        sum += t->lpf[k];
    }
    for (int k = 0; k < TAPS; k++) t->lpf[k] /= sum;
}

unsigned zig_chan_mhz(unsigned chan) { return 2405 + 5 * ((chan < 11 ? 11 : chan > 26 ? 26 : chan) - 11); }
const char *zig_frame_type_name(unsigned t) {
    static const char *const n[] = {"маяк", "дані", "підтв.", "команда", "?", "?", "?", "?"};
    return n[t & 7];
}

uint16_t zig_fcs(const uint8_t *p, unsigned n) { /* CRC-16, x^16+x^12+x^5+1, від молодшого біта, init 0 */
    uint16_t crc = 0;
    for (unsigned i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0x8408 : crc >> 1;
    }
    return crc;
}

unsigned zig_scratch_bytes(unsigned n) {
    unsigned m = n / DEC;
    return n * 2 * sizeof(float) + m * (2 * sizeof(float)) + m * sizeof(float) + 2 * (m / SPC + 8); /* зсунутий сигнал; I,Q після децимації; дискримінатор; чіпи 2 фаз */
}

static inline unsigned pop32(uint32_t x) { return (unsigned)__builtin_popcount(x); }

/* 32 біти MSK-домену з позиції c потоку (біт k = m[c+k]), з урахуванням полярності. */
static inline uint32_t word_at(const uint8_t *m, unsigned c, uint32_t pol) {
    uint32_t w = 0;
    for (unsigned k = 0; k < SYM; k++) w |= (uint32_t)m[c + k] << k;
    return w ^ pol;
}
/* Найближчий символ до слова w за попереднього чіпа cprev; повертає символ, *err — помилок. */
static unsigned nearest(const zig_tab_t *t, uint32_t w, unsigned cprev, unsigned *err) {
    unsigned best = 0, be = 99;
    for (unsigned j = 0; j < 16; j++) {
        uint32_t pat = t->msk[j] | ((t->chips[j] & 1u) ^ cprev);
        unsigned e = pop32(w ^ pat);
        if (e < be) { be = e; best = j; }
    }
    *err = be;
    return best;
}

static void parse_mhr(zig_frame_t *f) {
    const uint8_t *p = f->psdu; unsigned n = f->got, i = 0;
    if (n < 3) return;
    f->fcf = (uint16_t)(p[0] | p[1] << 8); f->seq = p[2]; i = 3;
    f->frame_type = f->fcf & 7; f->dst_mode = (f->fcf >> 10) & 3; f->src_mode = (f->fcf >> 14) & 3;
    bool comp = (f->fcf >> 6) & 1;
    if (f->dst_mode) {
        if (i + 2 > n) return;
        f->dst_pan = (uint16_t)(p[i] | p[i + 1] << 8); i += 2;
        unsigned L = f->dst_mode == 3 ? 8 : 2;
        if (i + L > n) return;
        uint64_t a = 0;
        for (unsigned k = 0; k < L; k++) a |= (uint64_t)p[i + k] << (8 * k);
        f->dst = a; i += L;
    }
    if (f->src_mode) {
        if (!comp) {
            if (i + 2 > n) return;
            f->src_pan = (uint16_t)(p[i] | p[i + 1] << 8); i += 2;
        } else f->src_pan = f->dst_pan;
        unsigned L = f->src_mode == 3 ? 8 : 2;
        if (i + L > n) return;
        uint64_t a = 0;
        for (unsigned k = 0; k < L; k++) a |= (uint64_t)p[i + k] << (8 * k);
        f->src = a; i += L;
    }
    f->payload_off = (uint8_t)i;
}

int zig_decode(const int16_t *in_i, const int16_t *in_q, unsigned n, int offset_khz, zig_frame_t *out, int max, void *scratch) {
    zig_tab_t tab; make_tables(&tab);
    unsigned m = n / DEC, nch = m / SPC;
    float *mi = (float *)scratch, *mq = mi + n, *zi = mq + n, *zq = zi + m, *d = zq + m;
    uint8_t *ch0 = (uint8_t *)(d + m), *ch1 = ch0 + nch + 8;
    /* спряження і зсув на −offset послідовно (рекурентний фазор, нормування що 64 відліки) */
    float w = -2 * (float)M_PI * (float)offset_khz * 1000.0f / FS;
    float cw = cosf(w), sw = sinf(w), pr = 1, pim = 0;
    for (unsigned k = 0; k < n; k++) {
        float xi = in_i[k], xq = -(float)in_q[k];
        mi[k] = xi * pr - xq * pim; mq[k] = xi * pim + xq * pr;
        float nr = pr * cw - pim * sw; pim = pr * sw + pim * cw; pr = nr;
        if ((k & 63) == 63) { float g = 1.0f / sqrtf(pr * pr + pim * pim); pr *= g; pim *= g; }
    }
    /* ФНЧ ±1,5 МГц і децимація ×4 — лише потрібні виходи */
    for (unsigned k = 0; k < m; k++) {
        unsigned c = k * DEC;
        float ai = 0, aq = 0;
        for (int t = 0; t < TAPS; t++) {
            int idx = (int)c + t - TAPS / 2;
            if (idx < 0 || idx >= (int)n) continue;
            ai += mi[idx] * tab.lpf[t]; aq += mq[idx] * tab.lpf[t];
        }
        zi[k] = ai; zq[k] = aq;
    }
    d[0] = 0;
    for (unsigned k = 1; k < m; k++) {
        float re = zi[k] * zi[k - 1] + zq[k] * zq[k - 1], im = zq[k] * zi[k - 1] - zi[k] * zq[k - 1];
        d[k] = atan2f(im, re);
    }
    /* чіпи: сума двох відліків мінус ковзне середнє (знімає розстроювання), для фаз 0 і 1 */
    float acc = 0;
    for (unsigned k = 0; k < m; k++) {
        acc += d[k];
        if (k >= AVG) acc -= d[k - AVG];
        unsigned cnt = k < AVG ? k + 1 : AVG;
        float mean = acc / cnt;
        if (k >= 1) {
            float v = d[k] + d[k - 1] - 2 * mean;
            unsigned idx = (k - 1) / SPC;
            if (((k - 1) & 1) == 0) { if (idx < nch) ch0[idx] = v > 0; }
            else if (idx < nch) ch1[idx] = v > 0;
        }
    }
    int found = 0;
    for (unsigned ph = 0; ph < 2 && found < max; ph++) {
        const uint8_t *cs = ph ? ch1 : ch0;
        for (int pi = 0; pi < 2 && found < max; pi++) {
            const uint32_t pol = pi ? 0xFFFFFFFFu : 0u; /* полярність дискримінатора */
            uint32_t p0 = tab.msk[0] | 1u; /* символ 0 після символу 0: попередній чіп = S0[31] = 0, S0[0] = 1 */
            unsigned c = 0;
            while (c + SYM * (PRE_MIN + 4) <= nch && found < max) {
                if (pop32(word_at(cs, c, pol) ^ p0) > ERR_PRE) { c++; continue; }
                unsigned k = c + SYM, zeros = 1;
                while (k + SYM <= nch && pop32(word_at(cs, k, pol) ^ p0) <= ERR_PRE) { k += SYM; zeros++; }
                if (zeros < PRE_MIN || k + 4 * SYM > nch) { c = k; continue; }
                unsigned e1, e2, cprev = tab.chips[0] >> 31;
                unsigned s1 = nearest(&tab, word_at(cs, k, pol), cprev, &e1);
                unsigned s2 = nearest(&tab, word_at(cs, k + SYM, pol), tab.chips[s1] >> 31, &e2);
                if (!(s1 == 7 && s2 == 10 && e1 <= ERR_SYM && e2 <= ERR_SYM)) { c = k; continue; }
                /* SFD 0xA7 знайдено: далі PHR і PSDU півбайтами, молодший перший */
                zig_frame_t f; memset(&f, 0, sizeof(f));
                f.phase = (uint8_t)ph; f.polarity = pol ? 1 : 0; f.chip_errors = e1 + e2; f.symbols = 2;
                unsigned pos = k + 2 * SYM;
                f.start_sample = pos * SPC * DEC;
                cprev = tab.chips[s2] >> 31;
                unsigned nib[2 * (ZIG_MAX_PSDU + 1)], nn = 0, need = 2; /* PHR спершу */
                while (nn < need && pos + SYM <= nch) {
                    unsigned e, s = nearest(&tab, word_at(cs, pos, pol), cprev, &e);
                    nib[nn++] = s; f.chip_errors += e; f.symbols++;
                    cprev = tab.chips[s] >> 31; pos += SYM;
                    if (nn == 2) { f.len = (uint8_t)((nib[0] | nib[1] << 4) & 0x7F); need = 2 + 2 * f.len; }
                }
                if (nn < 2) { c = k; continue; }
                unsigned bytes = (nn - 2) / 2;
                for (unsigned b = 0; b < bytes; b++) f.psdu[b] = (uint8_t)(nib[2 + 2 * b] | nib[3 + 2 * b] << 4);
                f.got = (uint8_t)bytes; f.truncated = bytes < f.len;
                if (!f.truncated && f.len >= 2) f.fcs_ok = zig_fcs(f.psdu, f.len - 2) == (uint16_t)(f.psdu[f.len - 2] | f.psdu[f.len - 1] << 8);
                parse_mhr(&f);
                { /* рівень: середня потужність на ділянці кадру (після ФНЧ, 10-бітна шкала) */
                    unsigned s0 = (k - zeros * SYM) * SPC, s1e = pos * SPC; if (s1e > m) s1e = m;
                    double pw = 0; for (unsigned q = s0; q < s1e; q++) pw += (double)zi[q] * zi[q] + (double)zq[q] * zq[q];
                    f.level_db = 10 * log10f((float)(pw / (s1e > s0 ? s1e - s0 : 1)) / (512.0f * 512.0f) + 1e-9f);
                }
                bool dup = false; /* той самий кадр з іншої фази/полярності */
                for (int q = 0; q < found; q++)
                    if (out[q].len == f.len && out[q].got == f.got && !memcmp(out[q].psdu, f.psdu, f.got) &&
                        (out[q].start_sample > f.start_sample ? out[q].start_sample - f.start_sample : f.start_sample - out[q].start_sample) < 64) {
                        dup = true; if (f.chip_errors < out[q].chip_errors) out[q] = f; break;
                    }
                if (!dup) out[found++] = f;
                c = pos;
            }
        }
    }
    return found;
}
