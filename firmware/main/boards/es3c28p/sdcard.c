/* SD-картка ES3C28P (див. sdcard.h). Виводи слота microSD — SDMMC 4 біти: CLK 38, CMD 40, D0 39, D1 41, D2 48, D3 47,
 * підтяжки 10k на платі (таблиця виробника «ESP32-S3芯片IO资源分配表» і робоча прошивка радіо на цій самій платі).
 * SDMMC — окремий периферійний блок, тож SPI2 екрана і SPI3 зовнішніх модулів не зачеплено; на S3 виводи йдуть через
 * матрицю GPIO. Буфери FATFS — у PSRAM (CONFIG_FATFS_ALLOC_PREFER_EXTRAM), сектор 512; робочі буфери (IQ, PNG, перелік)
 * теж у PSRAM: внутрішньої пам'яті поруч із кільцем приймача ~15 КБ. Драйвер SDMMC не вміє DMA з PSRAM на S3, тому
 * сам перекладає дані по сектору через тимчасовий внутрішній буфер (sdmmc_write_sectors) — повільніше, зате без
 * витрат внутрішньої пам'яті. Запис — лише між знімками IQ (під час прогону кільця перервання замасковані). */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "sdcard.h"
#include "es3c28p.h"
#include "build_version.h"
#include "driver/sdmmc_host.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "interf.h"
#include "pano.h"
#include "sd_protocol_defs.h"
#include "sdmmc_cmd.h"

#define PIN_CLK 38
#define PIN_CMD 40
#define PIN_D0 39
#define PIN_D1 41
#define PIN_D2 48
#define PIN_D3 47
#define SD_DIR_FAT "/EFIR" /* та сама тека для прямого API FatFs (логічний диск 0) */
#define TXT_BYTES 1024
#define WORK_BYTES (2 * SD_IQ_N + TXT_BYTES)
#define PNG_W CP_LCD_W
#define PNG_H CP_LCD_H
#define PNG_RAW (PNG_H * (1 + PNG_W * 3))                      /* байт фільтра + RGB на рядок */
#define PNG_BLOCKS ((PNG_RAW + 65534) / 65535)                  /* блоки deflate «stored» до 65535 байт */
#define PNG_Z (2 + PNG_BLOCKS * 5 + PNG_RAW + 4)                 /* заголовок zlib + блоки + Adler-32 */
#define SERIES_SPAN 80
#define SERIES_WIN ((PANO_HI_MHZ - PANO_LO_MHZ) / SERIES_SPAN)  /* 11 вікон */
#define REMOUNT_GAP_US 3000000

static sdmmc_card_t *card;
static bool mounted;
static char *err_text; /* 48, у PSRAM (BSS впритул до кільця приймача) */
#define ERR_N 48
static int64_t last_try;
static unsigned next_iq = 1, next_sc = 1;
static uint8_t *work;    /* PSRAM: IQ int8 (32760 Б) + текст опису */
static uint8_t *pngbuf;  /* PSRAM: сирі рядки PNG + потік zlib */
static sd_entry_t *list; /* PSRAM: останній перелік */
static int count;
static uint64_t info_total, info_free;
static uint32_t last_bytes;
/* серія панорами */
static bool series_on;
static int series_idx, series_total;
static unsigned series_id, series_freq_before, series_bw_before;

static void fail_esp(esp_err_t e) { if (err_text) snprintf(err_text, ERR_N, "%s", esp_err_to_name(e)); }
static void fail_text(const char *s) { if (err_text) snprintf(err_text, ERR_N, "%s", s); }
static void fail_errno(const char *what) {
    if (err_text) snprintf(err_text, ERR_N, "%s errno %d", what, errno);
    if (errno == EIO || errno == ENODEV) mounted = false; /* картку вийняли: наступна дія спробує змонтувати знову */
}
const char *sd_error_text(void) { return err_text && err_text[0] ? err_text : "ok"; }
uint32_t sd_last_bytes(void) { return last_bytes; }

/* Годинника на платі немає; щоб файли на картці мали правдоподібну дату й сортувались, системний час виставляється
 * як «час збірки прошивки + час від запуску» (у .TXT є й точний uptime_ms). */
