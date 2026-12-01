/* Міст до зовнішніх модулів: RadioLib (SX127x, SX126x, SX128x, CC1101, nRF24) і власні драйвери RX5808 (3-провідний
 * SPI бітами, як у VRX58.h детектора FPV) та TA8804 (PLL тюнера 1,2 ГГц по I2C 0x60: дільник = f·8 + 3836, байти H, L, 0xCE, 0x00).
 * Рівень RX5808/TA8804 — аналоговий RSSI через АЦП (io.c). */
#include <stdio.h>
#include <string.h>
#include "ext.h"
#include <RadioLib.h>
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_private/esp_gpio_reserve.h"
#include "esp_task_wdt.h"
extern "C" {
#include "es3c28p.h"
int cp_adc_mv(int gpio);
}

#define PIN_SCK 14
#define PIN_MOSI 43
#define PIN_MISO 44
#define PIN_CS 21
#define PIN_IRQ 2
#define PIN_RST 3
#define PIN_RSSI58 2
#define PIN_RSSI12 3
#define ALL_PINS (BIT64(2) | BIT64(3) | BIT64(14) | BIT64(21) | BIT64(43) | BIT64(44))

static int cur = EXT_NONE;
/* RadioLib шукає SX126x/SX1280 скиданнями з очікуванням до 1–3 с × 10 спроб: якщо модуль є, але не відповідає як слід, пошук
 * триває десятки секунд, і сторож задач перезапускав плату (стрес-тест 19.10). Під час таких пауз — «я живий» сторожу. */
class WdtHal : public EspHal {
public:
    using EspHal::EspHal;
    void delay(unsigned long ms) override { esp_task_wdt_reset(); EspHal::delay(ms); }
};
static EspHal *hal;
static Module *mod;
static SX1276 *sx127x;
static SX1262 *sx126x;
static SX1280 *sx128x;
static CC1101 *cc1101;
/* getMod() у nRF24 захищений — відкриваємо через підклас (потрібен прямий доступ до регістрів для «нерозбірливого» режиму). */
class nRF24Open : public nRF24 {
public:
    using nRF24::nRF24;
    Module *mod() { return getMod(); }
};
static nRF24Open *nrf24;
static PhysicalLayer *phy;
static i2c_master_dev_handle_t ta8804;
static ext_lora_t lora = {433.175f, 125.0f, 7, 5, 0x12};
static int preset_idx = -1;
static bool rx_active;
static float rx_mhz;
#define DIAG_N 7
static void raw_reads(uint8_t *first, uint8_t *second); /* сирі читання SPI (діагностика) */
static bool bus_silent(const uint8_t *first, const uint8_t *second);

extern "C" int ui_lang; /* ui.c: 0 — українська, 1 — English */
#define L(uk, en) ((ui_lang & 1) ? (en) : (uk))
const char *ext_name(int t) {
    static const char *const n[2][EXT_COUNT] = {
        {"Вбудований приймач ESP32-S3", "SX127x LoRa 137–1020 МГц", "SX126x LoRa 150–960 МГц", "SX1280 LoRa 2,4 ГГц",
         "CC1101 300–928 МГц", "nRF24L01+ 2,4 ГГц", "RX5808 відео 5,8 ГГц", "TA8804 тюнер 1,2 ГГц"},
        {"Built-in ESP32-S3 receiver", "SX127x LoRa 137–1020 MHz", "SX126x LoRa 150–960 MHz", "SX1280 LoRa 2.4 GHz",
         "CC1101 300–928 MHz", "nRF24L01+ 2.4 GHz", "RX5808 video 5.8 GHz", "TA8804 tuner 1.2 GHz"}};
    return t >= 0 && t < EXT_COUNT ? n[ui_lang & 1][t] : "?";
}
const char *ext_pins(int t) {
    switch (t) {
    /* штатні роз'єми плати (схема, блок «Expanded IO»): P3 Expanded IO — 1 IO2, 2 IO3, 3 IO14, 4 IO21;
     * P2 UART — 1 +5V, 2 GND, 3 TXD0=IO43, 4 RXD0=IO44; P4 IIC — 1 3V3, 2 GND, 3 SCL=IO15, 4 SDA=IO16 */
    case EXT_NONE: return L("усередині плати: антена J1 на платі, роз'єми не потрібні", "inside the board: antenna J1 on the board, no connectors needed");
    case EXT_SX127X: case EXT_SX126X: case EXT_SX128X: return "P3: IO21→NSS IO14→SCK IO2→DIO0/1 IO3→RST/BUSY · P2: IO43→MOSI IO44→MISO · P4: 3V3 GND";
    case EXT_CC1101: return "P3: IO21→CSN IO14→SCK IO2→GDO0 IO3→GDO2 · P2: IO43→MOSI IO44→MISO · P4: 3V3 GND";
    case EXT_NRF24: return "P3: IO21→CSN IO14→SCK IO2→IRQ IO3→CE · P2: IO43→MOSI IO44→MISO · P4: 3V3 GND";
    case EXT_RX5808: return "P3: IO14→CLK IO21→LE IO2←RSSI · P2: IO43→DATA +5V GND";
    case EXT_TA8804: return "P4: IO16→SDA IO15→SCL (0x60) 3V3 GND · P3: IO3←RSSI · P2: +5V";
    default: return "";
    }
}
int ext_type(void) { return cur; }

