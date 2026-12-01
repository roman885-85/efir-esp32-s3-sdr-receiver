/* Декодер пультів 2,4 ГГц (nRF24L01+ і сумісні, XN297): див. nrf.h. Тракт — як у ble.c (зсув на −1 МГц, ФНЧ ±0,9 МГц,
 * децимація ×4 до 4 MS/s, частотний дискримінатор), далі пошук преамбули й перебір рамки ShockBurst / Enhanced
 * ShockBurst / XN297. */
#include "nrf.h"
#include <math.h>
#include <string.h>

#define FS 16000000.0f
#define DEC 4                 /* 16 → 4 MS/s */
#define TAPS 32
#define MAXBYTES 48           /* скільки байтів розбираємо після преамбули */

static float lpf[TAPS], mix_c[16], mix_s[16];
static bool tables_ready;
static void make_tables(void) {
    float sum = 0, fc = 0.9e6f / FS;
    for (int k = 0; k < TAPS; k++) {
        float x = k - (TAPS - 1) / 2.0f;
        float s = x == 0 ? 2 * fc : sinf(2 * (float)M_PI * fc * x) / ((float)M_PI * x);
        lpf[k] = s * (0.54f - 0.46f * cosf(2 * (float)M_PI * k / (TAPS - 1)));
        sum += lpf[k];
    }
    for (int k = 0; k < TAPS; k++) lpf[k] /= sum;
    for (int k = 0; k < 16; k++) {mix_c[k] = cosf(-2 * (float)M_PI * k / 16); mix_s[k] = sinf(-2 * (float)M_PI * k / 16);}
    tables_ready = true;
}

/* самплів на біт у площині 4 MS/s: 1 Мбіт/с → 4, 2 Мбіт/с → 2, 250 кбіт/с → 16 */
static int spb_of(int rate) { return rate == NRF_RATE_2M ? 2 : rate == NRF_RATE_250K ? 16 : 4; }
const char *nrf_rate_name(int rate) { return rate == NRF_RATE_2M ? "2 Mbit/s" : rate == NRF_RATE_250K ? "250 kbit/s" : "1 Mbit/s"; }

unsigned nrf_scratch_bytes(unsigned n) {
    unsigned m = n / DEC, vb = m / 2 + 2;
    return m * 4 * sizeof(float) + vb * 2 * sizeof(float) + (m + 8); /* I,Q,дискримінатор, енергія; частота й потужність по бітах; біти */
}

/* Підказки формату (див. nrf.h): ключ — перші 3 байти блоку (початок адреси, однаковий в обох розборах) і швидкість. */
static nrf_hint_t *hints;
static int nhints;
void nrf_set_hints(nrf_hint_t *h, int n) { hints = h; nhints = h ? n : 0; if (h) memset(h, 0, (size_t)n * sizeof(*h)); }
static nrf_hint_t *hint_find(const uint8_t *key, int rate, bool make) {
    nrf_hint_t *lru = NULL;
    for (int i = 0; i < nhints; i++) {
        nrf_hint_t *h = &hints[i];
        if (h->used && h->rate == rate && !memcmp(h->key, key, 3)) return h;
        if (!lru || !h->used || (lru->used && h->used < lru->used)) lru = h;
    }
    if (!make || !lru) return NULL;
    memset(lru, 0, sizeof(*lru)); memcpy(lru->key, key, 3); lru->rate = (uint8_t)rate;
    return lru;
}
static uint8_t hint_clock = 1;

/* XN297: фіксована послідовність розшифровки (проєкт deviation), байт i адреси+даних XOR-иться з table[i]. */
static const uint8_t xn297_scr[] = {
    0xe3, 0xb1, 0x4b, 0xea, 0x85, 0xbc, 0xe5, 0x66, 0x0d, 0xae, 0x8c, 0x88, 0x12, 0x69, 0xee, 0x1f,
    0xc7, 0x62, 0x97, 0xd5, 0x0b, 0x79, 0xca, 0xcc, 0x1b, 0x5d, 0x19, 0x10, 0x24, 0xd3, 0xdc, 0x3f,
    0x8e, 0xc5, 0x2f};
