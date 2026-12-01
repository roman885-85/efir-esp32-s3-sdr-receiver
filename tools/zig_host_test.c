/* Перевірка zig.c на комп'ютері: модулятор O-QPSK з півсинусним імпульсом за означенням стандарту (чіпи I на парних, Q на непарних
 * позиціях зі зсувом на півчіпа, 8 відліків на чіп при 16 MS/s), кадр переноситься на +3 МГц і записується в конвенції S3
 * (спряження), додається шум; декодер має повернути той самий кадр із вірною FCS. Перевіряються також: FCS = CRC-16/KERMIT
 * («123456789» → 0x2189), мінімальна відстань між MSK-послідовностями (порог ERR_SYM), MSK-відображення (виведені з
 * модулятора чіпи символу збігаються з таблицею), стійкість до розстроювання й шуму.
 * Збірка: cc -O2 -std=c99 zig_host_test.c ../firmware/main/boards/es3c28p/zig.c -lm */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../firmware/main/boards/es3c28p/zig.h"

#define FS 16e6
#define SPC 8 /* відліків на чіп */
static unsigned rng = 12345;
static float frand(void) { rng = rng * 1103515245u + 12345u; return ((rng >> 8) & 0xFFFF) / 65536.0f - 0.5f; }
static float gauss(void) { float s = 0; for (int i = 0; i < 12; i++) s += frand(); return s; }

/* кадр → чіпи (0/1), повертає кількість чіпів */
static unsigned frame_chips(const uint8_t *phy, unsigned nbytes, uint8_t *chips_out) {
    unsigned n = 0;
    for (unsigned b = 0; b < nbytes; b++)
        for (int half = 0; half < 2; half++) {
            unsigned sym = half ? phy[b] >> 4 : phy[b] & 15;
            uint32_t s = zig_chip_seq(sym);
            for (unsigned k = 0; k < 32; k++) chips_out[n++] = (s >> k) & 1;
        }
    return n;
}

/* чіпи → IQ 16 MS/s за означенням O-QPSK (півсинус 2·Tc, I — парні чіпи, Q — непарні зі зсувом Tc) */
static unsigned modulate(const uint8_t *c, unsigned nc, float *I, float *Q, unsigned cap) {
    unsigned n = nc * SPC + SPC;
    if (n > cap) n = cap;
    memset(I, 0, n * sizeof(float)); memset(Q, 0, n * sizeof(float));
    for (unsigned k = 0; k < nc; k++) {
        float a = c[k] ? 1.0f : -1.0f;
        unsigned start = k * SPC; /* чіп k починається на k·Tc; імпульс триває 2·Tc */
        for (unsigned t = 0; t < 2 * SPC && start + t < n; t++) {
            float p = a * sinf((float)M_PI * t / (2 * SPC));
            if (k & 1) Q[start + t] += p; else I[start + t] += p;
        }
    }
    return n;
}

static int test_once(float amp, float noise, float off_err_khz, unsigned lead, int verbose) {
    uint8_t psdu[64], phy[80]; unsigned n = 0;
    /* кадр даних: FCF 0x8841 (дані, стиснення PAN, короткі адреси, версія 2003), seq, PAN 0x1234, dst 0x0001, src 0x0002 */
    psdu[n++] = 0x41; psdu[n++] = 0x88; psdu[n++] = 0x42; psdu[n++] = 0x34; psdu[n++] = 0x12; psdu[n++] = 0x01; psdu[n++] = 0x00; psdu[n++] = 0x02; psdu[n++] = 0x00;
    const char *msg = "EFIR 802.15.4 test";
    memcpy(psdu + n, msg, strlen(msg)); n += (unsigned)strlen(msg);
    uint16_t fcs = zig_fcs(psdu, n); psdu[n++] = (uint8_t)fcs; psdu[n++] = (uint8_t)(fcs >> 8);
    unsigned pn = 0;
    for (int i = 0; i < 4; i++) phy[pn++] = 0x00;
    phy[pn++] = 0xA7; phy[pn++] = (uint8_t)n;
    memcpy(phy + pn, psdu, n); pn += n;
    static uint8_t chips[80 * 64];
    unsigned nc = frame_chips(phy, pn, chips);
    static float I[80 * 64 * SPC + 64], Q[80 * 64 * SPC + 64];
    unsigned ns = modulate(chips, nc, I, Q, sizeof(I) / sizeof(I[0]));
    unsigned total = 36864;
    static int16_t ri[36864], rq[36864];
    float w = 2 * (float)M_PI * (3000.0f + off_err_khz) * 1000.0f / (float)FS;
    for (unsigned k = 0; k < total; k++) {
        float si = 0, sq = 0;
        if (k >= lead && k - lead < ns) { si = I[k - lead] * amp; sq = Q[k - lead] * amp; }
        float ph = w * (float)k, c = cosf(ph), s = sinf(ph);
        float ti = si * c - sq * s, tq = si * s + sq * c;     /* перенесення на +3 МГц */
        ri[k] = (int16_t)lrintf(ti + noise * gauss()); rq[k] = (int16_t)lrintf(-tq + noise * gauss()); /* конвенція S3: спряження */
    }
    void *scratch = malloc(zig_scratch_bytes(total));
    zig_frame_t f[4];
    int nf = zig_decode(ri, rq, total, 3000, f, 4, scratch);
    free(scratch);
    int ok = 0;
    for (int i = 0; i < nf; i++) {
        bool same = f[i].len == n && f[i].got == n && !memcmp(f[i].psdu, psdu, n);
        if (verbose) printf("  кадр %d: len=%u got=%u fcs=%s type=%s seq=%02X pan=%04X dst=%04llX src=%04llX помилок чіпів %u/%u символів рівень %.1f дБFS старт %u фаза %u пол %u %s\n",
                            i, f[i].len, f[i].got, f[i].fcs_ok ? "ok" : "BAD", zig_frame_type_name(f[i].frame_type), f[i].seq, f[i].dst_pan,
                            (unsigned long long)f[i].dst, (unsigned long long)f[i].src, f[i].chip_errors, f[i].symbols, f[i].level_db,
                            f[i].start_sample, f[i].phase, f[i].polarity, same ? "== еталон" : "!= еталон");
        if (same && f[i].fcs_ok) ok = 1;
    }
    return ok;
}