/* ---------- RX5808: 3 проводи, 25 біт (адреса 4, R/W 1, дані 20), молодшим бітом уперед ---------- */
static void rx5808_bit_delay(void) { esp_rom_delay_us(25); }
static void rx5808_write(uint32_t packet) {
    gpio_set_level((gpio_num_t)PIN_CS, 0); rx5808_bit_delay();
    for (int i = 0; i < 25; i++) {
        gpio_set_level((gpio_num_t)PIN_SCK, 0); rx5808_bit_delay();
        gpio_set_level((gpio_num_t)PIN_MOSI, packet & 1); rx5808_bit_delay();
        gpio_set_level((gpio_num_t)PIN_SCK, 1); rx5808_bit_delay(); rx5808_bit_delay();
        packet >>= 1;
    }
    gpio_set_level((gpio_num_t)PIN_SCK, 0); rx5808_bit_delay();
    gpio_set_level((gpio_num_t)PIN_MOSI, 0); gpio_set_level((gpio_num_t)PIN_CS, 1);
}
static uint32_t rx5808_read(uint8_t reg) {
    uint32_t buf = reg, data = 0; /* біт R/W = 0 — читання */
    gpio_set_level((gpio_num_t)PIN_CS, 0); rx5808_bit_delay();
    for (int i = 0; i < 5; i++) {
        gpio_set_level((gpio_num_t)PIN_SCK, 0); rx5808_bit_delay();
        gpio_set_level((gpio_num_t)PIN_MOSI, buf & 1); rx5808_bit_delay();
        gpio_set_level((gpio_num_t)PIN_SCK, 1); rx5808_bit_delay(); rx5808_bit_delay();
        buf >>= 1;
    }
    gpio_set_direction((gpio_num_t)PIN_MOSI, GPIO_MODE_INPUT);
    for (int i = 0; i < 20; i++) {
        gpio_set_level((gpio_num_t)PIN_SCK, 0); rx5808_bit_delay(); rx5808_bit_delay();
        if (gpio_get_level((gpio_num_t)PIN_MOSI)) data |= 1u << i;
        gpio_set_level((gpio_num_t)PIN_SCK, 1); rx5808_bit_delay(); rx5808_bit_delay();
    }
    gpio_set_direction((gpio_num_t)PIN_MOSI, GPIO_MODE_OUTPUT);
    gpio_set_level((gpio_num_t)PIN_MOSI, 0); gpio_set_level((gpio_num_t)PIN_SCK, 0); gpio_set_level((gpio_num_t)PIN_CS, 1);
    return data;
}
static void rx5808_set_mhz(unsigned f) {
    uint32_t n = (f - 479) / 2;
    uint32_t data = ((n / 32) << 7) | (n % 32);
    rx5808_write(0x01 | (1u << 4) | (data << 5)); /* SYNTH_B, запис */
}
static bool rx5808_begin(void) {
    gpio_config_t out = {}; out.pin_bit_mask = BIT64(PIN_SCK) | BIT64(PIN_MOSI) | BIT64(PIN_CS); out.mode = GPIO_MODE_OUTPUT;
    gpio_config(&out);
    gpio_set_level((gpio_num_t)PIN_SCK, 0); gpio_set_level((gpio_num_t)PIN_MOSI, 0); gpio_set_level((gpio_num_t)PIN_CS, 1);
    rx5808_set_mhz(5800);
    esp_rom_delay_us(2000);
    return rx5808_read(0x01) != 0; /* регістр синтезатора читається — модуль є */
}