/* XN297: xorout CRC16 за довжиною (адреса+дані), байтів. Проєкт deviation; для 3..9 Б вистачає. */
static const uint16_t xn297_xorout[] = {
    0x0000, 0x3448, 0x9BA7, 0x8BBB, 0x85E1, 0x3E8C, 0x451E, 0x18E6, 0x6B24, 0xE7AB, 0x3828, 0x8148,
    0xD461, 0xF494, 0x2503, 0x691D, 0xFE8B, 0x9BA7, 0x8B17, 0x2920};

static uint8_t rev8(uint8_t b) { b = (b >> 4) | (b << 4); b = ((b & 0xCC) >> 2) | ((b & 0x33) << 2); return (uint8_t)(((b & 0xAA) >> 1) | ((b & 0x55) << 1)); }

/* Зібрати байт зі старшого біта. */
static uint8_t byte_msb(const uint8_t *bits, unsigned s) {
    uint8_t v = 0;
    for (int b = 0; b < 8; b++) v |= (uint8_t)(bits[s + b] << (7 - b));
    return v;
}

/* Спроба оформити кадр nRF24 від біта start (bits[0..nb)). be — довжина пачки від start (біт), tail — скільки біт
 * спаду несучої може йти після CRC. L — біт під CRC-16: ShockBurst — адреса + дані (L = 8k), Enhanced ShockBurst — адреса +
 * 9 біт поля керування + дані (L = 8k + 1).
 * Де кінчається кадр: CRC, що зійшлась на L бітах, «сходиться» й на L+1, L+2…, доки після неї йдуть нулі, і з імовірністю ½
 * на L−1 — збіги йдуть ланцюжком. Справжній кадр — перший збіг ланцюжка з допустимою довжиною (і, можливо, наступний —
 * пара ShockBurst/Enhanced ShockBurst, див. nrf.h). Приймаємо його, коли після CRC пачка кінчається (не далі +2 біти, не
 * раніше ніж за tail біт до краю) або до самого кінця пачки біти однакові — несуча без даних (тестовий пульт Si24R1 після
 * CRC тримає несучу на «нулі» ще ≥ 40 мкс — правило «лише на краю пачки» брало хибну довжину з ланцюжка). Не досить
 * «кілька однакових біт після CRC»: на 2 Мбіт/с повільний сигнал 250 кбіт/с — це серії по 8 однакових біт, і випадкова CRC
 * приймалась (знайдено на знімку 01.12); до кінця пачки — інша річ. */