static void clock_from_build(void) {
    struct timeval now;
    gettimeofday(&now, NULL);
    if (now.tv_sec > 1000000000) return;
    const char *p = strstr(ESP_SDR_VERSION_RECORD, "\"build_timestamp\":\"");
    if (!p) return;
    struct tm t = {0};
    if (sscanf(p + 19, "%4d-%2d-%2dT%2d:%2d:%2d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec) != 6) return;
    t.tm_year -= 1900; t.tm_mon -= 1;
    time_t secs = mktime(&t); /* часовий пояс не задано — UTC */
    if (secs <= 0) return;
    struct timeval tv = {.tv_sec = secs + (time_t)(esp_timer_get_time() / 1000000), .tv_usec = 0};
    settimeofday(&tv, NULL);
}

/* Наступні номери знімків — за наявними файлами (після очищення нумерація починається з 1). */
static void scan_numbers(void) {
    next_iq = next_sc = 1;
    FF_DIR d;
    FILINFO fi;
    if (f_opendir(&d, SD_DIR_FAT) != FR_OK) return;
    while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
        unsigned k;
        if (sscanf(fi.fname, "IQ%6u.", &k) == 1) {if (k >= next_iq) next_iq = k + 1;}
        else if (sscanf(fi.fname, "SC%6u.", &k) == 1) {if (k >= next_sc) next_sc = k + 1;}
    }
    f_closedir(&d);
}

static void info_refresh(void) {
    uint64_t t = 0, f = 0;
    if (mounted && esp_vfs_fat_info(SD_MOUNT, &t, &f) == ESP_OK) {info_total = t; info_free = f;}
}

static bool mount(void) {
    last_try = esp_timer_get_time();
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_DEFAULT; /* 20 МГц: запас по доріжках і будь-яка картка */
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.clk = PIN_CLK; slot.cmd = PIN_CMD; slot.d0 = PIN_D0; slot.d1 = PIN_D1; slot.d2 = PIN_D2; slot.d3 = PIN_D3;
    slot.width = 4;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    const esp_vfs_fat_mount_config_t mc = {.format_if_mount_failed = false, .max_files = 3, .allocation_unit_size = 16 * 1024};
    esp_err_t e = esp_vfs_fat_sdmmc_mount(SD_MOUNT, &host, &slot, &mc, &card);
    if (e != ESP_OK) {card = NULL; mounted = false; fail_esp(e); return false;}
    mounted = true;
    if (err_text) err_text[0] = 0;
    if (mkdir(SD_DIR, 0777) != 0 && errno != EEXIST) fail_errno("mkdir");
    scan_numbers();
    info_refresh();
    return true;
}
static void unmount(void) {
    if (card) esp_vfs_fat_sdcard_unmount(SD_MOUNT, card);
    card = NULL;
    mounted = false;
    count = 0;
}
bool sd_init(void) {
    clock_from_build();
    if (!err_text) err_text = heap_caps_calloc(1, ERR_N, MALLOC_CAP_SPIRAM);
    if (!work) work = heap_caps_malloc(WORK_BYTES, MALLOC_CAP_SPIRAM);
    if (!list) list = heap_caps_malloc(SD_MAX_FILES * sizeof(sd_entry_t), MALLOC_CAP_SPIRAM);
    /* Монтуємо не тут, а при першому зверненні (ensure): картка, змонтована під час старту, давала помилку диска на першій
     * операції (перевірено 18.10: після перемонтування все працює з першого разу) — щось із пізнішої ініціалізації
     * (ядро 1, USB) збиває стан хоста SDMMC. Монтування на вимогу триває ~0,2 с і не затримує старт. */
    last_try = -REMOUNT_GAP_US;
    return work && list;
}
bool sd_remount(void) { unmount(); return mount(); }
bool sd_mounted(void) { return mounted; }
/* Картки нема — спробувати змонтувати, але не частіше, ніж раз на 3 с (невдале монтування триває ~0,2 с). */
static bool ensure(void) {
    if (mounted) return true;
    if (esp_timer_get_time() - last_try < REMOUNT_GAP_US) return false;
    if (card) unmount();
    return mount();
}
bool sd_info(uint64_t *total, uint64_t *free_bytes) {
    if (total) *total = info_total;
    if (free_bytes) *free_bytes = info_free;
    return mounted;
}

/* ---------- перелік ---------- */
static int cmp_desc(const void *a, const void *b) { return strcmp(((const sd_entry_t *)b)->name, ((const sd_entry_t *)a)->name); }
int sd_list(void) {
    count = 0;
    if (!ensure() || !list) return -1;
    FF_DIR d;
    FILINFO fi;
    FRESULT r = f_opendir(&d, SD_DIR_FAT);
    if (r != FR_OK) {
        if (err_text) snprintf(err_text, ERR_N, "opendir FR %d", (int)r);
        if (r == FR_DISK_ERR || r == FR_NOT_READY) mounted = false;
        return -1;
    }
    while (count < SD_MAX_FILES && f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
        if (fi.fattrib & AM_DIR) continue;
        snprintf(list[count].name, SD_NAME_MAX, "%s", fi.fname);
        list[count].size = (uint32_t)fi.fsize;
        count++;
    }
    f_closedir(&d);
    qsort(list, (size_t)count, sizeof(sd_entry_t), cmp_desc);
    info_refresh();
    return count;
}
int sd_count(void) { return count; }
const sd_entry_t *sd_entry(int i) { return i >= 0 && i < count && list ? &list[i] : NULL; }

bool sd_delete(const char *name) {
    if (!ensure()) return false;
    char path[64];
    snprintf(path, sizeof(path), SD_DIR "/%s", name);
    if (unlink(path) != 0) {fail_errno("unlink"); return false;}
    return true;
}
int sd_read(const char *name, uint32_t off, void *buf, int max) {
    if (!ensure()) return -1;
    char path[64];
    snprintf(path, sizeof(path), SD_DIR "/%s", name);
    int fd = open(path, O_RDONLY);
    if (fd < 0) {fail_errno("open"); return -1;}
    if (off && lseek(fd, (off_t)off, SEEK_SET) < 0) {fail_errno("seek"); close(fd); return -1;}
    int got = 0;
    while (got < max) {
        int part = max - got < 32768 ? max - got : 32768;
        ssize_t r = read(fd, (uint8_t *)buf + got, (size_t)part);
        if (r < 0) {fail_errno("read"); close(fd); return -1;}
        if (r == 0) break;
        got += (int)r;
    }
    close(fd);
    return got;
}
int sd_wipe(void) {
    if (sd_list() < 0) return -1;
    int n = 0, total = count;
    for (int i = 0; i < total; i++) if (sd_delete(list[i].name)) n++;
    count = 0;
    scan_numbers();
    info_refresh();
    return n;
}

/* ---------- запис ---------- */
static bool write_all(const char *path, const void *data, size_t len, bool append) {
    int fd = open(path, O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC), 0666);
    if (fd < 0) {fail_errno("open"); return false;}
    const uint8_t *p = data;
    size_t left = len;
    while (left) {
        ssize_t w = write(fd, p, left);
        if (w <= 0) {fail_errno("write"); close(fd); return false;}
        p += w; left -= (size_t)w;
    }
    bool ok = fsync(fd) == 0;
    if (!ok) fail_errno("fsync");
    close(fd);
    return ok;
}
static unsigned divider_msps(unsigned d) { return d == 0 ? 80 : d == 1 ? 40 : 16; }