/* ---------- TA8804 (тюнер 1,2 ГГц) ---------- */
static bool ta8804_set_mhz(unsigned f) {
    if (!ta8804) return false;
    unsigned div = f * 8 + 3836;
    uint8_t b[4] = {(uint8_t)(div >> 8), (uint8_t)div, 0xCE, 0x00};
    return i2c_master_transmit(ta8804, b, 4, 50) == ESP_OK;
}
static bool ta8804_begin(void) {
    i2c_master_bus_handle_t bus = (i2c_master_bus_handle_t)cp_i2c_bus();
    if (!bus) return false;
    i2c_device_config_t dev = {}; dev.dev_addr_length = I2C_ADDR_BIT_LEN_7; dev.device_address = 0x60; dev.scl_speed_hz = 100000;
    if (!ta8804 && i2c_master_bus_add_device(bus, &dev, &ta8804) != ESP_OK) return false;
    return ta8804_set_mhz(1200);
}

/* ---------- RadioLib ---------- */
static void radiolib_free(void) {
    delete sx127x; delete sx126x; delete sx128x; delete cc1101; delete nrf24; delete mod;
    sx127x = nullptr; sx126x = nullptr; sx128x = nullptr; cc1101 = nullptr; nrf24 = nullptr; mod = nullptr; phy = nullptr;
    if (hal) {hal->term(); delete hal; hal = nullptr;}
}

