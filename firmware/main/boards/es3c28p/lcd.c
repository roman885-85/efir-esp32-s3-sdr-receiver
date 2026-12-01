/* ES3C28P ILI9341V 2,8" IPS, 320×240 ландшафт на SPI2 (FSPI), вивід смугами через DMA.
 * Ініціалізація — Adafruit_ILI9341 (її користувач схвалив на цій панелі; «тип 2» від виробника дає бляклу картинку).
 * Інверсія увімкнена (IPS). Тінь кадру в PSRAM живить команду SCREEN? для знімків екрана з комп'ютера. */
#include <string.h>
#include "es3c28p.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_ili9341.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define PIN_MOSI 11
#define PIN_SCLK 12
#define PIN_MISO 13
#define PIN_CS 10
#define PIN_DC 46
#define PIN_BL 45

static esp_lcd_panel_handle_t panel;
static SemaphoreHandle_t done;
static uint16_t *strips[1];
static uint16_t *shadow;

/* Послідовність Adafruit_ILI9341 без того, що драйвер esp_lcd шле сам (SLPOUT, MADCTL, COLMOD, DISPON). */
static const ili9341_lcd_init_cmd_t adafruit_init[] = {
    {0xEF, (uint8_t[]){0x03, 0x80, 0x02}, 3, 0},
    {0xCF, (uint8_t[]){0x00, 0xC1, 0x30}, 3, 0},
    {0xED, (uint8_t[]){0x64, 0x03, 0x12, 0x81}, 4, 0},
    {0xE8, (uint8_t[]){0x85, 0x00, 0x78}, 3, 0},
    {0xCB, (uint8_t[]){0x39, 0x2C, 0x00, 0x34, 0x02}, 5, 0},
    {0xF7, (uint8_t[]){0x20}, 1, 0},
    {0xEA, (uint8_t[]){0x00, 0x00}, 2, 0},
    {0xC0, (uint8_t[]){0x23}, 1, 0},       /* керування живленням 1 */
    {0xC1, (uint8_t[]){0x10}, 1, 0},       /* керування живленням 2 */
    {0xC5, (uint8_t[]){0x3E, 0x28}, 2, 0}, /* VCOM 1 */
    {0xC7, (uint8_t[]){0x86}, 1, 0},       /* VCOM 2 */
    {0x37, (uint8_t[]){0x00}, 1, 0},       /* початок вертикальної прокрутки */
    {0xB1, (uint8_t[]){0x00, 0x18}, 2, 0}, /* частота кадрів */
    {0xB6, (uint8_t[]){0x08, 0x82, 0x27}, 3, 0}, /* функції дисплея */
    {0xF2, (uint8_t[]){0x00}, 1, 0},       /* 3-гамма вимк */
    {0x26, (uint8_t[]){0x01}, 1, 0},       /* крива гами 1 */
    {0xE0, (uint8_t[]){0x0F, 0x31, 0x2B, 0x0C, 0x0E, 0x08, 0x4E, 0xF1, 0x37, 0x07, 0x10, 0x03, 0x0E, 0x09, 0x00}, 15, 0},
    {0xE1, (uint8_t[]){0x00, 0x0E, 0x14, 0x03, 0x11, 0x07, 0x31, 0xC1, 0x48, 0x08, 0x0F, 0x0C, 0x31, 0x36, 0x0F}, 15, 0},
};

static bool on_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *e, void *ctx) {
    (void)io; (void)e; (void)ctx;
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(done, &woken);
    return woken == pdTRUE;
}