static bool frame_nrf24(const uint8_t *bits, unsigned nb, unsigned start, unsigned be, unsigned tail, int rate, nrf_pkt_t *o) {
    if (start + 32 + 16 > nb || !start) return false;
    if (bits[start] == bits[start - 1]) return false; /* преамбула 0x55/0xAA така, що перший біт адреси продовжує чергування */
    unsigned Lmax = nb - start - 16;
    if (Lmax > 5 * 8 + 9 + 32 * 8) Lmax = 5 * 8 + 9 + 32 * 8;
    int Ls = -1, Le = -1;                     /* ShockBurst / Enhanced ShockBurst */
    uint32_t crc = 0xFFFF, rx = 0;
    for (int i = 1; i < 16; i++) rx = (rx << 1) | bits[start + i]; /* 16 біт після тіла довжини L — ковзне вікно */
    bool prev = false;                         /* збіг на L−1: ланцюжок триває */
    bool chain_valid = false;                  /* у цьому ланцюжку вже був збіг допустимої довжини */
    for (unsigned L = 1; L <= Lmax; L++) {
        uint32_t t = ((crc >> 15) & 1u) ^ bits[start + L - 1]; crc = (crc << 1) & 0xFFFF; if (t) crc ^= 0x1021;
        rx = ((rx << 1) | bits[start + L + 15]) & 0xFFFF;
        if (L < 24) continue;
        bool hit = rx == crc;
        if (!hit) {prev = false; chain_valid = false; continue;}
        if (!prev) chain_valid = false;
        prev = true;
        unsigned r = L & 7;
        bool okl = r == 0 ? (L >= 32 && L <= 37 * 8) : r == 1 ? (L >= 33 && L <= 5 * 8 + 9 + 32 * 8) : false;
        if (!okl) continue;
        if (chain_valid) { /* другий допустимий у тому самому ланцюжку — лише сусід першого (пара форматів) */
            if (r == 1 && Ls == (int)L - 1 && Le < 0) Le = (int)L;
            continue;
        }
        chain_valid = true;
        unsigned end = L + 16;                 /* кінець кадру від start */
        bool edge = end <= be + 2 && end + tail >= be;
        bool carrier = false;
        if (!edge && end + tail <= be && be <= nb - start) { /* до кінця пачки біти однакові: несуча без даних */
            carrier = true;
            for (unsigned i = end + 1; i < be && carrier; i++) if (bits[start + i] != bits[start + end]) carrier = false;
        }
        if (!edge && !carrier) continue;
        if (r == 0) Ls = (int)L; else Le = (int)L;
        break;                                 /* перший прийнятий кадр; пару (L+1) ще перевіримо нижче */
    }
    if (Ls >= 0 && Le < 0) { /* чи сходиться й Enhanced ShockBurst на L+1 (пара форматів одного пакета) */
        unsigned L = (unsigned)Ls + 1;
        if (L <= Lmax) {
            uint32_t c2 = 0xFFFF, rx = 0;
            for (unsigned i = 0; i < L; i++) {uint32_t t = ((c2 >> 15) & 1u) ^ bits[start + i]; c2 = (c2 << 1) & 0xFFFF; if (t) c2 ^= 0x1021;}
            for (int i = 0; i < 16; i++) rx = (rx << 1) | bits[start + L + i];
            if (rx == c2) Le = (int)L;
        }
    }
    if (Ls < 0 && Le < 0) return false;
    uint8_t key[3];
    for (int b = 0; b < 3; b++) key[b] = byte_msb(bits, start + (unsigned)b * 8);
    bool amb = Ls >= 0 && Le >= 0, esb = Le >= 0;
    if (amb) { /* обидва — як ця адреса вже показала однозначно; без підказки — Enhanced ShockBurst (типовий режим чипа) */
        nrf_hint_t *h = hint_find(key, rate, false);
        esb = !h || h->vote >= 0;
        if (h) h->used = ++hint_clock ? hint_clock : (hint_clock = 1);
    } else {
        nrf_hint_t *h = hint_find(key, rate, true);
        if (h) {
            if (esb && h->vote < 8) h->vote++;
            if (!esb && h->vote > -8) h->vote--;
            h->used = ++hint_clock ? hint_clock : (hint_clock = 1);
        }
    }
    memset(o, 0, sizeof(*o));
    o->kind = NRF_KIND_NRF24; o->crcw = 2; o->crc_ok = true; o->bit_off = start; o->amb = amb;
    int aw, plen;
    if (esb) {
        unsigned L = (unsigned)Le;
        int tot = (int)(L - 9) / 8;           /* адреса + дані, байтів */
        aw = tot >= 5 ? 5 : tot;
        for (int a = 5; a >= 3; a--) {       /* динамічна довжина: у полі керування довжина даних — тоді й ширина адреси певна */
            int pl = tot - a;
            if (pl < 0 || pl > 32) continue;
            unsigned len6 = 0;
            for (int i = 0; i < 6; i++) len6 = (len6 << 1) | bits[start + (unsigned)a * 8 + (unsigned)i];
            if ((int)len6 == pl) {aw = a; o->dpl = true; break;}
        }
        plen = tot - aw;
        unsigned pc = start + (unsigned)aw * 8;
        o->pcf = true;
        o->pid = (uint8_t)((bits[pc + 6] << 1) | bits[pc + 7]);
        o->noack = bits[pc + 8];
        for (int b = 0; b < plen; b++) o->pay[b] = byte_msb(bits, pc + 9 + (unsigned)b * 8);
    } else {
        int tot = Ls / 8;
        aw = tot - 1 >= 5 ? 5 : tot - 1;
        plen = tot - aw;
        for (int b = 0; b < plen; b++) o->pay[b] = byte_msb(bits, start + (unsigned)aw * 8 + (unsigned)b * 8);
    }
    o->aw = (uint8_t)aw; o->plen = (uint8_t)plen;
    for (int b = 0; b < aw; b++) o->addr[b] = byte_msb(bits, start + (unsigned)b * 8);
    return true;
}