int ext_begin(int type, char *msg, int n) {
    ext_end();
    if (type <= EXT_NONE || type >= EXT_COUNT) {snprintf(msg, n, "—"); return -1;}
    esp_gpio_reserve(ALL_PINS);
    int st = 0;
    if (type == EXT_RX5808) {
        if (!rx5808_begin()) {snprintf(msg, n, "%s", L("RX5808 не відповідає (регістр синтезатора = 0)", "RX5808 does not answer (synthesizer register = 0)")); st = -2;}
        else snprintf(msg, n, "%s", L("RX5808: синтезатор відповідає", "RX5808: synthesizer answers"));
    } else if (type == EXT_TA8804) {
        if (!ta8804_begin()) {snprintf(msg, n, "%s", L("TA8804: немає відповіді по I2C 0x60", "TA8804: no answer on I2C 0x60")); st = -3;}
        else snprintf(msg, n, "%s", L("TA8804: PLL прийняв дільник", "TA8804: PLL accepted the divider"));
    } else {
        hal = new WdtHal(PIN_SCK, PIN_MISO, PIN_MOSI, SPI3_HOST, 2000000);
        hal->init();
        /* набір LoRa належить сім'ї чипів: після SX1280 (2,4 ГГц) для sub-GHz чипа 2450 МГц = INVALID_FREQUENCY */
        if (type == EXT_SX128X && lora.mhz < 2400) {lora = (ext_lora_t){2450.0f, 812.5f, 7, 5, 0x12}; preset_idx = -1;}
        if (type != EXT_SX128X && lora.mhz >= 2400) {lora = (ext_lora_t){433.175f, 125.0f, 7, 5, 0x12}; preset_idx = -1;}
        if (type == EXT_SX126X || type == EXT_SX128X) { /* без модуля пошук чипа тривав би ~10–30 с: тиша на шині — відповісти одразу */
            uint8_t a[DIAG_N], b[DIAG_N]; raw_reads(a, b);
            if (bus_silent(a, b)) {
                snprintf(msg, n, L("код %d, на шині тиша (MISO %02X): 3V3? MOSI/MISO/CS?", "code %d, bus silent (MISO %02X): 3V3? MOSI/MISO/CS?"), -2, a[0]);
                radiolib_free(); esp_gpio_revoke(ALL_PINS); return -2;
            }
        }
        switch (type) {
        case EXT_SX127X:
            mod = new Module(hal, PIN_CS, PIN_IRQ, PIN_RST, RADIOLIB_NC);
            sx127x = new SX1276(mod); phy = sx127x;
            st = sx127x->begin(lora.mhz, lora.bw_khz, lora.sf, lora.cr, lora.sync, 10, 8, 0);
            break;
        case EXT_SX126X:
            mod = new Module(hal, PIN_CS, PIN_IRQ, RADIOLIB_NC, PIN_RST); /* DIO1 = 2, RST відсутній, BUSY = 3 */
            sx126x = new SX1262(mod); phy = sx126x;
            st = sx126x->begin(lora.mhz, lora.bw_khz, lora.sf, lora.cr, lora.sync, 10, 8, 1.6f, false);
            break;
        case EXT_SX128X:
            mod = new Module(hal, PIN_CS, PIN_IRQ, RADIOLIB_NC, PIN_RST); /* DIO1 = 2, BUSY = 3 */
            sx128x = new SX1280(mod); phy = sx128x;
            st = sx128x->begin(lora.mhz, lora.bw_khz, lora.sf, lora.cr, lora.sync, 10, 12);
            break;
        case EXT_CC1101:
            mod = new Module(hal, PIN_CS, PIN_IRQ, RADIOLIB_NC, RADIOLIB_NC);
            cc1101 = new CC1101(mod); phy = cc1101;
            st = cc1101->begin(433.92f, 4.8f, 48.0f, 135.0f, 10, 16);
            break;
        case EXT_NRF24:
            mod = new Module(hal, PIN_CS, PIN_IRQ, PIN_RST, RADIOLIB_NC); /* CE = 3 через «RST» */
            nrf24 = new nRF24Open(mod); phy = nrf24;
            st = nrf24->begin(2400, 1000, 0, 5);
            break;
        }
        if (st != RADIOLIB_ERR_NONE) {
            /* невдала проба завершує SPI (mod->term); підняти знову й прочитати сирі байти: усі 00/FF — на шині нікого */
            hal->term(); hal->init();
            uint8_t a[DIAG_N], b[DIAG_N]; raw_reads(a, b);
            if (bus_silent(a, b)) snprintf(msg, n, L("код %d, на шині тиша (MISO %02X): 3V3? MOSI/MISO/CS?", "code %d, bus silent (MISO %02X): 3V3? MOSI/MISO/CS?"), st, a[0]);
            else snprintf(msg, n, L("%s: код %d (немає відповіді/невідомий чип)", "%s: code %d (no answer / unknown chip)"), ext_name(type), st);
            radiolib_free(); esp_gpio_revoke(ALL_PINS); return st;
        }
        snprintf(msg, n, L("%s: відповів, готовий", "%s: answered, ready"), ext_name(type));
    }
    if (st) {esp_gpio_revoke(ALL_PINS); return st;}
    cur = type;
    return 0;
}

void ext_end(void) {
    if (cur == EXT_NONE) return;
    rx_active = false;
    radiolib_free();
    gpio_config_t in = {}; in.pin_bit_mask = ALL_PINS; in.mode = GPIO_MODE_INPUT; gpio_config(&in);
    esp_gpio_revoke(ALL_PINS);
    cur = EXT_NONE;
}

static const ext_band_t bands_sx127x[] = {{410, 525, 0.5f, "410–525 %s"}, {862, 1020, 0.66f, "862–1020 %s"}, {137, 175, 0.16f, "137–175 %s"}};
static const ext_band_t bands_sx126x[] = {{410, 525, 0.5f, "410–525 %s"}, {862, 960, 0.41f, "862–960 %s"}, {150, 175, 0.11f, "150–175 %s"}};
static const ext_band_t bands_sx128x[] = {{2400, 2500, 0.42f, "2400–2500 %s"}};
static const ext_band_t bands_cc1101[] = {{387, 464, 0.33f, "387–464 %s"}, {779, 928, 0.62f, "779–928 %s"}, {300, 348, 0.2f, "300–348 %s"}};
static const ext_band_t bands_nrf24[] = {{2400, 2525, 1.0f, "2400–2525 %s (1 %s)"}};
static const ext_band_t bands_rx5808[] = {{5645, 5945, 1.25f, "5645–5945 %s (A/B/E/F/R)"}, {5325, 5625, 1.25f, "5325–5625 %s (L)"}};
static const ext_band_t bands_ta8804[] = {{1000, 1500, 2.1f, "1000–1500 %s"}};
int ext_bands(int t, const ext_band_t **b) {
    switch (t) {
    case EXT_SX127X: *b = bands_sx127x; return 3;
    case EXT_SX126X: *b = bands_sx126x; return 3;
    case EXT_SX128X: *b = bands_sx128x; return 1;
    case EXT_CC1101: *b = bands_cc1101; return 3;
    case EXT_NRF24: *b = bands_nrf24; return 1;
    case EXT_RX5808: *b = bands_rx5808; return 2;
    case EXT_TA8804: *b = bands_ta8804; return 1;
    default: *b = nullptr; return 0;
    }
}

