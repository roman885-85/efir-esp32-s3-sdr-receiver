/* Перевірка ble.c на комп'ютері: читає .cs8 (int8 I,Q з плати, 16 MS/s, знімки по 16380) і друкує пакети. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../firmware/main/boards/es3c28p/ble.h"
int main(int argc, char **argv) {
    if (argc < 3) {fprintf(stderr, "ble_host_test файл.cs8 канал [знімок]\n"); return 1;}
    FILE *f = fopen(argv[1], "rb"); if (!f) {perror("open"); return 1;}
    unsigned chan = (unsigned)atoi(argv[2]), N = argc > 3 ? (unsigned)atoi(argv[3]) : 16380;
    int8_t *buf = malloc(N * 2); int16_t *bi = malloc(N * 2), *bq = malloc(N * 2);
    void *scratch = malloc(ble_scratch_bytes(N));
    int total = 0, snap = 0;
    while (fread(buf, 2, N, f) == N) {
        for (unsigned k = 0; k < N; k++) {bi[k] = buf[2 * k] * 4; bq[k] = buf[2 * k + 1] * 4;} /* 8 → 10 біт */
        ble_adv_t out[8];
        int n = ble_decode(bi, bq, N, chan, out, 8, scratch);
        for (int i = 0; i < n; i++) {
            printf("знімок %3d: %s len=%u %02X:%02X:%02X:%02X:%02X:%02X %s name='%s' company=%04X flags=%d %.1f dBFS\n", snap,
                   ble_pdu_name(out[i].pdu_type), out[i].len, out[i].addr[5], out[i].addr[4], out[i].addr[3], out[i].addr[2],
                   out[i].addr[1], out[i].addr[0], out[i].txadd ? "random" : "public", out[i].name, out[i].company, out[i].flags, out[i].level_db);
        }
        total += n; snap++;
    }
    printf("--- %d знімків, пакетів з вірною CRC: %d\n", snap, total);
    return 0;
}
