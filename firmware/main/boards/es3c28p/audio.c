/* Динамік ES3C28P: кодек ES8311 (I2C 0x18) з I2S0 і MCLK на GPIO4, підсилювач FM8002E вмикається низьким
 * рівнем на GPIO1. Трюк із кільцем DMA — з Cardputer ADV: драйвер I2S зв'язує дескриптори в коло, записувач читає
 * регістр поточного дескриптора GDMA і тримається на два буфери попереду, тож відтворення не потребує переривань
 * і працює під час IQ-прогону. Регістри кодека — як у проєкту POTUZHNE RADIO (yoES8311.cpp), перевірені саме на цій платі. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "es3c28p.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_attr.h"
#include "esp_memory_utils.h"
#include "esp_private/esp_gpio_reserve.h"
#include "esp_rom_sys.h"
#include "soc/gdma_reg.h"
#include "soc/soc.h"

#define PIN_MCLK 4
#define PIN_BCLK 5
#define PIN_WS 7
#define PIN_DOUT 8
#define PIN_AMP 1 /* FM8002E: LOW = звук, HIGH = тиша */
#define ES8311_ADDR 0x18
#define NBUF 6
#define FRAMES 160 /* 5,1 мс на буфер; менше внутрішньої DMA-пам'яті */
#define GDMA_CHANNELS 5
#define GDMA_STRIDE (GDMA_OUT_DSCR_CH1_REG - GDMA_OUT_DSCR_CH0_REG)
#define GDMA_PERI_I2S0 3

typedef struct dma_desc {
    uint32_t ctrl;
    uint32_t *buf;
    struct dma_desc *next;
} dma_desc_t;

static i2s_chan_handle_t tx;
static i2c_master_dev_handle_t codec;
static uint32_t *bufs[NBUF];
static uint32_t descs[NBUF];
static volatile uint32_t *dscr_reg;
static unsigned wb, wpos, volume = 75;
static bool found, running, codec_ok;
IRAM_ATTR static int playing(void);

static bool wr(uint8_t reg, uint8_t val) {
    const uint8_t b[2] = {reg, val};
    return i2c_master_transmit(codec, b, 2, 50) == ESP_OK;
}
static bool rd(uint8_t reg, uint8_t *val) {
    return i2c_master_transmit_receive(codec, &reg, 1, val, 1, 50) == ESP_OK;
}

static bool codec_write(void) {
    uint8_t v = 0;
    if (!rd(0xFD, &v)) return false; /* ідентифікатор чипа, 0x83 */
    wr(0x00, 0x1F); esp_rom_delay_us(20000);
    wr(0x00, 0x00);
    wr(0x00, 0x80);
    wr(0x01, 0x3F); /* усі такти увімкнені, MCLK з виводу MCLK */
    if (rd(0x06, &v)) wr(0x06, v & ~0x20); /* SCLK не інвертований */
    /* MCLK = 256·fs: pre_div 1, pre_multi ×1 */
    if (rd(0x02, &v)) wr(0x02, (v & 0x07) | (0 << 5) | (0 << 3));
    wr(0x03, 0x10); wr(0x04, 0x10); wr(0x05, 0x00);
    if (rd(0x06, &v)) wr(0x06, (v & 0xE0) | 0x03);
    if (rd(0x07, &v)) wr(0x07, v & 0xC0);
    wr(0x08, 0xFF);
    if (rd(0x00, &v)) wr(0x00, v & 0xBF); /* ведений */
    wr(0x09, 0x0C); /* вхід I2S 16 біт */
    wr(0x0A, 0x0C); /* вихід 16 біт */
    wr(0x0D, 0x01); /* аналогова частина під живленням */
    wr(0x0E, 0x02);
    wr(0x12, 0x00); /* ЦАП увімкнено */
    wr(0x13, 0x10); /* вихід на підсилювач */
    wr(0x1C, 0x6A);
    wr(0x37, 0x08); /* еквалайзер ЦАП в обхід */
    wr(0x32, volume == 0 ? 0 : (uint8_t)(volume * 256 / 100 - 1));
    if (rd(0x31, &v)) wr(0x31, v & ~0x60); /* зняти тишу */
    return true;
}

/* Стан для команди AUDIO?: чи йде відтворення, чи знайдено кільце DMA, чи відповів кодек, індекс буфера. */
extern char *last_ring_err;
void cp_audio_status(char *out, int n) {
    int p = running ? playing() : -1;
    snprintf(out, n, "AUDIO running=%d found=%d codec=%d playing=%d wb=%u vol=%u lasterr=%s\n", running, found, codec_ok, p, wb, volume,
             last_ring_err && last_ring_err[0] ? last_ring_err : "-");
}

void cp_audio_volume(unsigned percent) {
    if (percent > 100) percent = 100;
    volume = percent;
    if (codec_ok) wr(0x32, volume == 0 ? 0 : (uint8_t)(volume * 256 / 100 - 1));
}