float ext_scan_point(float mhz, int *unit) {
    *unit = 0;
    switch (cur) {
    case EXT_SX127X: case EXT_SX126X: case EXT_SX128X: {
        /* setFrequency у RadioLib переводить чип у STANDBY (SX127x — якщо не FHSS), а RSSI живе лише в RX:
         * на кожну точку знову startReceive і ~1 мс на АРП. */
        if (!phy) return -200;
        phy->setFrequency(mhz);
        phy->startReceive(); rx_active = true;
        esp_rom_delay_us(1000);
        if (sx127x) return sx127x->getRSSI(false, true);
        if (sx126x) return sx126x->getRSSI(false);
        return sx128x->getRSSI(false);
    }
    case EXT_CC1101: {
        /* setFrequency шле IDLE; getRSSI поза прямим режимом повертає RSSI останнього пакета (застаріле число) —
         * прямий асинхронний режим вмикає RX, і getRSSI читає живий регістр. */
        if (!cc1101) return -200;
        cc1101->setFrequency(mhz);
        cc1101->receiveDirectAsync(); rx_active = true;
        esp_rom_delay_us(1000);
        return cc1101->getRSSI();
    }
    case EXT_NRF24:
        /* RPD защіпається, коли CE↓: setFrequency → startReceive (CE↑, чекає 1 мс) → standby (CE↓) → читання */
        *unit = 1;
        if (!nrf24) return 0;
        nrf24->setFrequency(mhz);
        nrf24->startReceive(); nrf24->standby(); rx_active = false;
        return nrf24->isCarrierDetected() ? 1.0f : 0.0f;
    case EXT_RX5808:
        *unit = 2;
        rx5808_set_mhz((unsigned)(mhz + 0.5f));
        esp_rom_delay_us(25000); /* захоплення PLL */
        return (float)cp_adc_mv(PIN_RSSI58);
    case EXT_TA8804:
        *unit = 2;
        ta8804_set_mhz((unsigned)(mhz + 0.5f));
        esp_rom_delay_us(20000);
        return (float)cp_adc_mv(PIN_RSSI12);
    default: return 0;
    }
}

/* ---------- пакети ---------- */
int ext_rx_start(float mhz) {
    if (!phy) return -1;
    rx_mhz = mhz;
    int st = phy->setFrequency(mhz);
    if (nrf24) {
        /* «Нерозбірливий» прийом nRF24 (трюк Трэвіса Гудспіда): адреса 2 байти (нелегальна ширина 0),
         * адреса = преамбула 0x00AA, CRC і автопідтвердження вимкнені, корисне навантаження 32 байти. */
        nrf24->setAutoAck(false); nrf24->setCrcFiltering(false);
        Module *m = nrf24->mod();
        m->SPIwriteRegister(RADIOLIB_NRF24_REG_SETUP_AW, 0x00);
        uint8_t addr[2] = {0xAA, 0x00};
        m->SPIwriteRegisterBurst(RADIOLIB_NRF24_REG_RX_ADDR_P0, addr, 2);
        m->SPIwriteRegister(RADIOLIB_NRF24_REG_RX_PW_P0, 32);
    }
    st = phy->startReceive();
    rx_active = st == RADIOLIB_ERR_NONE;
    return st;
}

