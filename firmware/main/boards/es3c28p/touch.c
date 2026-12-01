/* ES3C28P: ємнісний сенсор FT6336 (I2C 0x38, SDA 16, SCL 15, INT 17, RST 18) — логіка з прошивки проєкту POTUZHNE RADIO
 * (yoFT6336 + core/touchscreen.cpp, журнал радіо 16.09.2026):
 *   - опитування 100 разів/с окремою задачею, незалежно від малювання (у радіо читання в головному циклі
 *     гальмувало дотик — «швидкий тик губиться»);
 *   - панель портретна (rx 0..239, ry 0..319); екранні координати за поворотом 3, як MADCTL екрана: x = 319 − ry, y = rx;
 *   - панель біля країв занижає координату (у радіо: верх rx=23, низ rx=214 замість 0..239 — унизу палець читається
 *     на ~25 px вище), тому лінійна поправка по осях з калібрування по 4 кутах (NVS "es3c28p"/"tcal2"), типово тотожна;
 *     під час калібрування поправка вимикається (cp_touch_raw_mode), щоб зіпсована не заважала перекалібруватись;
 *   - події натиск / ведення / відпускання йдуть у чергу, інтерфейс читає їх у своєму такті (cp_touch_next);
 *     синтетичний дотик TAP з комп'ютера йде тим самим шляхом (cp_touch_inject). */
#include <stdio.h>
#include <string.h>
#include "es3c28p.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_attr.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "nvs.h"
#include "soc/gpio_reg.h"
#include "soc/soc.h"

#define PIN_SDA 16
#define PIN_SCL 15
#define PIN_INT 17
#define PIN_RST 18
#define FT_ADDR 0x38
#define FT_PANEL_W 240
#define FT_PANEL_H 320
#define POLL_MS 10

static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t dev;
static bool ready, irq_ok, flipped, raw_mode;
static cp_touch_cal_t cal = {0, CP_CAL_LO, CP_CAL_XHI, CP_CAL_LO, CP_CAL_YHI};
static volatile int last_ux, last_uy; /* останній дотик без поправки (для калібрування) */
static volatile int last_rx, last_ry; /* сирі регістри панелі (TOUCH?) */
static unsigned touches_seen;
static QueueHandle_t evq;
static int keys[16], khead, ktail;
static volatile int inj_x = -1, inj_y;
static volatile int ev_pending; /* подій у черзі, які інтерфейс ще не забрав */
static volatile bool finger;    /* палець на екрані */
static volatile uint32_t inj_until_ms;
static volatile int inj_x1, inj_y1;          /* ведення з комп'ютера (DRAG): кінцева точка */
static volatile uint32_t inj_t0, inj_move_ms;

static int rd(uint8_t reg, uint8_t *v, size_t n) {
    return i2c_master_transmit_receive(dev, &reg, 1, v, n, 20) == ESP_OK ? (int)n : -1;
}
static void wr(uint8_t reg, uint8_t val) {
    const uint8_t b[2] = {reg, val};
    i2c_master_transmit(dev, b, 2, 20);
}

/* Поправка країв (як TouchScreen::_applyCalib у радіо) і дзеркало; вхід — координати після повороту. */
static void correct(int ux, int uy, int *x, int *y) {
    int sx = ux, sy = uy;
    if (cal.valid && !raw_mode) {
        int dx = cal.xr - cal.xl, dy = cal.yb - cal.yt;
        if (dx > 8) sx = CP_CAL_LO + (sx - cal.xl) * (CP_CAL_XHI - CP_CAL_LO) / dx;
        if (dy > 8) sy = CP_CAL_LO + (sy - cal.yt) * (CP_CAL_YHI - CP_CAL_LO) / dy;
    }
    if (flipped) {sx = CP_LCD_W - 1 - sx; sy = CP_LCD_H - 1 - sy;}
    *x = sx < 0 ? 0 : sx >= CP_LCD_W ? CP_LCD_W - 1 : sx;
    *y = sy < 0 ? 0 : sy >= CP_LCD_H ? CP_LCD_H - 1 : sy;
}