static bool write_iq_ex(unsigned divider, const char *origin, unsigned series, int window, unsigned centre, int lo_off,
                        char *name_out, int n) {
    if (name_out && n) name_out[0] = 0;
    if (!ensure()) return false;
    if (!work) {fail_text("no psram"); return false;}
    unsigned freq = sdr_local_freq();
    const uint32_t *w = sdr_local_capture(SD_IQ_N, divider);
    if (!w) {fail_text("capture"); return false;}
    uint8_t *iq = work;
    float acc = 0;
    for (unsigned k = 0; k < SD_IQ_N; k++) { /* старші 8 біт кожного 10-бітного поля — як CAP16 для хоста */
        uint32_t v = w[k];
        int i = (int)(v << 22) >> 22, q = (int)((v >> 10) << 22) >> 22;
        iq[2 * k] = (uint8_t)((v >> 2) & 255);
        iq[2 * k + 1] = (uint8_t)((v >> 12) & 255);
        acc += (float)(i * i + q * q);
    }
    float level = 10 * log10f(acc / SD_IQ_N / (512.0f * 512.0f) + 1e-12f); /* повна шкала 10-бітного відліку */
    unsigned num = next_iq;
    char path[64];
    snprintf(path, sizeof(path), SD_DIR "/IQ%06u.CS8", num);
    if (!write_all(path, iq, 2 * SD_IQ_N, false)) return false;
    char *txt = (char *)work + 2 * SD_IQ_N;
    int g = sdr_local_gain();
    unsigned bw = sdr_local_bandwidth();
    int p = snprintf(txt, TXT_BYTES,
                     "# ЕФІР (ESP32-S3, ESP-SDR): знімок IQ. Формат cs8 — int8 I,Q по черзі, старші 8 біт 10-бітних відліків АЦП (як CAP16).\n"
                     "# Сигнал вище гетеродина лежить на від'ємній частоті: для спектра взяти спряження (tools/cs8png.py робить це сам).\n"
                     "file=IQ%06u.CS8\nsamples=%u\nformat=cs8\nfreq_mhz=%u\nrate_msps=%u\nrate_code=%u\n",
                     num, SD_IQ_N, freq, divider_msps(divider), divider);
    if (g < 0) p += snprintf(txt + p, TXT_BYTES - p, "gain=agc\n");
    else p += snprintf(txt + p, TXT_BYTES - p, "gain=manual %d\n", g);
    p += snprintf(txt + p, TXT_BYTES - p, "gain_max=%u\nbandwidth=%s\nlevel_dbfs=%.1f\nuptime_ms=%llu\norigin=%s\n",
                  sdr_local_gain_max(), bw == 0 ? "auto" : bw == 255 ? "wide" : "20", level,
                  (unsigned long long)(esp_timer_get_time() / 1000), origin ? origin : "?");
    if (series) p += snprintf(txt + p, TXT_BYTES - p, "series=%u\nwindow=%d\nwindow_centre_mhz=%u\nlo_offset_mhz=%d\n", series, window, centre, lo_off);
    p += snprintf(txt + p, TXT_BYTES - p, "firmware=%s\n", ESP_SDR_VERSION_RECORD + sizeof("ESP-SDR-VERSION:") - 1);
    if (p >= TXT_BYTES) p = TXT_BYTES - 1;
    snprintf(path, sizeof(path), SD_DIR "/IQ%06u.TXT", num);
    if (!write_all(path, txt, (size_t)p, false)) return false;
    next_iq = num + 1;
    last_bytes = 2 * SD_IQ_N;
    if (info_free > 2 * SD_IQ_N + 16384) info_free -= 2 * SD_IQ_N + 16384; /* приблизно: дві одиниці розподілу */
    if (name_out) snprintf(name_out, (size_t)n, "IQ%06u.CS8", num);
    return true;
}
bool sd_write_iq(unsigned divider, const char *origin, char *name_out, int n) { return write_iq_ex(divider, origin, 0, 0, 0, 0, name_out, n); }