/* Спроба XN297: розшифрувати байти від start і перевірити CRC16 (адреса+дані, біти в байтах перевернуті).
 * burst_bits — довжина пачки від start: кадр має вміститися в пачку й кінчатися біля її краю (до 2 байтів хвоста).
 * Раніше цієї умови не було (у nRF24 є): замір 01.12 на 294 справжніх знімках ефіру — одна «знахідка» XN297, у якої
 * пачка 48 біт, а кадр 128 — CRC «зійшлась» на шумі після пачки; на платі за 50 с свіпу — два таких «пульти». */
static bool frame_xn297(const uint8_t *bits, unsigned nb, unsigned start, unsigned burst_bits, nrf_pkt_t *o) {
    uint8_t raw[MAXBYTES];
    unsigned have = (nb - start) / 8;
    if (have < 5) return false;
    if (have > MAXBYTES) have = MAXBYTES;
    for (unsigned i = 0; i < have; i++) raw[i] = byte_msb(bits, start + i * 8) ^ xn297_scr[i < sizeof(xn297_scr) ? i : sizeof(xn297_scr) - 1];
    /* XN297: CRC над адресою+даними, біти кожного байта перевернуті (LSB перший в ефірі). CRC перших nbody байтів не
     * залежить від того, де межа адреса/дані, — рахуємо наростаючу раз (crc_n[nbody]) і перевіряємо ті самі пари (aw, plen)
     * у тому самому порядку: результат той самий, що й перерахунком для кожної пари (01.12: у щільному ефірі це було
     * ~8000 перерахунків CRC на знімок — сотні мс на платі). */
    enum { XO = (int)(sizeof(xn297_xorout) / sizeof(xn297_xorout[0])) };
    uint16_t crc_n[XO];
    int lim = (int)have - 2 < XO - 1 ? (int)have - 2 : XO - 1; /* найбільша nbody, яку перевіряємо */
    uint32_t crc = 0xFFFF;
    for (int i = 0; i < lim; i++) {
        uint8_t v = rev8(raw[i]);
        for (int b = 7; b >= 0; b--) {uint32_t t = ((crc >> 15) & 1u) ^ ((v >> b) & 1u); crc = (crc << 1) & 0xFFFF; if (t) crc ^= 0x1021;}
        crc_n[i + 1] = (uint16_t)crc;
    }
    for (int aw = 5; aw >= 3; aw--) {
        for (int plen = 1; plen + aw + 2 <= (int)have && plen <= 32; plen++) {
            int nbody = aw + plen;
            if (nbody >= XO) break;
            unsigned end = (unsigned)(nbody + 2) * 8;
            if (burst_bits && (end > burst_bits + 2 || end + 16 < burst_bits)) continue;
            uint32_t calc = (crc_n[nbody] ^ xn297_xorout[nbody]) & 0xFFFF;
            uint16_t rx = (uint16_t)((rev8(raw[nbody]) << 8) | rev8(raw[nbody + 1]));
            if (calc != rx) continue;
            memset(o, 0, sizeof(*o));
            o->kind = NRF_KIND_XN297; o->aw = (uint8_t)aw; o->plen = (uint8_t)plen; o->crcw = 2; o->crc_ok = true; o->bit_off = start;
            for (int b = 0; b < aw; b++) o->addr[b] = raw[b];
            for (int b = 0; b < plen; b++) o->pay[b] = raw[aw + b];
            return true;
        }
    }
    return false;
}

