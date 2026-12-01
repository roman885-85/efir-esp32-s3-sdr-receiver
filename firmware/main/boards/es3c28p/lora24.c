/* Детектор чірпів LoRa 2,4 ГГц: див. lora24.h. Статичних масивів немає (BSS впритул до кільця): таблиці будуються в
 * робочій пам'яті на кожен виклик. */
#include "lora24.h"
#include <math.h>
#include <string.h>
#ifdef LORA24_DEBUG
#include <stdio.h>
#endif

#define FS 16000000.0f
#define NFFT 256u
#define HOP 128u
#define BIN_MHZ (FS / NFFT / 1e6f)       /* 0,0625 МГц */
#define SLICE_US (HOP / FS * 1e6f)        /* 8 мкс */
#define SNR_MIN 8.0f                      /* пік над медіаною зрізу, дБ */
#define DC_SKIP 2                         /* біни навколо витоку гетеродина не враховуємо */
#define RES_MAX 0.9f                      /* середньоквадратичний залишок регресії, бінів */
#define MOVE_MIN 2.0f                     /* мінімальний рух частоти у вікні, бінів */
#define MAX_SEG 64

typedef struct { int t0, t1; float slope, f0; int used; } seg_t; /* зрізи [t0, t1), нахил бін/зріз, f0 — частота на t0; used — злито */