/* PNG без стиснення: IHDR + один IDAT із потоком zlib з блоків «stored» + IEND. CRC — esp_rom_crc32_le (сумісний із zlib). */
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static bool chunk(int fd, const char *type, const uint8_t *data, size_t len) {
    uint8_t h[8], c[4];
    put32(h, (uint32_t)len);
    memcpy(h + 4, type, 4);
    uint32_t crc = esp_rom_crc32_le(0, (const uint8_t *)type, 4);
    if (len) crc = esp_rom_crc32_le(crc, data, len);
    put32(c, crc);
    if (write(fd, h, 8) != 8) return false;
    for (size_t off = 0; off < len;) { /* великий IDAT — шматками по 32 КБ */
        size_t part = len - off < 32768 ? len - off : 32768;
        ssize_t w = write(fd, data + off, part);
        if (w <= 0) return false;
        off += (size_t)w;
    }
    return write(fd, c, 4) == 4;
}
bool sd_write_screen(char *name_out, int n) {
    if (name_out && n) name_out[0] = 0;
    if (!ensure()) return false;
    const uint16_t *sh = cp_lcd_shadow();
    if (!sh) {fail_text("no shadow"); return false;}
    if (!pngbuf) pngbuf = heap_caps_malloc(PNG_RAW + PNG_Z, MALLOC_CAP_SPIRAM);
    if (!pngbuf) {fail_text("no psram"); return false;}
    uint8_t *raw = pngbuf, *z = pngbuf + PNG_RAW, *p = raw;
    for (int y = 0; y < PNG_H; y++) {
        *p++ = 0; /* фільтр рядка: немає */
        for (int x = 0; x < PNG_W; x++) {
            uint16_t v = sh[y * PNG_W + x], c = (uint16_t)((v >> 8) | (v << 8)); /* тінь кадру — старшим байтом уперед */
            *p++ = (uint8_t)(((c >> 11) & 31) * 255 / 31);
            *p++ = (uint8_t)(((c >> 5) & 63) * 255 / 63);
            *p++ = (uint8_t)((c & 31) * 255 / 31);
        }
    }
    size_t zi = 0, off = 0;
    z[zi++] = 0x78; z[zi++] = 0x01;
    while (off < PNG_RAW) {
        size_t len = PNG_RAW - off < 65535 ? PNG_RAW - off : 65535;
        uint16_t nlen = (uint16_t)~(uint16_t)len;
        z[zi++] = off + len == PNG_RAW ? 1 : 0;
        z[zi++] = (uint8_t)len; z[zi++] = (uint8_t)(len >> 8);
        z[zi++] = (uint8_t)nlen; z[zi++] = (uint8_t)(nlen >> 8);
        memcpy(z + zi, raw + off, len);
        zi += len; off += len;
    }
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < PNG_RAW; i++) {a += raw[i]; if (a >= 65521) a -= 65521; b += a; if (b >= 65521) b -= 65521;}
    put32(z + zi, (b << 16) | a);
    zi += 4;
    unsigned num = next_sc;
    char path[64];
    snprintf(path, sizeof(path), SD_DIR "/SC%06u.PNG", num);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) {fail_errno("open"); return false;}
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    uint8_t ihdr[13] = {0};
    put32(ihdr, PNG_W); put32(ihdr + 4, PNG_H);
    ihdr[8] = 8; ihdr[9] = 2; /* 8 біт на канал, RGB */
    bool ok = write(fd, sig, 8) == 8 && chunk(fd, "IHDR", ihdr, 13) && chunk(fd, "IDAT", z, zi) && chunk(fd, "IEND", NULL, 0);
    if (ok) ok = fsync(fd) == 0;
    if (!ok) fail_errno("png");
    close(fd);
    if (!ok) return false;
    next_sc = num + 1;
    last_bytes = (uint32_t)(8 + 25 + 12 + zi + 12);
    if (info_free > last_bytes + 16384) info_free -= last_bytes + 16384;
    if (name_out) snprintf(name_out, (size_t)n, "SC%06u.PNG", num);
    return true;
}

