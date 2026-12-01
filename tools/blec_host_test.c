/* Перевірка blec.c на комп'ютері: відтворює тракт плати на записах .cs8 (int8 I,Q, 16 MS/s, гетеродин на 1 МГц нижче каналу):
 * I<<6 як у кільці → зсув сигналу на 0 Гц (у прошивці це +fs/4 при гетеродині на 4 МГц нижче) → перший каскад FIR
 * ring_capture.c (ті самі 32 відводи: трикутник × Кайзер, >>17) → ×8 → blec_sink_feed блоками по 64 → blec_collect.
 * Додатково — стійкість до розстроювання: той самий запис зі зсувом частоти ±50…±250 кГц.
 * blec_host_test файл.cs8 канал [зсув_кГц ...]   (сборка: cc -O2 -std=c99 blec_host_test.c ../firmware/main/boards/es3c28p/blec.c ../firmware/main/boards/es3c28p/ble.c -lm) */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../firmware/main/boards/es3c28p/blec.h"

#define N 16380u
static int16_t taps[32];

static float i0(float x) { float s = 1, t = 1; for (int k = 1; k < 30; k++) { float q = x / (2.0f * k); t *= q * q; s += t; } return s; }
static float tap(unsigned i, unsigned L, float fc) {
    float m = (float)i - 0.5f * (float)(L - 1), x = 2.0f * fc * m;
    float sinc = fabsf(x) < 1e-6f ? 1.0f : sinf((float)M_PI * x) / ((float)M_PI * x);
    float r = 2.0f * m / (float)(L - 1);
    return 2.0f * fc * sinc * i0(5.65f * sqrtf(fmaxf(0.0f, 1.0f - r * r))) / i0(5.65f);
}
static void make_taps(void) { /* точно як fstage_init(8, 32) у ring_capture.c */
    float k[18], h[32] = {0}, sum = 0, fc = 0.5f / 8;
    for (unsigned i = 0; i < 18; i++) k[i] = tap(i, 18, fc);
    for (unsigned t = 0; t < 15; t++) { float tri = (float)(t < 8 ? t + 1 : 15 - t); for (unsigned i = 0; i < 18; i++) h[t + i] += tri * k[i]; }
    for (unsigned i = 0; i < 32; i++) sum += h[i];
    for (unsigned i = 0; i < 32; i++) taps[i] = (int16_t)lrintf(32768.0f * h[i] / sum);
}

static int run_file(const char *path, unsigned chan, float off_hz, int verbose, int *out_slots, int *out_matches) {
    FILE *f = fopen(path, "rb"); if (!f) { perror(path); return -1; }
    static uint8_t mem[64 * 1024];
    blec_state_t *s = blec_init(mem, sizeof(mem));
    int8_t *raw = malloc(N * 2); int16_t *zi = malloc(N * 2), *zq = malloc(N * 2);
    int16_t oi[80], oq[80];
    int total = 0, snaps = 0, slots = 0, matches = 0;
    ble_adv_t pk[64];
    while (fread(raw, 2, N, f) == N) {
        /* запис: сигнал на −1 МГц (конвенція S3); зсув на +1 МГц → 0 Гц, плюс випробувальне розстроювання */
        for (unsigned n = 0; n < N; n++) {
            float x = raw[2 * n] * 256.0f, y = raw[2 * n + 1] * 256.0f; /* int8 → 10 біт → <<6, як у кільці */
            float ph = 2 * (float)M_PI * ((float)(n & 15) / 16.0f - off_hz * (float)n / 16e6f);
            float c = cosf(ph), sn = sinf(ph);
            zi[n] = (int16_t)lrintf(x * c - y * sn); zq[n] = (int16_t)lrintf(x * sn + y * c);
        }
        unsigned no = 0, nout = (N - 32) / 8;
        for (unsigned k = 0; k < nout; k++) {
            int32_t ai = 0, aq = 0;
            for (unsigned t = 0; t < 32; t++) { ai += taps[t] * zi[8 * k + t]; aq += taps[t] * zq[8 * k + t]; }
            oi[no] = (int16_t)(ai >> 17); oq[no] = (int16_t)(aq >> 17);
            if (++no == 64) { blec_sink_feed(s, oi, oq, no); no = 0; }
        }
        if (no) blec_sink_feed(s, oi, oq, no);
        blec_finish(s);
        int offs[64];
        int n = blec_collect(s, chan, pk, 64, offs);
        for (int i = 0; i < n && verbose; i++)
            printf("знімок %3d: %s len=%u %02X:%02X:%02X:%02X:%02X:%02X %s зсув %+d Гц name='%s' company=%04X flags=%d %.1f dBFS\n", snaps,
                   ble_pdu_name(pk[i].pdu_type), pk[i].len, pk[i].addr[5], pk[i].addr[4], pk[i].addr[3], pk[i].addr[2], pk[i].addr[1], pk[i].addr[0],
                   pk[i].txadd ? "random" : "public", offs[i], pk[i].name, pk[i].company, pk[i].flags, pk[i].level_db);
        total += n; slots += (int)s->used; matches += (int)s->matches;
        blec_reset(s); /* знімки не суміжні: між ними розрив, стан збирачів не має сенсу */
        snaps++;
    }
    fclose(f); free(raw); free(zi); free(zq);
    if (out_slots) *out_slots = slots;
    if (out_matches) *out_matches = matches;
    if (verbose) printf("--- %d знімків, слотів (збігів AA) %d, пакетів з вірною CRC: %d\n", snaps, slots, total);
    return total;
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "blec_host_test файл.cs8 канал [зсув_кГц ...]\n"); return 1; }
    make_taps();
    unsigned chan = (unsigned)atoi(argv[2]);
    if (argc == 3) return run_file(argv[1], chan, 0, 1, NULL, NULL) < 0;
    printf("зсув, кГц: пакетів (збігів AA)\n");
    for (int a = 3; a < argc; a++) {
        int sl = 0, m = 0;
        int n = run_file(argv[1], chan, atof(argv[a]) * 1000.0f, 0, &sl, &m);
        printf("%7s: %d (%d)\n", argv[a], n, m);
    }
    return 0;
}