static void make_tables(float *win, float *tw_re, float *tw_im) {
    for (unsigned k = 0; k < NFFT; k++) win[k] = 0.5f - 0.5f * cosf(2 * (float)M_PI * k / (NFFT - 1));
    for (unsigned k = 0; k < NFFT / 2; k++) { tw_re[k] = cosf(-2 * (float)M_PI * k / NFFT); tw_im[k] = sinf(-2 * (float)M_PI * k / NFFT); }
}
/* FFT за основою 2 на місці (re, im по NFFT) */
static void fft256(float *re, float *im, const float *tw_re, const float *tw_im) {
    for (unsigned i = 1, j = 0; i < NFFT; i++) {
        unsigned bit = NFFT >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { float t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    for (unsigned len = 2; len <= NFFT; len <<= 1) {
        unsigned step = NFFT / len;
        for (unsigned i = 0; i < NFFT; i += len)
            for (unsigned k = 0; k < len / 2; k++) {
                float wr = tw_re[k * step], wi = tw_im[k * step];
                float ur = re[i + k], ui = im[i + k];
                float vr = re[i + k + len / 2] * wr - im[i + k + len / 2] * wi, vi = re[i + k + len / 2] * wi + im[i + k + len / 2] * wr;
                re[i + k] = ur + vr; im[i + k] = ui + vi; re[i + k + len / 2] = ur - vr; im[i + k + len / 2] = ui - vi;
            }
    }
}

unsigned lora24_scratch_bytes(unsigned n) {
    unsigned slices = n >= NFFT ? (n - NFFT) / HOP + 1 : 0;
    return 2 * NFFT * sizeof(float) + slices * 2 * sizeof(float) + 2 * NFFT * sizeof(float) + NFFT * sizeof(float) + MAX_SEG * sizeof(seg_t);
}

float lora24_nearest_bw_khz(float bw_mhz) {
    static const float bws[] = {203.125f, 406.25f, 812.5f, 1625.0f};
    float best = 0, be = 1e9f;
    for (int i = 0; i < 4; i++) { float e = fabsf(bw_mhz * 1000 - bws[i]) / bws[i]; if (e < be) { be = e; best = bws[i]; } }
    return be < 0.3f ? best : 0;
}

/* Лінійна регресія f(t) на [a, b): нахил, зсув, середньоквадратичний залишок. */
static void regress(const float *f, int a, int b, float *slope, float *f0, float *res) {
    int n = b - a; float sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (int t = a; t < b; t++) { float x = (float)(t - a); sx += x; sy += f[t]; sxx += x * x; sxy += x * f[t]; }
    float den = n * sxx - sx * sx;
    float k = den > 0 ? (n * sxy - sx * sy) / den : 0, c = (sy - k * sx) / n, r = 0;
    for (int t = a; t < b; t++) { float e = f[t] - (c + k * (float)(t - a)); r += e * e; }
    *slope = k; *f0 = c; *res = sqrtf(r / n);
}

int lora24_detect(const int16_t *in_i, const int16_t *in_q, unsigned n, lora24_det_t *out, int max, void *scratch) {
    if (n < NFFT) return 0;
    unsigned slices = (n - NFFT) / HOP + 1;
    float *win = (float *)scratch, *tw_re = win + NFFT, *tw_im = tw_re + NFFT / 2;
    float *pk = tw_im + NFFT / 2, *snr = pk + slices, *re = snr + slices, *im = re + NFFT, *mag = im + NFFT;
    seg_t *seg = (seg_t *)(mag + NFFT);
    make_tables(win, tw_re, tw_im);
    /* спектрограма: пік (бін, зі знаком S3 → ефірний) і його перевищення над медіаною зрізу */
    for (unsigned s = 0; s < slices; s++) {
        unsigned o = s * HOP;
        for (unsigned k = 0; k < NFFT; k++) { re[k] = in_i[o + k] * win[k]; im[k] = in_q[o + k] * win[k]; }
        fft256(re, im, tw_re, tw_im);
        for (unsigned k = 0; k < NFFT; k++) mag[k] = 10 * log10f(re[k] * re[k] + im[k] * im[k] + 1e-3f);
        /* медіана вибірки з кроком 8 (дешевше за повне сортування) */
        float samp[NFFT / 8];
        for (unsigned k = 0; k < NFFT / 8; k++) samp[k] = mag[k * 8 + 3];
        for (unsigned i = 1; i < NFFT / 8; i++) for (unsigned j = i; j > 0 && samp[j - 1] > samp[j]; j--) { float t = samp[j]; samp[j] = samp[j - 1]; samp[j - 1] = t; }
        float med = samp[NFFT / 16];
        int best = -1; float bv = -1e9f;
        for (unsigned k = 0; k < NFFT; k++) {
            int b = (int)k < (int)NFFT / 2 ? (int)k : (int)k - (int)NFFT; /* частота у raw-сенсі, бінів */
            if (b >= -DC_SKIP && b <= DC_SKIP) continue;
            if (mag[k] > bv) { bv = mag[k]; best = b; }
        }
        pk[s] = -(float)best; /* S3: сигнал вище гетеродина — на від'ємній частоті → ефірний знак */
        snr[s] = bv - med;
    }
    /* відрізки: жадібно подовжуємо вікно, поки регресія лягає (залишок ≤ RES_MAX) і пік сильний */
    int nseg = 0;
    for (unsigned s = 0; s + 8 <= slices && nseg < MAX_SEG;) {
        bool strong = true;
        for (unsigned t = s; t < s + 8; t++) if (snr[t] < SNR_MIN) { strong = false; break; }
        if (!strong) { s++; continue; }
        float slope, f0, res;
        regress(pk, (int)s, (int)s + 8, &slope, &f0, &res);
        if (res > RES_MAX || fabsf(slope) * 8 < MOVE_MIN * 0.5f) { s++; continue; }
        unsigned e = s + 8;
        while (e < slices && snr[e] >= SNR_MIN) {
            float sl2, f02, r2;
            regress(pk, (int)s, (int)e + 1, &sl2, &f02, &r2);
            if (r2 > RES_MAX) break;
            e++;
        }
        regress(pk, (int)s, (int)e, &slope, &f0, &res);
        if (fabsf(slope) * (float)(e - s) >= MOVE_MIN) seg[nseg++] = (seg_t){(int)s, (int)e, slope, f0, 0};
        s = e;
    }
    /* повільні чірпи (SF ≥ 10): вікно 32 зрізи там, де є сигнал, а коротке вікно руху не бачило */
    for (unsigned s = 0; s + 32 <= slices && nseg < MAX_SEG; s += 16) {
        bool strong = true, covered = false;
        for (unsigned t = s; t < s + 32; t++) if (snr[t] < SNR_MIN) { strong = false; break; }
        if (!strong) continue;
        for (int k = 0; k < nseg; k++) if (seg[k].t0 < (int)s + 32 && seg[k].t1 > (int)s) { covered = true; break; }
        if (covered) continue;
        float slope, f0, res;
        regress(pk, (int)s, (int)s + 32, &slope, &f0, &res);
        if (res <= RES_MAX && fabsf(slope) * 32 >= MOVE_MIN) seg[nseg++] = (seg_t){(int)s, (int)s + 32, slope, f0, 0};
    }
    /* відрізки за часом (повільні додано наприкінці) */
    for (int i = 1; i < nseg; i++) for (int j = i; j > 0 && seg[j - 1].t0 > seg[j].t0; j--) { seg_t t = seg[j]; seg[j] = seg[j - 1]; seg[j - 1] = t; }
#ifdef LORA24_DEBUG
    for (int k = 0; k < nseg; k++) printf("  відрізок %2d: зрізи %3d..%3d, f0 %+6.1f бін, нахил %+.3f бін/зріз\n", k, seg[k].t0, seg[k].t1, seg[k].f0, seg[k].slope);
#endif
    /* злиття відрізків з однаковим нахилом, розділених перепадом проти нахилу (кінець символу) → BW, Tsym, SF */
    int found = 0;
    for (int k = 0; k < nseg && found < max; k++) {
        if (seg[k].used) continue;
        lora24_det_t d; memset(&d, 0, sizeof(d));
        float fl = seg[k].f0, fh = seg[k].f0 + seg[k].slope * (seg[k].t1 - seg[k].t0 - 1);
        if (fl > fh) { float t = fl; fl = fh; fh = t; }
        float slope = seg[k].slope, bw_sum = 0, t_sum = 0; int wraps = 0, last = k;
        d.t0_us = (unsigned)(seg[k].t0 * SLICE_US); d.slices = (unsigned)(seg[k].t1 - seg[k].t0); d.segments = 1;
        float snr_sum = 0; for (int t = seg[k].t0; t < seg[k].t1; t++) snr_sum += snr[t];
        for (int j = k + 1; j < nseg; j++) {
            if (seg[j].used) continue;
            if (seg[j].t0 - seg[last].t1 > 3) break; /* розрив — сигнал скінчився */
            if (fabsf(seg[j].slope - slope) > 0.25f * fabsf(slope) + 0.05f) break;
            float end_prev = seg[last].f0 + seg[last].slope * (seg[last].t1 - seg[last].t0), jump = seg[j].f0 - end_prev;
            if (jump * slope >= 0) break; /* стрибок у бік нахилу — інший сигнал */
            bw_sum += fabsf(jump) + fabsf(slope); t_sum += (float)(seg[j].t0 - seg[last].t0); wraps++;
            float l2 = seg[j].f0, h2 = seg[j].f0 + seg[j].slope * (seg[j].t1 - seg[j].t0 - 1);
            if (l2 > h2) { float t = l2; l2 = h2; h2 = t; }
            if (l2 < fl) fl = l2;
            if (h2 > fh) fh = h2;
            for (int t = seg[j].t0; t < seg[j].t1; t++) snr_sum += snr[t];
            d.slices += (unsigned)(seg[j].t1 - seg[j].t0); d.segments++;
            seg[j].used = 1; last = j;
        }
        d.f_lo_mhz = fl * BIN_MHZ; d.f_hi_mhz = fh * BIN_MHZ;
        d.slope_mhz_ms = slope * BIN_MHZ / (SLICE_US / 1000.0f);
        d.snr_db = snr_sum / (float)d.slices;
        /* Ефір 2,4 ГГц повен коротких «нахилів» (пачки Wi-Fi/BLE: 60–90 мкс, 100–200 кГц, SF ≈ 3) — чірпом визнаємо лише те,
         * що узгоджується з LoRa: швидкі (Tsym < 1 мс) — щонайменше два перепади зі штатною смугою і SF 5…12; повільні —
         * без перепадів, але ≥ 256 мкс рівного нахилу, штатна смуга ≥ розмаху і Tsym ≥ 0,9 мс. Решту відкидаємо. */
        bool ok = false;
        if (wraps >= 2) {
            d.bw_mhz = bw_sum / wraps * BIN_MHZ; d.tsym_us = t_sum / wraps * SLICE_US;
            float sf = log2f(d.bw_mhz * 1e6f * d.tsym_us * 1e-6f);
            d.sf = (int)lrintf(sf);
            ok = lora24_nearest_bw_khz(d.bw_mhz) > 0 && d.sf >= 5 && d.sf <= 12;
        } else if (wraps == 0 && d.slices >= 32 && fabsf(d.slope_mhz_ms) > 0.01f) {
            static const float bws[] = {203.125f, 406.25f, 812.5f, 1625.0f};
            float span = d.f_hi_mhz - d.f_lo_mhz;
            d.bw_mhz = 0;
            for (int q = 0; q < 4 && !ok; q++) {
                if (bws[q] * 1e-3f < 0.9f * span) continue;
                float tsym = bws[q] * 1e3f / (fabsf(d.slope_mhz_ms) * 1e9f), sf = log2f(bws[q] * 1e3f * tsym);
                int r = (int)lrintf(sf);
                if (tsym >= 0.9e-3f && fabsf(sf - (float)r) <= 0.35f && r >= 5 && r <= 12) { d.tsym_us = tsym * 1e6f; d.sf = r; ok = true; }
            }
        }
        if (ok) out[found++] = d;
    }
    return found;
}