/* ---------- журнали CSV ---------- */
int sd_open_append(const char *name, const char *header) {
    if (!ensure()) return -1;
    char path[64];
    snprintf(path, sizeof(path), SD_DIR "/%s", name);
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd < 0) {fail_errno("open"); return -1;}
    struct stat st;
    if (header && fstat(fd, &st) == 0 && st.st_size == 0) (void)write(fd, header, strlen(header));
    return fd;
}
bool sd_write_line(int fd, const char *s) {
    size_t l = strlen(s);
    if (write(fd, s, l) != (ssize_t)l) {fail_errno("write"); return false;}
    return true;
}
void sd_close(int fd) {
    if (fd < 0) return;
    fsync(fd);
    close(fd);
}
int sd_log_networks(const wifi_ap_record_t *recs, int n) {
    int fd = sd_open_append("NETS.CSV", "uptime_s;ssid;channel;width_mhz;rssi_dbm;bssid;auth\n");
    if (fd < 0) return -1;
    char line[160], ssid[72];
    int rows = 0;
    unsigned long up = (unsigned long)(esp_timer_get_time() / 1000000);
    if (n == 0) { /* сканування було, мереж немає — теж запис */
        snprintf(line, sizeof(line), "%lu;\"\";0;0;0;;-1\n", up);
        if (sd_write_line(fd, line)) rows++;
    }
    for (int i = 0; i < n; i++) {
        const wifi_ap_record_t *a = &recs[i];
        int k = 0;
        ssid[k++] = '"'; /* назва мережі в лапках, лапки всередині подвоюються */
        for (const uint8_t *c = a->ssid; *c && k < 66; c++) {if (*c == '"') ssid[k++] = '"'; ssid[k++] = (char)*c;}
        ssid[k++] = '"'; ssid[k] = 0;
        snprintf(line, sizeof(line), "%lu;%s;%d;%d;%d;%02x:%02x:%02x:%02x:%02x:%02x;%d\n", up, ssid, (int)a->primary,
                 a->second == WIFI_SECOND_CHAN_NONE ? 20 : 40, (int)a->rssi, a->bssid[0], a->bssid[1], a->bssid[2],
                 a->bssid[3], a->bssid[4], a->bssid[5], (int)a->authmode);
        if (sd_write_line(fd, line)) rows++;
    }
    sd_close(fd);
    return rows;
}

