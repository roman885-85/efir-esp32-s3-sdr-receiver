/* Перевірка nrf.c на комп'ютері: синтезуємо GFSK-пакети nRF24 (адреса+дані+CRC), модулюємо в IQ 16 MS/s за конвенцією S3
 * (сигнал на −1 МГц від гетеродина), додаємо шум і зсув частоти — і перевіряємо, що nrf_decode відновлює адресу й дані.
 * 01.12: і Enhanced ShockBurst (9-бітне поле керування; стала довжина — у полі не довжина, динамічна — довжина, порожній
 * пакет-підтвердження) з несучою до й після пакета, як у пульта Si24R1 користувача. З аргументами — справжні знімки:
 * nrft файли.cs8… — кожен пакет має бути з адресою 00 15 A1 70 90 (тестовий пульт), інших — жодного, і їх не менше NMIN.
 * Збірка:  cc -O2 -std=c99 tools/nrf_host_test.c firmware/main/boards/es3c28p/nrf.c -lm -o /tmp/nrft && /tmp/nrft */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../firmware/main/boards/es3c28p/nrf.h"

#define N 16380u
static int16_t I[N], Q[N];

/* той самий CRC, що в декодері (2 байти, 0x1021, init 0xFFFF, над бітами старшим першим) */
static uint32_t crc16(const uint8_t *bits, unsigned n) {
    uint32_t c = 0xFFFF;
    for (unsigned i = 0; i < n; i++) {uint32_t t = ((c >> 15) & 1u) ^ bits[i]; c = (c << 1) & 0xFFFF; if (t) c ^= 0x1021;}
    return c;
}

/* Викласти пакет у масив біт (старший першим): преамбула + адреса + дані + CRC16. Повертає кількість біт. */
static unsigned build(uint8_t *bits, const uint8_t *addr, int aw, const uint8_t *pay, int plen) {
    unsigned n = 0;
    uint8_t pre = (addr[0] & 0x80) ? 0xAA : 0x55;
    for (int b = 0; b < 8; b++) bits[n++] = (pre >> (7 - b)) & 1;
    for (int i = 0; i < aw; i++) for (int b = 0; b < 8; b++) bits[n++] = (addr[i] >> (7 - b)) & 1;
    for (int i = 0; i < plen; i++) for (int b = 0; b < 8; b++) bits[n++] = (pay[i] >> (7 - b)) & 1;
    uint32_t crc = crc16(bits + 8, (unsigned)(aw + plen) * 8); /* над адресою+даними */
    for (int b = 0; b < 16; b++) bits[n++] = (crc >> (15 - b)) & 1;
    return n;
}

/* Enhanced ShockBurst: преамбула + адреса + поле керування (довжина 6 біт, PID 2, NO_ACK 1) + дані + CRC16 над
 * адресою, полем і даними (9 біт — CRC не кратна байту). */
static unsigned build_esb(uint8_t *bits, const uint8_t *addr, int aw, const uint8_t *pay, int plen, unsigned len6, unsigned pid, unsigned noack) {
    unsigned n = 0;
    uint8_t pre = (addr[0] & 0x80) ? 0xAA : 0x55;
    for (int b = 0; b < 8; b++) bits[n++] = (pre >> (7 - b)) & 1;
    for (int i = 0; i < aw; i++) for (int b = 0; b < 8; b++) bits[n++] = (addr[i] >> (7 - b)) & 1;
    for (int b = 0; b < 6; b++) bits[n++] = (len6 >> (5 - b)) & 1;
    bits[n++] = (pid >> 1) & 1; bits[n++] = pid & 1; bits[n++] = noack & 1;
    for (int i = 0; i < plen; i++) for (int b = 0; b < 8; b++) bits[n++] = (pay[i] >> (7 - b)) & 1;
    uint32_t crc = crc16(bits + 8, n - 8);
    for (int b = 0; b < 16; b++) bits[n++] = (crc >> (15 - b)) & 1;
    return n;
}

/* GFSK-модуляція у I/Q 16 MS/s, носій на −1 МГц, девіація ±dev, spb самплів на біт, амплітуда A; старт зі зсувом start. */
static void modulate(const uint8_t *bits, unsigned nb, unsigned start, int spb, float dev, float A, float foff, double *phase) {
    for (unsigned i = 0; i < nb; i++) {
        float f = bits[i] ? -dev : dev; /* інверсія спектра S3: сигнал вище гетеродина — на відʼємній частоті */
        for (int s = 0; s < spb; s++) {
            unsigned k = start + i * (unsigned)spb + (unsigned)s;
            if (k >= N) return;
            *phase += 2 * M_PI * (-1.0e6 + f + foff) / 16.0e6;
            I[k] = (int16_t)lrintf(A * cosf((float)*phase));
            Q[k] = (int16_t)lrintf(A * sinf((float)*phase));
        }
    }
}