static bool read_panel(int *x, int *y) {
    uint8_t d[5];
    if (!ready || rd(0x02, d, 5) != 5) return false;
    unsigned n = d[0] & 0x0F;
    if (n == 0 || n > 2) return false; /* 0 — немає дотику; >2 — сміття (як у радіо) */
    touches_seen++;
    int rx = ((d[1] & 0x0F) << 8) | d[2], ry = ((d[3] & 0x0F) << 8) | d[4];
    if (rx >= FT_PANEL_W) rx = FT_PANEL_W - 1;
    if (ry >= FT_PANEL_H) ry = FT_PANEL_H - 1;
    last_rx = rx; last_ry = ry;
    last_ux = FT_PANEL_H - 1 - ry; last_uy = rx; /* поворот 3 */
    correct(last_ux, last_uy, x, y);
    if (!(REG_READ(GPIO_IN_REG) & (1u << PIN_INT))) irq_ok = true;
    return true;
}

static void push(uint8_t type, int x, int y) {
    /* ведення не має витісняти натиск і відпускання: коли черга майже повна, рух пропускаємо */
    if (type == CP_TOUCH_MOVE && uxQueueSpacesAvailable(evq) < 8) return;
    cp_touch_ev_t ev = {type, (int16_t)x, (int16_t)y, (uint32_t)(esp_timer_get_time() / 1000)};
    if (xQueueSend(evq, &ev, 0) == pdTRUE) ev_pending++; /* повна черга — подію губимо, стан наздожене наступна */
}

static void touch_task(void *arg) {
    bool was = false;
    int lx = 0, ly = 0;
    for (;;) {
        int x = 0, y = 0;
        bool down;
        uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
        if (inj_x >= 0) { /* синтетичний дотик: ті самі події, що й від пальця */
            down = (int32_t)(inj_until_ms - now) > 0;
            x = inj_x; y = inj_y;
            if (inj_move_ms) { /* рівномірне ведення від початкової точки до кінцевої */
                uint32_t t = now - inj_t0;
                if (t >= inj_move_ms) {x = inj_x1; y = inj_y1;}
                else {x = inj_x + (inj_x1 - inj_x) * (int)t / (int)inj_move_ms; y = inj_y + (inj_y1 - inj_y) * (int)t / (int)inj_move_ms;}
            }
            last_ux = x; last_uy = y;
            if (!down) inj_x = -1;
        } else down = read_panel(&x, &y);
        if (down && !was) {push(CP_TOUCH_DOWN, x, y); lx = x; ly = y;}
        else if (down && was) {
            int dx = x - lx, dy = y - ly;
            if (dx * dx + dy * dy >= 9) {push(CP_TOUCH_MOVE, x, y); lx = x; ly = y;} /* лише справжній рух */
        } else if (!down && was) push(CP_TOUCH_UP, lx, ly); /* відпускання — в останній точці ведення (як у радіо) */
        was = down; finger = down;
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
}

void cp_touch_init(void) {
    const gpio_config_t rst = {.pin_bit_mask = 1ULL << PIN_RST, .mode = GPIO_MODE_OUTPUT};
    gpio_config(&rst);
    gpio_set_level(PIN_RST, 1); esp_rom_delay_us(10000); /* послідовність скидання з радіо: 10 мс високий, 20 мс низький, 300 мс пауза */
    gpio_set_level(PIN_RST, 0); esp_rom_delay_us(20000);
    gpio_set_level(PIN_RST, 1); esp_rom_delay_us(300000);
    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = -1, .sda_io_num = PIN_SDA, .scl_io_num = PIN_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus));
    const i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = FT_ADDR, .scl_speed_hz = 400000,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &dev_cfg, &dev));
    uint8_t id = 0;
    ready = rd(0xA8, &id, 1) == 1; /* ідентифікатор виробника: будь-яка відповідь — чип є (у радіо очікують 0x11) */
    if (ready) {
        wr(0xA4, 0x00); /* режим опитування: лінія INT низька, поки палець на екрані (так завершується IQ-прогін) */
        wr(0x80, 22);   /* поріг дотику */
        wr(0x88, 12);   /* частота звітів, активний режим */
    }
    const gpio_config_t irq = {.pin_bit_mask = 1ULL << PIN_INT, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    gpio_config(&irq);
    nvs_handle_t h; size_t len = sizeof(cal); cp_touch_cal_t saved;
    if (nvs_open("es3c28p", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_blob(h, "tcal2", &saved, &len) == ESP_OK && len == sizeof(cal) && saved.valid == 1 &&
            saved.xr - saved.xl > 8 && saved.yb - saved.yt > 8) cal = saved;
        nvs_close(h);
    }
    evq = xQueueCreate(32, sizeof(cp_touch_ev_t));
    xTaskCreate(touch_task, "touch", 3072, NULL, 4, NULL);
}