/* Швидкодія (01.12): на платі крок режиму «пульти» сягав 1,6–3,4 с. Причини: (1) зсув, ФНЧ, децимація й дискримінатор
 * рахувались тричі — для кожної швидкості, хоча однакові; (2) на кожного кандидата преамбули (~100 на знімок) довжину пачки
 * міряли, підсумовуючи потужність кожного відліку в double — на ESP32-S3 double програмний, а в щільному ефірі пачка
 * «тягнулась» до кінця знімка (16 тис. відліків). Тепер спільне — раз на знімок (nrf_prepare), енергія — float по блоках
 * DEC відліків, а пачку міряємо не далі за найдовший можливий кадр (NRF_BURST_MAX біт): довшу frame_nrf24 однаково
 * відкидає (кадр має кінчатись на краю пачки), frame_xn297 — теж (див. там). Результати ті самі. */
#define NRF_BURST_MAX 340     /* 8 преамбула + 5×8 адреса + 32×8 дані + 9 PCF + 16 CRC = 329 біт, із запасом */
void nrf_prepare(const int16_t *in_i, const int16_t *in_q, unsigned n, void *scratch) {
    if (!tables_ready) make_tables();
    unsigned m = n / DEC;
    float *zi = (float *)scratch, *zq = zi + m, *d = zq + m, *e = d + m;
    for (unsigned k = 0; k < m; k++) { /* зсув −1 МГц, ФНЧ, децимація ×4 */
        unsigned c = k * DEC;
        float ai = 0, aq = 0;
        for (int t = 0; t < TAPS; t++) {
            int idx = (int)c + t - TAPS / 2;
            if (idx < 0 || idx >= (int)n) continue;
            float xi = in_i[idx], xq = -(float)in_q[idx];
            unsigned ph = (unsigned)idx & 15;
            ai += (xi * mix_c[ph] - xq * mix_s[ph]) * lpf[t];
            aq += (xi * mix_s[ph] + xq * mix_c[ph]) * lpf[t];
        }
        zi[k] = ai; zq[k] = aq;
        float en = 0; /* потужність на повній частоті (різкий край пачки, не розмитий ФНЧ) — по DEC відліків */
        for (unsigned j = c; j < c + DEC; j++) en += (float)in_i[j] * in_i[j] + (float)in_q[j] * in_q[j];
        e[k] = en;
    }
    d[0] = 0;
    for (unsigned k = 1; k < m; k++) {
        float re = zi[k] * zi[k - 1] + zq[k] * zq[k - 1], im = zq[k] * zi[k - 1] - zi[k] * zq[k - 1];
        d[k] = atan2f(im, re);
    }
}

/* Біти (01.12): для кожної фази вибірки — середнє частоти в середині біта (пів біта; на 2 Мбіт/с — один відлік) і
 * потужність у смузі каналу. Кандидат преамбули — 8 біт, де сигнал є, а частота почергово вгору-вниз (не залежить від
 * розстроювання), розмах як у GFSK nRF (40–450 кГц, усі 8 біт помітні — шум і Wi-Fi відсіюються). Середнє цих 8 біт — центр
 * несучої, за ним і ріжемо біти кадру. Раніше: один відлік на біт і ковзне середнє 32 біти назад — на початку пачки воно
 * захоплювало шум до неї (±0,3 рад при сигналі ±0,35 рад на 250 кбіт/с), а край пачки міряли повною потужністю знімка, яку
 * подовжують «клацання» й Wi-Fi поруч. */