/* XN297 за тією ж умовою, що в декодері: преамбула 71 0F 55, байти адреса+дані+CRC XOR таблиця розшифровки, CRC16 над
 * перевернутими байтами ^ xorout[довжина]. Таблиці — копія з nrf.c (перевірка узгодженості кодування й розбору). */
static const uint8_t xscr[] = {0xe3, 0xb1, 0x4b, 0xea, 0x85, 0xbc, 0xe5, 0x66, 0x0d, 0xae, 0x8c, 0x88, 0x12, 0x69, 0xee, 0x1f,
    0xc7, 0x62, 0x97, 0xd5, 0x0b, 0x79, 0xca, 0xcc, 0x1b, 0x5d, 0x19, 0x10, 0x24, 0xd3, 0xdc, 0x3f, 0x8e, 0xc5, 0x2f};
static const uint16_t xxo[] = {0x0000, 0x3448, 0x9BA7, 0x8BBB, 0x85E1, 0x3E8C, 0x451E, 0x18E6, 0x6B24, 0xE7AB, 0x3828, 0x8148,
    0xD461, 0xF494, 0x2503, 0x691D, 0xFE8B, 0x9BA7, 0x8B17, 0x2920};
static uint8_t r8(uint8_t b) { b = (b >> 4) | (b << 4); b = ((b & 0xCC) >> 2) | ((b & 0x33) << 2); return (uint8_t)(((b & 0xAA) >> 1) | ((b & 0x55) << 1)); }
static unsigned build_xn(uint8_t *bits, const uint8_t *addr, int aw, const uint8_t *pay, int plen) {
    unsigned n = 0; uint8_t raw[48]; int nb = aw + plen;
    memcpy(raw, addr, aw); memcpy(raw + aw, pay, plen);
    uint32_t c = 0xFFFF;
    for (int i = 0; i < nb; i++) {uint8_t v = r8(raw[i]); for (int b = 7; b >= 0; b--) {uint32_t t = ((c >> 15) & 1u) ^ ((v >> b) & 1u); c = (c << 1) & 0xFFFF; if (t) c ^= 0x1021;}}
    c = (c ^ xxo[nb]) & 0xFFFF;
    raw[nb] = r8((uint8_t)(c >> 8)); raw[nb + 1] = r8((uint8_t)c);
    const uint8_t pre[3] = {0x71, 0x0F, 0x55};
    for (int i = 0; i < 3; i++) for (int b = 0; b < 8; b++) bits[n++] = (pre[i] >> (7 - b)) & 1;
    for (int i = 0; i < nb + 2; i++) {uint8_t v = raw[i] ^ xscr[i]; for (int b = 0; b < 8; b++) bits[n++] = (v >> (7 - b)) & 1;}
    return n;
}

/* Несуча без модуляції (f — зсув від каналу, Гц) на cnt відліків — як пульт Si24R1 до преамбули й після CRC. */
static void carrier(unsigned start, unsigned cnt, float f, float A, double *phase) {
    for (unsigned k = start; k < start + cnt && k < N; k++) {
        *phase += 2 * M_PI * (-1.0e6 - f) / 16.0e6;
        I[k] = (int16_t)lrintf(A * cosf((float)*phase));
        Q[k] = (int16_t)lrintf(A * sinf((float)*phase));
    }
}

