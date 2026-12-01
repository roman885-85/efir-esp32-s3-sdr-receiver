/* Перевірка lora24.c на комп'ютері: синтетичні чірпи LoRa (BW 812,5/406,25/1625 кГц, SF7/SF9/SF8, вгору й униз) у шумі,
 * і контролі без чірпів: лише шум, тон, GFSK-подібна пачка (±250 кГц випадково), широкосмугова пачка (Wi-Fi), стрибки
 * частоти (Bluetooth). Знімок 36864 відліків 16 MS/s, конвенція S3 (сигнал вище гетеродина — на від'ємній частоті).
 * Збірка: cc -O2 -std=c99 lora24_host_test.c ../firmware/main/boards/es3c28p/lora24.c -lm */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../firmware/main/boards/es3c28p/lora24.h"

#define N 36864u
#define FS 16e6f
static unsigned rng = 777;
static float frand(void) { rng = rng * 1103515245u + 12345u; return ((rng >> 8) & 0xFFFF) / 65536.0f - 0.5f; }
static float gauss(void) { float s = 0; for (int i = 0; i < 12; i++) s += frand(); return s; }
static int16_t ri[N], rq[N];

static void noise(float sigma) { for (unsigned k = 0; k < N; k++) { ri[k] = (int16_t)lrintf(sigma * gauss()); rq[k] = (int16_t)lrintf(sigma * gauss()); } }
/* додати сигнал s(t) = amp·e^{jφ(t)} на ефірному зсуві f_c (МГц) від гетеродина, у конвенції S3 */
static void add_phasor(unsigned k, float amp, float phase_rad) { ri[k] = (int16_t)(ri[k] + lrintf(amp * cosf(phase_rad))); rq[k] = (int16_t)(rq[k] - lrintf(amp * sinf(phase_rad))); }
static void add_chirps(float fc_mhz, float bw_mhz, int sf, int up, float amp, unsigned start, unsigned nsym) {
    float tsym = powf(2, sf) / (bw_mhz * 1e6f), phase = 0;
    for (unsigned k = start; k < N; k++) {
        float t = (k - start) / FS;
        if (t >= tsym * nsym) break;
        float tt = fmodf(t, tsym), f = fc_mhz * 1e6f + (up ? 1 : -1) * (-bw_mhz * 1e6f / 2 + bw_mhz * 1e6f * tt / tsym);
        phase += 2 * (float)M_PI * f / FS;
        add_phasor(k, amp, phase);
    }
}
static void add_tone(float fc_mhz, float amp) { float ph = 0; for (unsigned k = 0; k < N; k++) { ph += 2 * (float)M_PI * fc_mhz * 1e6f / FS; add_phasor(k, amp, ph); } }
static void add_gfsk(float fc_mhz, float amp, unsigned start, unsigned len) { /* ±250 кГц по 16 відліків на біт */
    float ph = 0; int bit = 1;
    for (unsigned k = start; k < start + len && k < N; k++) { if (((k - start) & 15) == 0) bit = frand() > 0 ? 1 : -1; ph += 2 * (float)M_PI * (fc_mhz * 1e6f + bit * 250e3f) / FS; add_phasor(k, amp, ph); }
}
static void add_wideband(float fc_mhz, float bw_mhz, float amp, unsigned start, unsigned len) { /* шумова пачка смугою bw (Wi-Fi) */
    float ph = 0; static float fi[N], fq[N]; (void)fq;
    for (unsigned k = start; k < start + len && k < N; k++) { float a = amp * gauss() * 0.3f, b = amp * gauss() * 0.3f; /* білий у смузі ±bw/2 — груба модель: фільтр бігучим середнім */
        fi[k] = a; (void)b; }
    unsigned m = (unsigned)(FS / (bw_mhz * 1e6f)); if (m < 1) m = 1;
    for (unsigned k = start; k < start + len && k < N; k++) { float s = 0; for (unsigned j = 0; j < m && k + j < N; j++) s += fi[k + j]; ph += 2 * (float)M_PI * fc_mhz * 1e6f / FS; add_phasor(k, s, ph); }
}
static void add_hops(float amp) { /* Bluetooth: 625 мкс на частоті, стрибок */
    float ph = 0; float f = 0;
    for (unsigned k = 0; k < N; k++) { if (k % 10000 == 0) f = (frand() * 60.0f) * 1e5f; ph += 2 * (float)M_PI * f / FS; if ((k / 10000) % 2 == 0) add_phasor(k, amp, ph); }
}