int ext_rx_poll(char *line, int n) {
    if (!phy || !rx_active) return 0;
    /* checkIrq зіставляє узагальнений RX_DONE з бітом конкретного чипа (у сирому регістрі LoRa SX127x біт 1 — FhssChangeChannel) */
    bool got = nrf24 ? (nrf24->getStatus(RADIOLIB_NRF24_RX_DR) != 0) : phy->checkIrq(RADIOLIB_IRQ_RX_DONE) == 1;
    if (!got) return 0;
    uint8_t buf[256];
    size_t len = phy->getPacketLength(true);
    if (len > sizeof(buf)) len = sizeof(buf);
    int st = phy->readData(buf, len);
    float rssi = nrf24 ? 0 : phy->getRSSI();
    float snr = sx127x ? sx127x->getSNR() : sx126x ? sx126x->getSNR() : sx128x ? sx128x->getSNR() : 0;
    int p = snprintf(line, n, L("%s %u б %.0f дБм %.1f дБ:", "%s %u B %.0f dBm %.1f dB:"), st == RADIOLIB_ERR_NONE ? "ok" : st == RADIOLIB_ERR_CRC_MISMATCH ? "crc" : "?", (unsigned)len, rssi, snr);
    for (size_t i = 0; i < len && p < n - 4; i++) p += snprintf(line + p, n - p, " %02X", buf[i]);
    phy->startReceive();
    return 1;
}

/* Прямий режим OOK (див. ext.h): CC1101 GDO0 або SX127x DIO2 → GPIO2, далі імпульси розбирає ook.c. */
int ext_ook_direct(float mhz, bool on) {
    if (cc1101) {
        if (!on) {rx_active = false; return cc1101->standby();}
        int st = cc1101->setFrequency(mhz);
        if (!st) st = cc1101->setBitRate(4.8f);
        if (!st) st = cc1101->setRxBandwidth(203.0f);
        if (!st) st = cc1101->setOOK(true);
        if (!st) st = cc1101->receiveDirectAsync();
        rx_active = st == 0; return st;
    }
    if (sx127x) {
        if (!on) {rx_active = false; return sx127x->begin(lora.mhz, lora.bw_khz, lora.sf, lora.cr, lora.sync, 10, 8, 0);} /* назад у LoRa */
        int st = sx127x->beginFSK(mhz, 4.8f, 5.0f, 83.3f, 10, 8, true); /* OOK, смуга 83 кГц, 4,8 кбіт/с */
        if (!st) st = sx127x->disableBitSync(); /* без синхронізатора DIO2 віддає сирі імпульси; з ним — квантовані по 1/BR = 208 мкс, і співвідношення 1:3 ламається (так само робить rtl_433_ESP) */
        if (!st) st = sx127x->setOokThresholdType(RADIOLIB_SX127X_OOK_THRESH_PEAK);
        if (!st) st = sx127x->receiveDirect(); /* дані — на DIO2 */
        rx_active = st == 0; return st;
    }
    return -1;
}

void ext_lora_get(ext_lora_t *p) { *p = lora; }
void ext_lora_set(const ext_lora_t *p) {
    lora = *p;
    if (sx127x) {sx127x->setFrequency(lora.mhz); sx127x->setBandwidth(lora.bw_khz); sx127x->setSpreadingFactor(lora.sf); sx127x->setCodingRate(lora.cr); sx127x->setSyncWord(lora.sync);}
    if (sx126x) {sx126x->setFrequency(lora.mhz); sx126x->setBandwidth(lora.bw_khz); sx126x->setSpreadingFactor(lora.sf); sx126x->setCodingRate(lora.cr); sx126x->setSyncWord(lora.sync);}
    if (sx128x) {sx128x->setFrequency(lora.mhz); sx128x->setBandwidth(lora.bw_khz); sx128x->setSpreadingFactor(lora.sf); sx128x->setCodingRate(lora.cr); sx128x->setSyncWord(lora.sync);}
}
/* Відомі набори. Meshtastic: EU868 LongFast 869,525 МГц SF11 BW250 CR4/5 sync 0x2B; EU433 — 433,875? залежить від слоту, тому
 * нижче кілька слотів. LoRaWAN EU868: 868,1/868,3/868,5 SF7–12 BW125 sync 0x34 (публічний). */