void cp_lcd_init(void) {
    done = xSemaphoreCreateCounting(4, 0);
    /* Одна смуга: внутрішньої DMA-пам'яті обмаль (поруч кільце приймача та буфери I2S), тож пересилання чекаємо. */
    strips[0] = heap_caps_malloc(CP_LCD_W * CP_STRIP_MAX_H * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    assert(strips[0]);
    shadow = heap_caps_malloc(CP_LCD_W * CP_LCD_H * 2, MALLOC_CAP_SPIRAM);
    if (shadow) memset(shadow, 0, CP_LCD_W * CP_LCD_H * 2);
    /* Підсвітка: ШІМ LEDC, вимкнена, доки не намальовано перший кадр. */
    const ledc_timer_config_t tc = {.speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_8_BIT,
                                    .timer_num = LEDC_TIMER_0, .freq_hz = 5000, .clk_cfg = LEDC_AUTO_CLK};
    ESP_ERROR_CHECK(ledc_timer_config(&tc));
    const ledc_channel_config_t cc = {.gpio_num = PIN_BL, .speed_mode = LEDC_LOW_SPEED_MODE, .channel = LEDC_CHANNEL_0,
                                      .timer_sel = LEDC_TIMER_0, .duty = 0, .hpoint = 0};
    ESP_ERROR_CHECK(ledc_channel_config(&cc));
    const spi_bus_config_t bus = {
        .mosi_io_num = PIN_MOSI, .miso_io_num = PIN_MISO, .sclk_io_num = PIN_SCLK,
        .quadwp_io_num = -1, .quadhd_io_num = -1,
        .max_transfer_sz = CP_LCD_W * CP_STRIP_MAX_H * 2,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));
    const esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = PIN_CS, .dc_gpio_num = PIN_DC, .spi_mode = 0,
        .pclk_hz = 40 * 1000 * 1000, .trans_queue_depth = 4,
        .on_color_trans_done = on_done, .lcd_cmd_bits = 8, .lcd_param_bits = 8,
    };
    esp_lcd_panel_io_handle_t io;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &io));
    const ili9341_vendor_config_t vendor = {.init_cmds = adafruit_init,
                                            .init_cmds_size = sizeof(adafruit_init) / sizeof(adafruit_init[0])};
    const esp_lcd_panel_dev_config_t dev = {
        .reset_gpio_num = -1, .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR, .bits_per_pixel = 16,
        .vendor_config = (void *)&vendor,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_ili9341(io, &dev, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, true));
    cp_lcd_flip(false);
    /* Очистити до ввімкнення підсвітки, щоб не блимнуло сміття. */
    memset(strips[0], 0, CP_LCD_W * CP_STRIP_MAX_H * 2);
    for (int y = 0; y < CP_LCD_H; y += CP_STRIP_H) cp_lcd_blit(0, y, CP_LCD_W, CP_STRIP_H, cp_lcd_strip());
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));
}

/* Ландшафт, роз'єм USB ліворуч (Adafruit rotation 3 = MADCTL 0xE8); flipped повертає на 180°. */
void cp_lcd_flip(bool flipped) {
    esp_lcd_panel_swap_xy(panel, true);
    esp_lcd_panel_mirror(panel, !flipped, !flipped);
}

void cp_lcd_backlight(unsigned percent) {
    if (percent > 100) percent = 100;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, percent * 255 / 100);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

uint16_t *cp_lcd_strip(void) { return strips[0]; }
uint16_t *cp_lcd_shadow(void) { return shadow; }

/* Швидкий вивід (прийом панелі HA, pui_strip.h): на статичних сторінках порівнюємо нову повноширинну смугу з тінню
 * кадру й шлемо лише змінені рядки — незмінне не йде шиною зовсім. На живих сторінках (спектр, водоспад) вимкнено:
 * там міняється весь кадр, а порівняння лише гризло б PSRAM. */
static bool diff_on;
void cp_lcd_diff(bool on) { diff_on = on; }

void cp_lcd_shadow_note(int x, int y, int w, int h, const uint16_t *pixels) {
    if (!shadow) return;
    for (int r = 0; r < h; r++) {
        int yy = y + r;
        if (yy < 0 || yy >= CP_LCD_H) continue;
        int x0 = x < 0 ? 0 : x, x1 = x + w > CP_LCD_W ? CP_LCD_W : x + w;
        if (x1 > x0) memcpy(shadow + yy * CP_LCD_W + x0, pixels + r * w + (x0 - x), (x1 - x0) * 2);
    }
}

/* Одна смуга: пересилання чекаємо до кінця, щоб викликач міг одразу малювати далі. На статичних сторінках
 * (cp_lcd_diff(true)) повноширинну смугу, що збіглася з тінню, не шлемо; якщо змінилась частина — шлемо лише ті рядки. */
void cp_lcd_blit(int x, int y, int w, int h, const uint16_t *pixels) {
    if (w <= 0 || h <= 0 || w * h > CP_LCD_W * CP_STRIP_MAX_H) return; /* більше за буфер — відкинути, а не псувати купу */
    if (diff_on && shadow && x == 0 && w == CP_LCD_W && y >= 0 && y + h <= CP_LCD_H) {
        int r0 = -1, r1 = -1;
        for (int r = 0; r < h; r++)
            if (memcmp(shadow + (size_t)(y + r) * CP_LCD_W, pixels + (size_t)r * CP_LCD_W, CP_LCD_W * 2)) { if (r0 < 0) r0 = r; r1 = r; }
        if (r0 < 0) return; /* смуга не змінилась — шина вільна */
        for (int r = r0; r <= r1; r++) memcpy(shadow + (size_t)(y + r) * CP_LCD_W, pixels + (size_t)r * CP_LCD_W, CP_LCD_W * 2);
        esp_lcd_panel_draw_bitmap(panel, 0, y + r0, CP_LCD_W, y + r1 + 1, pixels + (size_t)r0 * CP_LCD_W);
        xSemaphoreTake(done, pdMS_TO_TICKS(100));
        return;
    }
    cp_lcd_shadow_note(x, y, w, h, pixels);
    esp_lcd_panel_draw_bitmap(panel, x, y, x + w, y + h, pixels);
    xSemaphoreTake(done, pdMS_TO_TICKS(100));
}