static int run(const char *name, int expect, float exp_slope_sign, float exp_bw, int exp_sf) {
    void *scratch = malloc(lora24_scratch_bytes(N));
    lora24_det_t d[8];
    int n = lora24_detect(ri, rq, N, d, 8, scratch);
    free(scratch);
    int ok = expect ? 0 : (n == 0);
    printf("%s: знайдено %d\n", name, n);
    for (int i = 0; i < n; i++) {
        printf("  %.2f…%.2f МГц, нахил %+.2f МГц/мс, BW %.3f МГц (штатна %.1f кГц), Tsym %.0f мкс, SF %d, %u зрізів від %u мкс, SNR %.0f дБ, відрізків %u\n",
               d[i].f_lo_mhz, d[i].f_hi_mhz, d[i].slope_mhz_ms, d[i].bw_mhz, lora24_nearest_bw_khz(d[i].bw_mhz > 0 ? d[i].bw_mhz : d[i].f_hi_mhz - d[i].f_lo_mhz),
               d[i].tsym_us, d[i].sf, d[i].slices, d[i].t0_us, d[i].snr_db, d[i].segments);
        if (expect && d[i].slope_mhz_ms * exp_slope_sign > 0 && (exp_bw <= 0 || fabsf(lora24_nearest_bw_khz(d[i].bw_mhz) - exp_bw) < 1) && (exp_sf <= 0 || d[i].sf == exp_sf)) ok = 1;
    }
    printf("  → %s\n", ok ? "ok" : "НЕ ТАК");
    return !ok;
}

int main(void) {
    int fails = 0;
    noise(20); add_chirps(2.0f, 0.8125f, 7, 1, 300, 1000, 20); fails += run("угору BW812 SF7 на +2 МГц, SNR високий", 1, +1, 812.5f, 7);
    noise(60); add_chirps(-3.0f, 0.8125f, 7, 1, 150, 4000, 20); fails += run("угору BW812 SF7 на −3 МГц, SNR ~8 дБ", 1, +1, 812.5f, 7);
    noise(20); add_chirps(1.0f, 0.8125f, 9, 1, 300, 0, 5); fails += run("угору BW812 SF9 (3,6 символу)", 1, +1, 812.5f, 9);
    noise(20); add_chirps(-1.5f, 0.40625f, 7, 1, 300, 2000, 20); fails += run("угору BW406 SF7", 1, +1, 406.25f, 7);
    noise(20); add_chirps(4.0f, 1.625f, 8, 0, 300, 500, 20); fails += run("униз BW1625 SF8", 1, -1, 1625.0f, 8);
    noise(20); add_chirps(0.5f, 0.8125f, 11, 1, 300, 0, 1); fails += run("угору BW812 SF11 (частина символу, без перепаду)", 1, +1, 0, 0);
    noise(40); fails += run("лише шум", 0, 0, 0, 0);
    noise(20); add_tone(2.5f, 300); fails += run("тон", 0, 0, 0, 0);
    noise(20); add_gfsk(-2.0f, 300, 3000, 10000); fails += run("GFSK-пачка (BLE)", 0, 0, 0, 0);
    noise(20); add_wideband(0.0f, 16.0f, 300, 2000, 20000); fails += run("широкосмугова пачка (Wi-Fi)", 0, 0, 0, 0);
    noise(20); add_hops(300); fails += run("стрибки частоти (Bluetooth)", 0, 0, 0, 0);
    printf("--- %s\n", fails ? "Є ПОМИЛКИ" : "усе гаразд");
    return fails != 0;
}