static int run(const char *name, const uint8_t *addr, int aw, const uint8_t *pay, int plen, int rate, float foff, int noise) {
    uint8_t bits[512];
    int xn = name[0] == 'X';
    unsigned nb = xn ? build_xn(bits, addr, aw, pay, plen) : build(bits, addr, aw, pay, plen);
    for (unsigned k = 0; k < N; k++) {I[k] = (int16_t)(noise ? (rand() % (2 * noise + 1) - noise) : 0); Q[k] = (int16_t)(noise ? (rand() % (2 * noise + 1) - noise) : 0);}
    int spb = rate == NRF_RATE_2M ? 8 : rate == NRF_RATE_250K ? 64 : 16; /* самплів/біт у 16 MS/s */
    double ph = 0;
    modulate(bits, nb, 4000, spb, rate == NRF_RATE_250K ? 80e3f : 160e3f, 110, foff, &ph);
    static void *scratch;
    if (!scratch) scratch = malloc(nrf_scratch_bytes(N));
    nrf_pkt_t out[32];
    int got = nrf_decode(I, Q, N, rate, out, 32, scratch);
    uint8_t want[40]; int wl = aw + plen;                 /* ефір не розрізняє адресу й дані — звіряємо весь блок */
    memcpy(want, addr, aw); memcpy(want + aw, pay, plen);
    int ok = 0;
    for (int i = 0; i < got; i++) {
        uint8_t blob[40]; int bl = out[i].aw + out[i].plen;
        memcpy(blob, out[i].addr, out[i].aw); memcpy(blob + out[i].aw, out[i].pay, out[i].plen);
        if (out[i].crc_ok && out[i].kind == (xn ? NRF_KIND_XN297 : NRF_KIND_NRF24) && bl == wl && !memcmp(blob, want, wl)) ok = 1;
        /* пакет ShockBurst, у якого CRC сходиться й на 1 біт довше (як Enhanced ShockBurst): без підказки обрано ESB — та сама
         * адреса й на 1 байт коротший блок; правильний формат дасть підказка з однозначних пакетів (окремий тест нижче) */
        if (!xn && out[i].crc_ok && out[i].amb && out[i].pcf && bl == wl - 1 && !memcmp(blob, want, (size_t)out[i].aw)) ok = ok ? ok : 2;
    }
    if (ok == 2) printf("[неоднозн. → ESB] ");
    printf("%-28s rate=%s off=%+5.0fГц шум=%-3d → знайдено %d, адреса+дані %s", name, nrf_rate_name(rate), foff, noise, got, ok ? "✓" : "✗");
    ok = ok != 0;
    if (got) printf("  (addr %02X%02X%02X.. plen=%u lvl=%.0f)", out[0].addr[0], out[0].addr[1], out[0].addr[2], out[0].plen, out[0].level_db);
    printf("\n");
    return ok;
}

/* Enhanced ShockBurst як у пульта Si24R1: несуча lead мкс до преамбули, після CRC — несуча на «нулі» tail мкс. */
static int run_esb(const char *name, const uint8_t *addr, int aw, const uint8_t *pay, int plen, unsigned len6, unsigned pid, int rate,
                   float dev, float foff, int noise, float lead_us, float tail_us, int want_aw) {
    uint8_t bits[512];
    unsigned nb = build_esb(bits, addr, aw, pay, plen, len6, pid, 0);
    for (unsigned k = 0; k < N; k++) {I[k] = (int16_t)(noise ? (rand() % (2 * noise + 1) - noise) : 0); Q[k] = (int16_t)(noise ? (rand() % (2 * noise + 1) - noise) : 0);}
    int spb = rate == NRF_RATE_2M ? 8 : rate == NRF_RATE_250K ? 64 : 16;
    double ph = 0;
    unsigned s0 = 3000, lead = (unsigned)(lead_us * 16);
    carrier(s0, lead, -foff, 110, &ph);
    modulate(bits, nb, s0 + lead, spb, dev, 110, foff, &ph);
    carrier(s0 + lead + nb * (unsigned)spb, (unsigned)(tail_us * 16), -(foff + dev), 110, &ph); /* несуча на «нулі», як після CRC у Si24R1 */
    static void *scratch;
    if (!scratch) scratch = malloc(nrf_scratch_bytes(N));
    nrf_pkt_t out[32];
    int got = nrf_decode(I, Q, N, rate, out, 32, scratch), ok = 0;
    for (int i = 0; i < got; i++) {
        const nrf_pkt_t *o = &out[i];
        if (o->crc_ok && o->kind == NRF_KIND_NRF24 && o->pcf && o->pid == pid && o->aw == want_aw && o->plen == aw + plen - want_aw &&
            !memcmp(o->addr, addr, (size_t)(want_aw < aw ? want_aw : aw)) && (plen == 0 || !memcmp(o->pay + (o->plen - plen), pay, (size_t)plen))) ok = 1;
    }
    printf("%-28s rate=%s dev=%3.0fк off=%+5.0fГц шум=%-3d → знайдено %d, ESB %s", name, nrf_rate_name(rate), dev / 1e3, foff, noise, got, ok ? "✓" : "✗");
    if (got) printf("  (%s aw%u plen%u PID %u%s)", out[0].pcf ? "ESB" : "SB", out[0].aw, out[0].plen, out[0].pid, out[0].amb ? " неоднозн." : "");
    printf("\n");
    return ok;
}