/* ---------- серія панорами ---------- */
static void series_end(void) {
    series_on = false;
    sdr_local_set_bandwidth(series_bw_before);
    sdr_local_tune(series_freq_before);
}
void sd_series_begin(void) {
    if (series_on) return;
    series_on = true;
    series_idx = 0;
    series_total = 2 * SERIES_WIN;
    series_id = next_iq;
    series_freq_before = sdr_local_freq();
    series_bw_before = sdr_local_bandwidth();
    sdr_local_set_bandwidth(255); /* широкий фільтр, як на сторінці панорами (інакше горб ±15 МГц) */
}
bool sd_series_active(void) { return series_on; }
int sd_series_progress(int *total) { if (total) *total = series_total; return series_idx; }
void sd_series_abort(void) { if (series_on) series_end(); }
int sd_series_step(char *name_out, int n) {
    if (!series_on) return -1;
    int k = series_idx / 2, lo = (series_idx & 1) ? 10 : -10;
    unsigned centre = PANO_LO_MHZ + (unsigned)k * SERIES_SPAN + SERIES_SPAN / 2;
    sdr_local_tune((unsigned)((int)centre + lo)); /* гетеродин осторонь від центру вікна, як у pano.c */
    if (!write_iq_ex(0, "panorama", series_id, k, centre, lo, name_out, n)) {series_end(); return -1;}
    if (++series_idx >= series_total) {series_end(); return 0;}
    return series_total - series_idx;
}