static const struct { const char *name; ext_lora_t p; const char *name_en; } presets[] = {
    {"433,175 SF7 BW125 приватний", {433.175f, 125.0f, 7, 5, 0x12}, "433.175 SF7 BW125 private"},
    {"433,175 SF12 BW125 приватний", {433.175f, 125.0f, 12, 5, 0x12}, "433.175 SF12 BW125 private"},
    {"434,0 SF9 BW125 приватний", {434.0f, 125.0f, 9, 5, 0x12}, "434.0 SF9 BW125 private"},
    {"868,1 LoRaWAN SF7 BW125", {868.1f, 125.0f, 7, 5, 0x34}, NULL},
    {"868,3 LoRaWAN SF9 BW125", {868.3f, 125.0f, 9, 5, 0x34}, NULL},
    {"868,5 LoRaWAN SF12 BW125", {868.5f, 125.0f, 12, 5, 0x34}, NULL},
    {"869,525 Meshtastic EU868 LongFast", {869.525f, 250.0f, 11, 5, 0x2B}, NULL},
    {"433,125 Meshtastic EU433 слот 0", {433.125f, 250.0f, 11, 5, 0x2B}, "433.125 Meshtastic EU433 slot 0"},
    {"433,375 Meshtastic EU433 слот 1", {433.375f, 250.0f, 11, 5, 0x2B}, "433.375 Meshtastic EU433 slot 1"},
    {"433,625 Meshtastic EU433 слот 2", {433.625f, 250.0f, 11, 5, 0x2B}, "433.625 Meshtastic EU433 slot 2"},
    {"433,875 Meshtastic EU433 слот 3", {433.875f, 250.0f, 11, 5, 0x2B}, "433.875 Meshtastic EU433 slot 3"},
    {"2450 SX1280 SF7 BW812", {2450.0f, 812.5f, 7, 5, 0x12}, NULL},
    {"2450 SX1280 SF12 BW203", {2450.0f, 203.125f, 12, 5, 0x12}, NULL},
};
const char *ext_lora_preset_next(ext_lora_t *p) {
    int n = sizeof(presets) / sizeof(presets[0]);
    for (int k = 0; k < n; k++) {
        preset_idx = (preset_idx + 1) % n;
        bool is24 = presets[preset_idx].p.mhz >= 2400;
        if ((cur == EXT_SX128X) == is24) break;
    }
    *p = presets[preset_idx].p;
    ext_lora_set(p);
    return (ui_lang & 1) && presets[preset_idx].name_en ? presets[preset_idx].name_en : presets[preset_idx].name;
}
/* Вибір набору зі списку (замість перебору по колу наосліп): скільки їх, який зараз, назва (NULL — набір не для цієї
 * сім'ї чипів: 2,4 ГГц — лише SX1280), вибрати i. */
int ext_lora_preset_count(void) { return (int)(sizeof(presets) / sizeof(presets[0])); }
int ext_lora_preset_cur(void) { return preset_idx; }
const char *ext_lora_preset_label(int i, bool g24) {
    if (i < 0 || i >= ext_lora_preset_count() || (presets[i].p.mhz >= 2400) != g24) return NULL;
    return (ui_lang & 1) && presets[i].name_en ? presets[i].name_en : presets[i].name;
}
const char *ext_lora_preset_pick(int i, ext_lora_t *p) {
    if (i < 0 || i >= ext_lora_preset_count()) return NULL;
    preset_idx = i; *p = presets[i].p; ext_lora_set(p);
    return (ui_lang & 1) && presets[i].name_en ? presets[i].name_en : presets[i].name;
}

/* ---------- сирі читання SPI (діагностика підключення) ----------
 * Сім команд читання через живий hal (CS програмно): 42 — RegVersion SX127x (очікується 12), 03 — SETUP_AW nRF24 (STATUS 0E,
 * потім 03), 07 — STATUS nRF24 (0E 0E), F0/F1 — PARTNUM/VERSION CC1101 (00 / 14 чи 04), 01 — RegOpMode SX127x (09) чи EN_AA
 * nRF24 (3F), 00 — FIFO/CONFIG. first[i] — перший байт відповіді (STATUS у nRF24/CC1101), second[i] — другий (дані регістра). */