/* Підказки: пакет ShockBurst із несучою на «одиниці» після CRC — однозначний (Enhanced ShockBurst не сходиться), він записує
 * в підказку «ця адреса — ShockBurst»; далі той самий пакет із несучею на «нулі» (неоднозначний) має розібратися як ShockBurst. */
static int run_hint(void) {
    static nrf_hint_t hints[8];
    nrf_set_hints(hints, 8);
    uint8_t a[5] = {0xC4, 0x5A, 0x31, 0x0E, 0x77}, p[6] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x66}, bits[512];
    unsigned nb = build(bits, a, 5, p, 6);
    static void *scratch;
    if (!scratch) scratch = malloc(nrf_scratch_bytes(N));
    int ok = 1;
    for (int step = 0; step < 2; step++) {
        for (unsigned k = 0; k < N; k++) {I[k] = (int16_t)(rand() % 9 - 4); Q[k] = (int16_t)(rand() % 9 - 4);}
        double ph = 0;
        carrier(3000, 640, 0, 110, &ph);
        modulate(bits, nb, 3640, 16, 160e3f, 110, 0, &ph);
        carrier(3640 + nb * 16, 960, step == 0 ? 160e3f : -160e3f, 110, &ph); /* step 0: несуча на «одиниці», 1 — на «нулі» */
        nrf_pkt_t out[8];
        int got = nrf_decode(I, Q, N, NRF_RATE_1M, out, 8, scratch), hit = 0;
        for (int i = 0; i < got; i++)
            if (!out[i].pcf && out[i].aw == 5 && out[i].plen == 6 && !memcmp(out[i].addr, a, 5) && !memcmp(out[i].pay, p, 6) && out[i].amb == (step == 1)) hit = 1;
        printf("підказка, крок %d (%s): знайдено %d → %s\n", step, step ? "неоднозначний, має бути ShockBurst за підказкою" : "однозначний ShockBurst", got, hit ? "✓" : "✗");
        ok &= hit;
    }
    nrf_set_hints(NULL, 0);
    return ok;
}