bool cp_audio_init(void) {
    if (tx) return true;
    const gpio_config_t amp = {.pin_bit_mask = 1ULL << PIN_AMP, .mode = GPIO_MODE_OUTPUT};
    gpio_config(&amp);
    gpio_set_level(PIN_AMP, 1); /* тиша, доки не почнеться відтворення */
    const i2c_device_config_t dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = ES8311_ADDR, .scl_speed_hz = 400000,
    };
    if (!cp_i2c_bus() || i2c_master_bus_add_device(cp_i2c_bus(), &dev, &codec) != ESP_OK) return false;
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan.dma_desc_num = NBUF;
    chan.dma_frame_num = FRAMES;
    if (i2s_new_channel(&chan, &tx, NULL) != ESP_OK) {tx = NULL; return false;}
    i2s_std_config_t std = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(CP_AUDIO_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = PIN_MCLK, .bclk = PIN_BCLK, .ws = PIN_WS, .dout = PIN_DOUT, .din = I2S_GPIO_UNUSED},
    };
    std.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    esp_gpio_revoke(BIT64(PIN_MCLK) | BIT64(PIN_BCLK) | BIT64(PIN_WS) | BIT64(PIN_DOUT));
    if (i2s_channel_init_std_mode(tx, &std) != ESP_OK) {i2s_del_channel(tx); tx = NULL; return false;}
    return true;
}

IRAM_ATTR static int playing(void) {
    uint32_t d = *dscr_reg & 0xfffff;
    for (int k = 0; k < NBUF; k++) if (descs[k] == d) return k;
    return -1;
}

static bool find_ring(void) {
    for (unsigned ch = 0; ch < GDMA_CHANNELS; ch++) {
        if ((REG_READ(GDMA_OUT_PERI_SEL_CH0_REG + ch * GDMA_STRIDE) & 0x3f) != GDMA_PERI_I2S0) continue;
        dscr_reg = (volatile uint32_t *)(GDMA_OUT_DSCR_CH0_REG + ch * GDMA_STRIDE);
        const dma_desc_t *d = (const dma_desc_t *)*dscr_reg, *start;
        if (!esp_ptr_internal(d))
            d = (const dma_desc_t *)((SOC_DRAM_LOW & ~0xfffffu) | (REG_READ(GDMA_OUT_LINK_CH0_REG + ch * GDMA_STRIDE) & 0xfffff));
        start = d;
        for (unsigned k = 0; k < NBUF; k++) {
            if (!esp_ptr_internal(d) || ((uintptr_t)d & 3) || !esp_ptr_internal(d->buf)) return false;
            descs[k] = (uint32_t)d & 0xfffff;
            bufs[k] = d->buf;
            d = d->next;
        }
        return d == start;
    }
    return false;
}

bool cp_audio_start(void) {
    if (running) return true;
    if (!cp_audio_init()) return false;
    for (unsigned k = 0; found && k < NBUF; k++) memset(bufs[k], 0, FRAMES * 4);
    if (i2s_channel_enable(tx) != ESP_OK) return false;
    esp_rom_delay_us(500);
    if (!found) {
        found = find_ring();
        if (!found) {i2s_channel_disable(tx); return false;}
        for (unsigned k = 0; k < NBUF; k++) memset(bufs[k], 0, FRAMES * 4);
    }
    if (!codec_ok) codec_ok = codec_write();
    if (!codec_ok) {i2s_channel_disable(tx); return false;}
    int p = playing();
    wb = (unsigned)(p < 0 ? 0 : p + NBUF / 2) % NBUF;
    wpos = 0;
    running = true;
    gpio_set_level(PIN_AMP, 0);
    return true;
}

void cp_audio_stop(void) {
    if (!running) return;
    running = false;
    gpio_set_level(PIN_AMP, 1);
    i2s_channel_disable(tx);
}

IRAM_ATTR void cp_audio_put(int32_t s) {
    if (!running) return;
    if (s > 32767) s = 32767;
    else if (s < -32768) s = -32768;
    uint32_t v = (uint16_t)s;
    bufs[wb][wpos] = v | v << 16;
    if (++wpos < FRAMES) return;
    wpos = 0;
    unsigned next = wb + 1 == NBUF ? 0 : wb + 1;
    int p = playing();
    if (p >= 0 && (next + NBUF - (unsigned)p) % NBUF < 2) next = ((unsigned)p + NBUF / 2) % NBUF;
    wb = next;
}

void cp_audio_pause(void) {
    if (!running) return;
    int p = playing();
    if (p < 0) return;
    memset(&bufs[wb][wpos], 0, (FRAMES - wpos) * 4);
    for (unsigned k = (wb + 1) % NBUF; k != (unsigned)p && k != wb; k = (k + 1) % NBUF)
        memset(bufs[k], 0, FRAMES * 4);
}

void cp_audio_tone(unsigned hz, unsigned amplitude) {
    if (!running) return;
    unsigned cycles = (hz * FRAMES + CP_AUDIO_RATE / 2) / CP_AUDIO_RATE;
    int p = playing();
    uint32_t *first = NULL;
    for (unsigned k = 0; k < NBUF; k++) {
        if ((int)k == p) continue;
        if (first) {memcpy(bufs[k], first, FRAMES * 4); continue;}
        first = bufs[k];
        for (unsigned n = 0; n < FRAMES; n++) {
            int32_t s = cycles ? (int32_t)(amplitude * sinf(2 * (float)M_PI * cycles * n / FRAMES)) : 0;
            uint32_t v = (uint16_t)s;
            first[n] = v | v << 16;
        }
    }
}
