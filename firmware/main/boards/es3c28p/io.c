/* ES3C28P: WS2812 (GPIO42, RMT), дільник батареї (GPIO9, ×2, ADC1 канал 8); наявність USB — за лічильником SOF. */
#include "es3c28p.h"
#include "driver/rmt_tx.h"
#include "driver/rmt_encoder.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_rom_sys.h"
#include "soc/usb_serial_jtag_struct.h"

#define PIN_LED 42
#define BAT_CHANNEL ADC_CHANNEL_8 /* GPIO9 */

static rmt_channel_handle_t rmt;
static rmt_encoder_handle_t enc;
static adc_oneshot_unit_handle_t adc;
static adc_cali_handle_t cali;
static bool cali_ok;

void cp_led_init(void) {
    const rmt_tx_channel_config_t tc = {
        .gpio_num = PIN_LED, .clk_src = RMT_CLK_SRC_DEFAULT, .resolution_hz = 10 * 1000 * 1000,
        .mem_block_symbols = 64, .trans_queue_depth = 2,
    };
    if (rmt_new_tx_channel(&tc, &rmt) != ESP_OK) {rmt = NULL; return;}
    const rmt_bytes_encoder_config_t bc = {
        .bit0 = {.level0 = 1, .duration0 = 3, .level1 = 0, .duration1 = 9},  /* 0,3 мкс високий, 0,9 мкс низький */
        .bit1 = {.level0 = 1, .duration0 = 9, .level1 = 0, .duration1 = 3},
        .flags.msb_first = 1,
    };
    if (rmt_new_bytes_encoder(&bc, &enc) != ESP_OK || rmt_enable(rmt) != ESP_OK) {rmt = NULL; return;}
    cp_led_set(0, 0, 0);
    const adc_oneshot_unit_init_cfg_t uc = {.unit_id = ADC_UNIT_1};
    if (adc_oneshot_new_unit(&uc, &adc) == ESP_OK) {
        const adc_oneshot_chan_cfg_t cc = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
        adc_oneshot_config_channel(adc, BAT_CHANNEL, &cc);
        const adc_cali_curve_fitting_config_t cf = {.unit_id = ADC_UNIT_1, .chan = BAT_CHANNEL,
                                                    .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
        cali_ok = adc_cali_create_scheme_curve_fitting(&cf, &cali) == ESP_OK;
    }
}

void cp_led_set(uint8_t r, uint8_t g, uint8_t b) {
    static uint32_t last = ~0u;
    uint32_t now = (uint32_t)r << 16 | (uint32_t)g << 8 | b;
    if (!rmt || now == last) return;
    last = now;
    const uint8_t grb[3] = {g, r, b};
    const rmt_transmit_config_t tx = {.loop_count = 0};
    rmt_transmit(rmt, enc, grb, 3, &tx);
    rmt_tx_wait_all_done(rmt, 10);
    esp_rom_delay_us(60); /* код скидання */
}

unsigned cp_battery_mv(void) {
    if (!adc) return 0;
    int raw = 0, sum = 0;
    for (int i = 0; i < 8; i++) {
        if (adc_oneshot_read(adc, BAT_CHANNEL, &raw) != ESP_OK) return 0;
        sum += raw;
    }
    raw = sum / 8;
    int mv = 0;
    if (cali_ok && adc_cali_raw_to_voltage(cali, raw, &mv) == ESP_OK) return (unsigned)mv * 2;
    return (unsigned)(raw * 3300 / 4095) * 2;
}

/* Периферія USB Serial/JTAG рахує кадри SOF (1 кГц), поки підключено хост. */
bool cp_usb_connected(void) {
    uint32_t a = USB_SERIAL_JTAG.fram_num.sof_frame_index;
    esp_rom_delay_us(2500);
    return USB_SERIAL_JTAG.fram_num.sof_frame_index != a;
}

/* Миттєве читання АЦП у мВ для RSSI зовнішніх модулів: GPIO2 (ADC1 канал 1) або GPIO3 (ADC1 канал 2). */
int cp_adc_mv(int gpio) {
    static bool configured[3];
    adc_channel_t ch = gpio == 2 ? ADC_CHANNEL_1 : gpio == 3 ? ADC_CHANNEL_2 : (adc_channel_t)-1;
    if (!adc || (int)ch < 0) return -1;
    if (!configured[ch]) {
        const adc_oneshot_chan_cfg_t cc = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
        adc_oneshot_config_channel(adc, ch, &cc);
        configured[ch] = true;
    }
    int raw = 0, sum = 0;
    for (int i = 0; i < 4; i++) {if (adc_oneshot_read(adc, ch, &raw) != ESP_OK) return -1; sum += raw;}
    raw = sum / 4;
    int mv = 0;
    if (cali_ok && adc_cali_raw_to_voltage(cali, raw, &mv) == ESP_OK) return mv;
    return raw * 3300 / 4095;
}