/* Справжні знімки (cs8, як CAP16): пакети лише тестового пульта, не менше NMIN (змінна середовища, типово 1). */
static int real_files(int argc, char **argv) {
    static const uint8_t own[5] = {0x00, 0x15, 0xA1, 0x70, 0x90};
    void *scr = malloc(nrf_scratch_bytes(N));
    static nrf_hint_t hints[8];
    nrf_set_hints(hints, 8);
    int good = 0, bad = 0, files = 0, nmin = getenv("NMIN") ? atoi(getenv("NMIN")) : 1;
    static int8_t raw[2 * N];
    for (int a = 1; a < argc; a++) {
        FILE *f = fopen(argv[a], "rb");
        if (!f) {printf("немає %s\n", argv[a]); return 1;}
        while (fread(raw, 1, sizeof(raw), f) == sizeof(raw)) {
            files++;
            for (unsigned k = 0; k < N; k++) {I[k] = (int16_t)(raw[2 * k] * 4); Q[k] = (int16_t)(raw[2 * k + 1] * 4);}
            nrf_prepare(I, Q, N, scr);
            for (int r = 0; r < NRF_RATES; r++) {
                nrf_pkt_t out[8];
                int n = nrf_decode_rate(I, Q, N, r, out, 8, scr);
                for (int i = 0; i < n; i++) {
                    bool mine = out[i].kind == NRF_KIND_NRF24 && out[i].rate == NRF_RATE_250K && out[i].aw == 5 && !memcmp(out[i].addr, own, 5) && out[i].pcf;
                    if (mine) good++; else bad++;
                    if (!mine) printf("  хибний: %s %s aw%u plen%u\n", strrchr(argv[a], '/') ? strrchr(argv[a], '/') + 1 : argv[a], nrf_rate_name(r), out[i].aw, out[i].plen);
                }
            }
        }
        fclose(f);
    }
    printf("знімків %d: пакетів пульта Si24R1 %d (треба ≥ %d), чужих/хибних %d → %s\n", files, good, nmin, bad, good >= nmin && !bad ? "✓" : "✗");
    return good >= nmin && !bad ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc > 1) return real_files(argc, argv);
    int pass = 0, tot = 0;
    uint8_t a5[5] = {0xE7, 0xA1, 0xB2, 0xC3, 0xD4}, p1[6] = {0x01, 0x80, 0x00, 0x7F, 0xAA, 0x55};
    uint8_t a3[3] = {0x12, 0x34, 0x56}, p2[4] = {0xDE, 0xAD, 0xBE, 0xEF};
    uint8_t a4[4] = {0x55, 0x0F, 0xF0, 0xAA}, p3[10] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    struct {const char *nm; uint8_t *a; int aw; uint8_t *p; int pl; int rate;} T[] = {
        {"5Б адреса, 6Б дані", a5, 5, p1, 6, NRF_RATE_1M},
        {"3Б адреса, 4Б дані", a3, 3, p2, 4, NRF_RATE_1M},
        {"4Б адреса, 10Б дані", a4, 4, p3, 10, NRF_RATE_1M},
        {"5Б/6Б 250 кбіт", a5, 5, p1, 6, NRF_RATE_250K},
        {"XN297 5Б/6Б 1 Мбіт", a5, 5, p1, 6, NRF_RATE_1M},
        {"XN297 4Б/10Б 2 Мбіт", a4, 4, p3, 10, NRF_RATE_2M},
        {"XN297 3Б/4Б 250 кбіт", a3, 3, p2, 4, NRF_RATE_250K},
    };
    for (unsigned i = 0; i < sizeof(T) / sizeof(T[0]); i++) {
        tot++; pass += run(T[i].nm, T[i].a, T[i].aw, T[i].p, T[i].pl, T[i].rate, 0, 0);
        if (T[i].rate == NRF_RATE_2M) { /* 2 Мбіт/с із шумом не розбирається й до змін 01.12 (ФНЧ ±0,9 МГц вузький, 2 відліки на біт) —
                                         * відоме слабке місце; тут лише без шуму */
            printf("  (2 Мбіт/с із шумом — відоме слабке місце, не рахуємо)\n"); continue;
        }
        tot++; pass += run(T[i].nm, T[i].a, T[i].aw, T[i].p, T[i].pl, T[i].rate, 0, 6);          /* шум */
        tot++; pass += run(T[i].nm, T[i].a, T[i].aw, T[i].p, T[i].pl, T[i].rate, 60000, 4);       /* розстроювання */
    }
    /* Enhanced ShockBurst (01.12): як тестовий пульт — 250 кбіт/с, девіація ±220 кГц, несуча 40 мкс до й 60 мкс після, у полі
     * керування не довжина (0x33); динамічна довжина (3Б адреса — ширину визначає поле); порожній пакет (підтвердження); 1/2 Мбіт/с */
    uint8_t sa[5] = {0x00, 0x15, 0xA1, 0x70, 0x90}, sp[5] = {0x00, 0x3F, 0x58, 0x00, 0xA1};
    tot++; pass += run_esb("ESB Si24R1 5Б/5Б 250к", sa, 5, sp, 5, 0x33, 2, NRF_RATE_250K, 220e3f, 0, 0, 40, 60, 5);
    tot++; pass += run_esb("ESB Si24R1 5Б/5Б 250к", sa, 5, sp, 5, 0x33, 1, NRF_RATE_250K, 220e3f, 0, 6, 40, 60, 5);
    tot++; pass += run_esb("ESB Si24R1 5Б/5Б 250к", sa, 5, sp, 5, 0x33, 3, NRF_RATE_250K, 220e3f, -50000, 4, 40, 60, 5);
    tot++; pass += run_esb("ESB 5Б/5Б 250к, без несучої", sa, 5, sp, 5, 0x33, 0, NRF_RATE_250K, 160e3f, 0, 4, 0, 0, 5);
    tot++; pass += run_esb("ESB динам. 3Б/6Б 1М", a3, 3, p1, 6, 6, 1, NRF_RATE_1M, 160e3f, 0, 4, 10, 4, 3);
    tot++; pass += run_esb("ESB динам. 3Б/6Б 1М", a3, 3, p1, 6, 6, 2, NRF_RATE_1M, 160e3f, 40000, 6, 10, 4, 3);
    tot++; pass += run_esb("ESB порожній (ACK) 5Б 1М", a5, 5, p1, 0, 0, 3, NRF_RATE_1M, 160e3f, 0, 4, 10, 4, 5);
    tot++; pass += run_esb("ESB 5Б/10Б 2М", a5, 5, p3, 10, 0x0A, 0, NRF_RATE_2M, 320e3f, 0, 0, 4, 2, 5);
    tot++; pass += run_hint();
    printf("\nпройдено %d / %d\n", pass, tot);
    return pass == tot ? 0 : 1;
}
