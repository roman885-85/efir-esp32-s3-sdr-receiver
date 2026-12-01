/* Перевірка ook.c на комп'ютері: слова EV1527 і PT2262 як послідовності імпульсів із тремтінням ±8 % і короткими збоями,
 * повтори, слово без синхропаузи попереду (перше слово), лише шум — без розпізнавань.
 * Збірка: cc -O2 -std=c99 ook_host_test.c ../firmware/main/boards/es3c28p/ook.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../firmware/main/boards/es3c28p/ook.h"

static unsigned rng = 99;
static float frand(void) { rng = rng * 1103515245u + 12345u; return ((rng >> 8) & 0xFFFF) / 65536.0f - 0.5f; }
static uint32_t jit(uint32_t v, float j) { return (uint32_t)(v * (1.0f + 2 * j * frand())); }
static int words_got; static ook_code_t got[16];

static void feed(ook_state_t *s, int lvl, uint32_t dur) { if (ook_feed(s, lvl, dur) && words_got < 16) got[words_got++] = s->last; }
/* слово: 24 біти, потім синхро (1λ + 31λ) */
static void send_word(ook_state_t *s, uint32_t code, uint32_t lam, float j, int glitches) {
    for (int i = 23; i >= 0; i--) {
        int b = (code >> i) & 1;
        feed(s, 1, jit(b ? 3 * lam : lam, j));
        if (glitches && i == 10) { feed(s, 0, 30); feed(s, 1, 25); } /* збій усередині високого */
        feed(s, 0, jit(b ? lam : 3 * lam, j));
    }
    feed(s, 1, jit(lam, j)); feed(s, 0, jit(31 * lam, j));
}
static uint32_t tri_to_code(const char *t) { uint32_t c = 0; for (int i = 0; i < 12; i++) { unsigned p = t[i] == '0' ? 0 : t[i] == '1' ? 3 : 1; c = (c << 2) | p; } return c; }

int main(void) {
    int fails = 0; ook_state_t s;
    ook_init(&s); words_got = 0;
    for (int r = 0; r < 4; r++) send_word(&s, 0xA5C3F1, 350, 0.08f, r == 1);
    feed(&s, 1, 200); feed(&s, 0, 300); /* шум після останнього слова: завершує його синхропаузу */
    printf("EV1527 0xA5C3F1 λ=350 ×4 (з тремтінням і збоєм): слів %d", words_got);
    int ok = words_got == 4; for (int i = 0; i < words_got; i++) { printf(" [%06X λ%u повт%u]", (unsigned)got[i].code, got[i].lambda_us, got[i].repeats); ok = ok && got[i].code == 0xA5C3F1 && got[i].repeats == i + 1 && got[i].lambda_us > 300 && got[i].lambda_us < 400; }
    printf(" → %s\n", ok ? "ok" : "НЕ ТАК"); fails += !ok;

    ook_init(&s); words_got = 0;
    const char *tri = "01F0F1F01F00"; uint32_t code = tri_to_code(tri);
    feed(&s, 0, 50000); /* тиша до першого слова: без синхропаузи попереду */
    for (int r = 0; r < 3; r++) send_word(&s, code, 420, 0.06f, 0);
    feed(&s, 1, 200); feed(&s, 0, 300); /* шум після останнього слова: завершує його синхропаузу */
    printf("PT2262 %s λ=420 ×3: слів %d", tri, words_got);
    ok = words_got == 3; for (int i = 0; i < words_got; i++) { printf(" [%s pt=%u повт%u]", got[i].tri, got[i].valid_pt2262, got[i].repeats); ok = ok && !strcmp(got[i].tri, tri) && got[i].valid_pt2262 && got[i].code == code; }
    printf(" → %s\n", ok ? "ok" : "НЕ ТАК"); fails += !ok;

    ook_init(&s); words_got = 0; /* EV1527 із парою «10» — для PT2262 неприпустима, але код валідний */
    send_word(&s, 0x800001, 300, 0.05f, 0); send_word(&s, 0x800001, 300, 0.05f, 0);
    feed(&s, 1, 200); feed(&s, 0, 300); /* шум після останнього слова: завершує його синхропаузу */
    printf("EV1527 0x800001 (пара 10): слів %d", words_got);
    ok = words_got == 2 && got[0].code == 0x800001 && !got[0].valid_pt2262; printf(" pt2262=%u → %s\n", words_got ? got[0].valid_pt2262 : 9, ok ? "ok" : "НЕ ТАК"); fails += !ok;

    ook_init(&s); words_got = 0; /* шум: випадкові імпульси */
    for (int i = 0; i < 5000; i++) feed(&s, i & 1, (uint32_t)(50 + 2000 * (frand() + 0.5f)));
    printf("лише шум: слів %d (має бути 0), відкинуто %u → %s\n", words_got, (unsigned)s.bad, words_got == 0 ? "ok" : "НЕ ТАК"); fails += words_got != 0;

    ook_init(&s); words_got = 0; /* два різні пульти поспіль */
    send_word(&s, 0x123456, 280, 0.05f, 0); send_word(&s, 0x123456, 280, 0.05f, 0); send_word(&s, 0xFEDCBA, 500, 0.05f, 0);
    feed(&s, 1, 200); feed(&s, 0, 300); /* шум після останнього слова: завершує його синхропаузу */
    printf("два пульти: слів %d", words_got); ok = words_got == 3 && got[1].repeats == 2 && got[2].code == 0xFEDCBA && got[2].repeats == 1;
    for (int i = 0; i < words_got; i++) printf(" [%06X повт%u]", (unsigned)got[i].code, got[i].repeats);
    printf(" → %s\n", ok ? "ok" : "НЕ ТАК"); fails += !ok;
    printf("--- %s\n", fails ? "Є ПОМИЛКИ" : "усе гаразд");
    return fails != 0;
}