/* ---------- команди хоста ---------- */
bool board_sd_command(const char *line, bool (*send)(const void *, size_t)) {
    char out[200];
#define R(...) do { int l_ = snprintf(out, sizeof(out), __VA_ARGS__); send(out, (size_t)(l_ < (int)sizeof(out) ? l_ : (int)sizeof(out) - 1)); } while (0)
    if (!strcmp(line, "SD?")) {
        ensure();
        const char *type = !card ? "-" : card->is_sdio ? "SDIO" : card->is_mmc ? "MMC" : (card->ocr & SD_OCR_SDHC_CAP) ? "SDHC" : "SDSC";
        R("SD mounted=%d total_mb=%llu free_mb=%llu files=%d next_iq=%u next_sc=%u err=%s type=%s bus=%d khz=%d name=%.7s\n",
          (int)mounted, (unsigned long long)(info_total >> 20), (unsigned long long)(info_free >> 20), count, next_iq, next_sc,
          sd_error_text(), type, card ? (1 << card->log_bus_width) : 0, card ? (int)card->max_freq_khz : 0, card ? card->cid.name : "-");
        return true;
    }
    if (!strcmp(line, "SDLS?")) {
        int c = sd_list();
        for (int i = 0; i < c; i++) R("FILE %s %lu\n", list[i].name, (unsigned long)list[i].size);
        R("END %d %s\n", c, sd_error_text());
        return true;
    }
    if (!strncmp(line, "SDGET ", 6)) {
        const char *name = line + 6;
        char path[64];
        snprintf(path, sizeof(path), SD_DIR "/%s", name);
        struct stat st;
        if (!ensure() || !work || stat(path, &st) != 0) {R("ERR %s\n", sd_error_text()); return true;}
        int fd = open(path, O_RDONLY);
        if (fd < 0) {R("ERR open\n"); return true;}
        uint32_t crc = 0;
        ssize_t r;
        while ((r = read(fd, work, WORK_BYTES)) > 0) crc = esp_rom_crc32_le(crc, work, (uint32_t)r);
        lseek(fd, 0, SEEK_SET);
        R("SDDATA %lu %08lx\n", (unsigned long)st.st_size, (unsigned long)crc);
        while ((r = read(fd, work, WORK_BYTES)) > 0) if (!send(work, (size_t)r)) break;
        close(fd);
        return true;
    }
    if (!strncmp(line, "SDRM ", 5)) {
        if (sd_delete(line + 5)) R("OK\n"); else R("ERR %s\n", sd_error_text());
        return true;
    }
    if (!strcmp(line, "SDWIPE")) {
        int k = sd_wipe();
        if (k >= 0) R("OK %d\n", k); else R("ERR %s\n", sd_error_text());
        return true;
    }
    if (!strcmp(line, "SDMOUNT")) {
        if (sd_remount()) R("OK\n"); else R("ERR %s\n", sd_error_text());
        return true;
    }
    if (!strncmp(line, "SDIQ", 4) && (line[4] == 0 || line[4] == ' ')) {
        unsigned f = 0, rate = 6;
        int k = sscanf(line + 4, "%u %u", &f, &rate);
        if (k >= 1 && f) sdr_local_tune(f);
        if (rate != 0 && rate != 1 && rate != 6) rate = 6;
        char nm[16];
        if (sd_write_iq(rate, "host", nm, sizeof(nm))) R("OK %s %lu\n", nm, (unsigned long)last_bytes);
        else R("ERR %s\n", sd_error_text());
        return true;
    }
    if (!strcmp(line, "SDSHOT")) {
        char nm[16];
        if (sd_write_screen(nm, sizeof(nm))) R("OK %s %lu\n", nm, (unsigned long)last_bytes);
        else R("ERR %s\n", sd_error_text());
        return true;
    }
    if (!strcmp(line, "SDPANO")) {
        sd_series_begin();
        unsigned first = series_id;
        int left, total = series_total;
        do left = sd_series_step(NULL, 0); while (left > 0);
        if (left == 0) R("OK %d IQ%06u..IQ%06u\n", total, first, next_iq - 1);
        else R("ERR %s\n", sd_error_text());
        return true;
    }
    if (!strcmp(line, "SDNETS")) {
        if (sdr_local_wifi_scanning()) {R("ERR busy\n"); return true;} /* фонове сканування з інтерфейсу ще йде */
        wifi_ap_record_t *recs = heap_caps_malloc(20 * sizeof(wifi_ap_record_t), MALLOC_CAP_SPIRAM);
        if (!recs) {R("ERR nomem\n"); return true;}
        int nn = sdr_local_wifi_scan(recs, 20);
        int rows = nn >= 0 ? sd_log_networks(recs, nn) : -1;
        free(recs);
        if (rows >= 0) R("OK %d nets %d rows NETS.CSV\n", nn, rows);
        else R("ERR scan %d %s\n", nn, sd_error_text());
        return true;
    }
    if (!strcmp(line, "SDINTF")) { /* 40 знімків статистики перешкод (як на сторінці) і рядки звіту в INTF.CSV */
        unsigned f0 = sdr_local_freq(), bw0 = sdr_local_bandwidth();
        sdr_local_set_bandwidth(255);
        interf_enter(false); /* звіт команди — завжди зі свіжого збору */
        for (int i = 0; i < 40; i++) interf_step();
        int rows = interf_log_csv();
        sdr_local_set_bandwidth(bw0);
        sdr_local_tune(f0);
        if (rows >= 0) R("OK %d rows INTF.CSV\n", rows);
        else R("ERR %s\n", sd_error_text());
        return true;
    }
#undef R
    return false;
}