int main(void) {
    int fails = 0;
    uint16_t k = zig_fcs((const uint8_t *)"123456789", 9);
    printf("FCS(\"123456789\") = 0x%04X (CRC-16/KERMIT має бути 0x2189) %s\n", k, k == 0x2189 ? "ok" : "ПОМИЛКА"); fails += k != 0x2189;
    unsigned dmin = 99, dmin_chip = 99;
    for (unsigned a = 0; a < 16; a++) for (unsigned b = a + 1; b < 16; b++) {
        unsigned dm = (unsigned)__builtin_popcount((zig_msk_seq(a) ^ zig_msk_seq(b)) & ~1u);
        unsigned dc = (unsigned)__builtin_popcount(zig_chip_seq(a) ^ zig_chip_seq(b));
        if (dm < dmin) dmin = dm; if (dc < dmin_chip) dmin_chip = dc;
    }
    printf("мін. відстань Гемінга: чіпи %u, MSK-домен (31 біт) %u → поріг помилок на символ має бути < %u\n", dmin_chip, dmin, dmin / 2);
    /* MSK-відображення з модулятора: символ j між символами 0 → дискримінатор дає m; порівняти з таблицею */
    int map_ok = 1;
    for (unsigned j = 0; j < 16; j++) {
        uint8_t phy[3] = {0x00, (uint8_t)j, 0x00}; /* символи: 0,0, j,0, 0,0 */
        static uint8_t chips[6 * 32]; static float I[8 * 32 * SPC], Q[8 * 32 * SPC];
        unsigned nc = frame_chips(phy, 3, chips), ns = modulate(chips, nc, I, Q, 8 * 32 * SPC);
        /* дискримінатор на самому сигналі (без шуму, без зсуву): знак середньої частоти на кожному чіпі */
        uint32_t m = 0; unsigned first_chip = 2 * 32; /* символ j — третій (чіпи 64..95) */
        for (unsigned c = 0; c < 32; c++) {
            float sum = 0;
            for (unsigned t = 1; t < SPC; t++) { /* усередині чіпа (без країв) */
                unsigned i = (first_chip + c) * SPC + t;
                float re = I[i] * I[i - 1] + Q[i] * Q[i - 1], im = Q[i] * I[i - 1] - I[i] * Q[i - 1];
                sum += atan2f(im, re);
            }
            if (sum > 0) m |= 1u << c;
        }
        uint32_t exp0 = zig_msk_seq(j) | ((zig_chip_seq(j) & 1u) ^ (zig_chip_seq(0) >> 31)); /* попередній чіп — S0[31] */
        int same = m == exp0, inv = m == (exp0 ^ 0xFFFFFFFFu);
        if (!same && !inv) { map_ok = 0; printf("символ %2u: з модулятора %08X, таблиця %08X — НЕ ЗБІГАЄТЬСЯ\n", j, m, exp0); }
        else if (j == 0) printf("MSK-відображення: модулятор дає %s таблиці (полярність %s)\n", same ? "рівно" : "інверсію", same ? "+" : "−");
        (void)ns;
    }
    printf("MSK-відображення для 16 символів: %s\n", map_ok ? "ok" : "ПОМИЛКА"); fails += !map_ok;
    struct { float amp, noise, off; unsigned lead; const char *name; } cases[] = {
        {200, 0, 0, 3000, "чистий сигнал"}, {200, 40, 0, 3000, "SNR ~14 дБ"}, {200, 80, 0, 5000, "SNR ~8 дБ"},
        {200, 120, 0, 777, "SNR ~4,5 дБ"}, {200, 40, 80, 3001, "розстроювання +80 кГц"}, {200, 40, -150, 3002, "розстроювання −150 кГц"},
        {60, 20, 30, 12345, "слабкий, старт 12345"},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        printf("%s: ", cases[i].name);
        int ok = test_once(cases[i].amp, cases[i].noise, cases[i].off, cases[i].lead, 1);
        printf("  → %s\n", ok ? "ok" : "НЕ РОЗКОДОВАНО"); fails += !ok;
    }
    /* хибні спрацювання: лише шум */
    {
        static int16_t ri[36864], rq[36864];
        for (unsigned k = 0; k < 36864; k++) { ri[k] = (int16_t)lrintf(60 * gauss()); rq[k] = (int16_t)lrintf(60 * gauss()); }
        void *scratch = malloc(zig_scratch_bytes(36864)); zig_frame_t f[4];
        int nf = zig_decode(ri, rq, 36864, 3000, f, 4, scratch); free(scratch);
        printf("лише шум: кадрів %d (має бути 0) %s\n", nf, nf == 0 ? "ok" : "ХИБНЕ"); fails += nf != 0;
    }
    printf("--- %s\n", fails ? "Є ПОМИЛКИ" : "усе гаразд");
    return fails != 0;
}