int nrf_decode_rate(const int16_t *in_i, const int16_t *in_q, unsigned n, int rate, nrf_pkt_t *out, int max, void *scratch) {
    (void)in_i; (void)in_q;
    unsigned m = n / DEC, vb = m / 2 + 2;
    float *zi = (float *)scratch, *zq = zi + m, *d = zq + m, *e = d + m, *v = e + m, *pw = v + vb;
    uint8_t *bits = (uint8_t *)(pw + vb);
    int spb = spb_of(rate);
    int win = spb >= 4 ? spb / 2 : 1, step = spb >= 8 ? spb / 4 : 1;
    unsigned tail = rate == NRF_RATE_250K ? 4 : 8;          /* спад несучої після CRC: до 16 мкс на 250 кбіт/с, 8 біт інакше */
    const float khz_per_rad = (FS / DEC) / (2.0f * (float)M_PI) / 1000.0f;
    float cf = 1e30f;                                        /* шум каналу: найтихіший блок по 32 відліки */
    for (unsigned k = 0; k + 32 <= m; k += 32) {
        float a = 0;
        for (unsigned j = k; j < k + 32; j++) a += zi[j] * zi[j] + zq[j] * zq[j];
        a /= 32;
        if (a < cf) cf = a;
    }
    float thr = cf * 16.0f + 1.0f;                           /* +12 дБ над шумом каналу */
    int found = 0;
    for (int ph = 0; ph < spb && found < max; ph += step) {
        unsigned nbit = (m - (unsigned)ph) / (unsigned)spb;
        if (nbit > vb) nbit = vb;
        if (nbit < 80) continue;
        for (unsigned j = 0; j < nbit; j++) {
            unsigned k0 = (unsigned)ph + j * (unsigned)spb + (unsigned)(spb - win) / 2;
            float a = 0, c = 0;
            for (int t = 0; t < win; t++) {a += d[k0 + t]; c += zi[k0 + t] * zi[k0 + t] + zq[k0 + t] * zq[k0 + t];}
            v[j] = a / win; pw[j] = c / win;
        }
        for (unsigned pos = 0; pos + 8 + 40 <= nbit && found < max; pos++) {
            bool ok = true;
            for (int i = 0; i < 8 && ok; i++) if (pw[pos + i] < thr) ok = false;
            if (!ok) continue;
            float s0 = v[pos + 1] - v[pos];
            for (int i = 1; i < 7 && ok; i++) {float s1 = v[pos + i + 1] - v[pos + i]; if (s1 * s0 >= 0) ok = false; s0 = s1;}
            if (!ok) continue;
            float dc = 0, amp = 0, amin = 1e30f;
            for (int i = 0; i < 8; i++) dc += v[pos + i];
            dc /= 8;
            for (int i = 0; i < 8; i++) {float a = fabsf(v[pos + i] - dc); amp += a; if (a < amin) amin = a;}
            amp /= 8;
            if (amp * khz_per_rad < 40.0f || amp * khz_per_rad > 450.0f || amin < amp * 0.35f) continue;
            unsigned start = pos + 8, be = 0;                /* пачка від start — доки в каналі сигнал */
            while (start + be < nbit && be < NRF_BURST_MAX && pw[start + be] >= thr) be++;
            if (be < 40) continue;                           /* закоротка пачка — не пакет */
            unsigned nb = start + be + 2 < nbit ? start + be + 2 : nbit;   /* кадр і рівна несуча після нього — у межах пачки */
            for (unsigned j = pos; j < nb; j++) bits[j] = v[j] > dc;
            nrf_pkt_t cand;
            bool okf = frame_nrf24(bits, nb, start, be, tail, rate, &cand) || frame_xn297(bits, nb, start, be, &cand);
            if (!okf) continue;
            cand.rate = (uint8_t)rate;
            cand.off_khz = dc * khz_per_rad;
            bool dup = false; /* той самий пакет з іншої фази/позиції */
            for (int q = 0; q < found; q++)
                if (out[q].kind == cand.kind && out[q].aw == cand.aw && out[q].plen == cand.plen && !memcmp(out[q].addr, cand.addr, cand.aw) && !memcmp(out[q].pay, cand.pay, cand.plen)) dup = true;
            if (dup) continue;
            unsigned s0b = (pos * (unsigned)spb + (unsigned)ph) * DEC, s1 = s0b + (8 + cand.aw * 8 + cand.plen * 8) * (unsigned)spb * DEC;
            if (s1 > m * DEC) s1 = m * DEC;
            float pwr = 0;
            for (unsigned k = s0b / DEC; k < s1 / DEC; k++) pwr += e[k];
            pwr /= (s1 > s0b ? s1 - s0b : 1);
            cand.level_db = 10 * log10f(pwr / (512.0f * 512.0f) + 1e-9f);
            out[found++] = cand;
        }
    }
    return found;
}