static const uint8_t diag_cmds[DIAG_N] = {0x42, 0x03, 0x07, 0xF0, 0xF1, 0x01, 0x00};
static void raw_reads(uint8_t *first, uint8_t *second) {
    hal->pinMode(PIN_CS, hal->GpioModeOutput); hal->digitalWrite(PIN_CS, hal->GpioLevelHigh);
    for (int i = 0; i < DIAG_N; i++) {
        uint8_t tx[2] = {diag_cmds[i], 0}, rx[2] = {0, 0};
        hal->spiBeginTransaction();
        hal->digitalWrite(PIN_CS, hal->GpioLevelLow); hal->delayMicroseconds(5);
        hal->spiTransfer(tx, 2, rx);
        hal->digitalWrite(PIN_CS, hal->GpioLevelHigh);
        hal->spiEndTransaction();
        hal->delayMicroseconds(50);
        first[i] = rx[0]; second[i] = rx[1];
    }
}
/* На шині тиша: усі байти однакові — 00 (MISO «висить» низько) чи FF (підтягнутий угору): модуль не запитаний або не під'єднаний. */
static bool bus_silent(const uint8_t *first, const uint8_t *second) {
    for (int i = 0; i < DIAG_N; i++) if (first[i] != first[0] || second[i] != first[0]) return false;
    return first[0] == 0x00 || first[0] == 0xFF;
}

/* Команда хоста EXT?: рівень MISO (IO44) під підтяжкою вгору/вниз при CS високому (вільний вивід іде за підтяжкою) і при CS
 * низькому, далі сирі пари байтів на сім команд читання та вердикт silent/alive. Звільняє активний модуль. */
void ext_diag(char *out, int n) {
    ext_end();
    esp_gpio_reserve(ALL_PINS);
    int p = snprintf(out, n, "EXT miso");
    gpio_config_t in = {}; in.pin_bit_mask = BIT64(PIN_MISO); in.mode = GPIO_MODE_INPUT; gpio_config(&in);
    gpio_config_t cs = {}; cs.pin_bit_mask = BIT64(PIN_CS); cs.mode = GPIO_MODE_OUTPUT; gpio_config(&cs);
    gpio_set_level((gpio_num_t)PIN_CS, 1);
    gpio_set_pull_mode((gpio_num_t)PIN_MISO, GPIO_PULLUP_ONLY); esp_rom_delay_us(200);
    p += snprintf(out + p, n - p, " up=%d", gpio_get_level((gpio_num_t)PIN_MISO));
    gpio_set_pull_mode((gpio_num_t)PIN_MISO, GPIO_PULLDOWN_ONLY); esp_rom_delay_us(200);
    p += snprintf(out + p, n - p, " down=%d", gpio_get_level((gpio_num_t)PIN_MISO));
    gpio_set_pull_mode((gpio_num_t)PIN_MISO, GPIO_FLOATING);
    gpio_set_level((gpio_num_t)PIN_CS, 0); esp_rom_delay_us(200);
    p += snprintf(out + p, n - p, " cs0=%d", gpio_get_level((gpio_num_t)PIN_MISO));
    gpio_set_level((gpio_num_t)PIN_CS, 1);
    hal = new EspHal(PIN_SCK, PIN_MISO, PIN_MOSI, SPI3_HOST, 2000000);
    hal->init();
    hal->pinMode(PIN_RST, hal->GpioModeInput); /* NRESET SX127x вільний (високий), CE nRF24 вільний */
    hal->delay(10);
    uint8_t a[DIAG_N], b[DIAG_N]; raw_reads(a, b);
    for (int i = 0; i < DIAG_N; i++) p += snprintf(out + p, n - p, " %02X:%02X%02X", diag_cmds[i], a[i], b[i]);
    p += snprintf(out + p, n - p, bus_silent(a, b) ? " silent" : " alive");
    hal->term(); delete hal; hal = nullptr;
    gpio_config_t all = {}; all.pin_bit_mask = ALL_PINS; all.mode = GPIO_MODE_INPUT; gpio_config(&all);
    esp_gpio_revoke(ALL_PINS);
    snprintf(out + p, n - p, "\n");
}