/* Після довгої дії (сканування мереж, перевірка модуля) дотики, що встигли накопичитись, застарілі: інакше повторні
 * натиски «Мережі» запускали сканування одне за одним і інтерфейс «висів» десятки секунд (стрес-тест 17.10). */
void cp_touch_flush(void) { if (evq) xQueueReset(evq); ev_pending = 0; }
bool cp_touch_next(cp_touch_ev_t *ev) {
    if (!evq || xQueueReceive(evq, ev, 0) != pdTRUE) return false;
    if (ev_pending > 0) ev_pending--;
    return true;
}
void cp_touch_inject_drag(int x0, int y0, int x1, int y1, int ms) {
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    inj_y = y0; inj_x1 = x1; inj_y1 = y1; inj_t0 = now; inj_move_ms = ms > 0 ? (uint32_t)ms : 1;
    inj_until_ms = now + inj_move_ms + 50; /* відпускання за 50 мс після зупинки — як швидкий змах (накат) */
    inj_x = x0;
}
void cp_touch_inject(int x, int y, int hold_ms) {
    inj_move_ms = 0;
    inj_y = y;
    inj_until_ms = (uint32_t)(esp_timer_get_time() / 1000) + (hold_ms > 0 ? (uint32_t)hold_ms : 40);
    inj_x = x; /* останнім — з нього задача бачить, що дотик є */
}
void cp_touch_set_cal(const cp_touch_cal_t *c, bool save) {
    cal = *c;
    if (!save) return;
    nvs_handle_t h;
    if (nvs_open("es3c28p", NVS_READWRITE, &h) == ESP_OK) {nvs_set_blob(h, "tcal2", &cal, sizeof(cal)); nvs_commit(h); nvs_close(h);}
}
bool cp_touch_cal_valid(void) { return cal.valid == 1; }
bool cp_touch_down(void) { return finger; }
void cp_touch_raw_mode(bool raw) { raw_mode = raw; }
void cp_touch_last_raw(int *ux, int *uy) { *ux = last_ux; *uy = last_uy; }
void *cp_i2c_bus(void) { return bus; }
void cp_touch_flip(bool f) { flipped = f; }

/* Сирі регістри сенсора, останній дотик і поправка — для команди TOUCH? */
void cp_touch_raw(char *out, int n) {
    uint8_t d[7] = {0};
    int got = ready ? rd(0x00, d, 7) : -1;
    snprintf(out, n, "TOUCH ready=%d got=%d int=%d seen=%u regs=%02x %02x %02x %02x %02x %02x %02x raw=%d,%d unc=%d,%d cal=%d:%d..%d/%d..%d\n",
             ready, got, (int)!(REG_READ(GPIO_IN_REG) & (1u << PIN_INT)), touches_seen, d[0], d[1], d[2], d[3], d[4], d[5], d[6],
             last_rx, last_ry, last_ux, last_uy, cal.valid, cal.xl, cal.xr, cal.yt, cal.yb);
}

/* Опитується з циклу IQ-прогону із замаскованими перериваннями: лінія INT, незабрані події або синтетичний дотик
 * (TAP з комп'ютера) — усе це має завершити прогін, щоб інтерфейс відповів. */
IRAM_ATTR bool cp_kbd_pending(void) {
    return ready && (!(REG_READ(GPIO_IN_REG) & (1u << PIN_INT)) || ev_pending > 0 || inj_x >= 0);
}
bool cp_kbd_irq_ok(void) { return irq_ok; }

void cp_key_push(int k) {
    int next = (khead + 1) % 16;
    if (next == ktail) return;
    keys[khead] = k;
    khead = next;
}
int cp_kbd_read(void) {
    if (khead == ktail) return 0;
    int k = keys[ktail];
    ktail = (ktail + 1) % 16;
    return k;
}