int nrf_decode(const int16_t *in_i, const int16_t *in_q, unsigned n, int rate, nrf_pkt_t *out, int max, void *scratch) {
    nrf_prepare(in_i, in_q, n, scratch);
    return nrf_decode_rate(in_i, in_q, n, rate, out, max, scratch);
}

/* Огляд знімка: шум каналу — найтихіший блок по 32 відліки (4 MS/s), пачка — понад +12 дБ, прогалини до 2 мкс не рвуть
 * пачку. Частота й девіація — з дискримінатора лише по відліках пачок; «вузький» — у смузі каналу ≥ 40 % енергії повної
 * смуги (Wi-Fi 20 МГц дає ~10 %, вузький передавач на каналі — 70–100 %). Широкосмугові «клацання» (короткі, широкі) пачкою
 * не стають: пачка ≥ 20 мкс. */
void nrf_survey(unsigned n, void *scratch, nrf_survey_t *o) {
    unsigned m = n / DEC;
    float *zi = (float *)scratch, *zq = zi + m, *d = zq + m, *e = d + m;
    memset(o, 0, sizeof(*o));
    float cf = 1e30f;
    for (unsigned k = 0; k + 32 <= m; k += 32) {
        float a = 0;
        for (unsigned j = k; j < k + 32; j++) a += zi[j] * zi[j] + zq[j] * zq[j];
        a /= 32;
        if (a < cf) cf = a;
    }
    float thr = cf * 16.0f + 1.0f;
    unsigned on = 0, run = 0, gap = 0, best = 0;
    float sd = 0, sc = 0, se = 0;
    for (unsigned k = 0; k < m; k++) {
        float c = zi[k] * zi[k] + zq[k] * zq[k];
        if (c > thr) {
            on++; run += gap + 1; gap = 0;
            if (run > best) best = run;
            sd += d[k]; sc += c; se += e[k] / DEC;
        } else if (run && ++gap > 8) {run = 0; gap = 0;}
    }
    if (on < 80 || best < 80) return;  /* менше 20 мкс сигналу — нічого */
    float md = sd / on, mad = 0;
    for (unsigned k = 0; k < m; k++) {
        float c = zi[k] * zi[k] + zq[k] * zq[k];
        if (c > thr) mad += fabsf(d[k] - md);
    }
    mad /= on;
    const float hz = (FS / DEC) / (2.0f * (float)M_PI);
    o->duty = (float)on / m;
    o->off_khz = md * hz / 1000.0f;
    o->dev_khz = mad * hz / 1000.0f;
    o->level_db = 10.0f * log10f(sc / on / (512.0f * 512.0f) + 1e-9f);
    o->ratio = se > 0 ? sc / se : 0;
    o->narrow = o->ratio >= 0.4f;
    o->burst_us = best / (unsigned)(FS / DEC / 1e6f);
}
