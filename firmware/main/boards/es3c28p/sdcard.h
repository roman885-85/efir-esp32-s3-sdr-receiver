/* SD-картка плати ES3C28P: слот microSD на шині SDMMC (4 біти), FAT через esp_vfs_fat, усі буфери в PSRAM.
 * Тека на картці — /sd/EFIR, імена 8.3 (довгі імена вимкнено, щоб не тримати буфери LFN):
 *   IQnnnnnn.CS8 + IQnnnnnn.TXT — знімок IQ 16380 відліків (int8 I,Q по черзі, як CAP16) і опис (частота, швидкість,
 *                                   підсилення, час від запуску, рівень, звідки знято);
 *   SCnnnnnn.PNG                 — знімок екрана 320×240 (PNG без стиснення);
 *   NETS.CSV                     — журнал сканувань мереж Wi-Fi (рядок на мережу, роздільник «;»);
 *   INTF.CSV                     — журнал звітів сторінки «Перешкоди».
 * Команди хоста (receiver.c → board_sd_command): SD? SDLS? SDGET назва SDRM назва SDWIPE SDMOUNT SDIQ [МГц [код]] SDSHOT
 * SDPANO SDNETS SDINTF — для перевірки з комп'ютера без виймання картки (tools/sdcard.py). */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_wifi.h"

#define SD_MOUNT "/sd"
#define SD_DIR SD_MOUNT "/EFIR"
#define SD_NAME_MAX 13 /* 8.3 і NUL */
#define SD_MAX_FILES 400
#define SD_IQ_N 16380u

typedef struct { char name[SD_NAME_MAX]; uint32_t size; } sd_entry_t;

bool sd_init(void);       /* буфери в PSRAM і годинник; картка монтується при першому зверненні (sdcard.c) */
bool sd_mounted(void);
bool sd_remount(void);    /* розмонтувати й змонтувати знову (після заміни картки) */
const char *sd_error_text(void); /* коротко про останню помилку («ESP_ERR_TIMEOUT» = картки немає) */
bool sd_info(uint64_t *total, uint64_t *free_bytes); /* обсяг картки (останнє відоме значення) */

int sd_list(void);                 /* оновити перелік файлів теки → кількість або −1 */
int sd_count(void);
const sd_entry_t *sd_entry(int i); /* i-й запис останнього переліку (новіші першими) */
bool sd_delete(const char *name);
int sd_read(const char *name, uint32_t off, void *buf, int max); /* шматок файла теки (перегляд на пристрої) → прочитано байтів або −1 */
int sd_wipe(void);                 /* видалити всі файли теки → скільки видалено або −1 */

/* Знімок IQ зараз (приймач уже настроєний): divider — код швидкості ESP-SDR (0 = 80, 1 = 40, 6 = 16 MS/s). */
bool sd_write_iq(unsigned divider, const char *origin, char *name_out, int n);
bool sd_write_screen(char *name_out, int n); /* тінь кадру екрана → PNG */
uint32_t sd_last_bytes(void);                /* розмір останнього записаного файла */

int sd_open_append(const char *name, const char *header); /* дескриптор для дописування (заголовок — у новий файл) або −1 */
bool sd_write_line(int fd, const char *s);
void sd_close(int fd);
int sd_log_networks(const wifi_ap_record_t *recs, int n); /* дописати результат сканування → рядків або −1 */

/* Серія знімків IQ з панорами: 11 вікон по 80 МГц × гетеродин −10/+10 МГц (як на сторінці) — по одному знімку за крок,
 * щоб інтерфейс показував поступ і міг перервати. */
void sd_series_begin(void);
bool sd_series_active(void);
int sd_series_step(char *name_out, int n); /* повертає скільки лишилось; 0 — готово; −1 — помилка (серію зупинено) */
int sd_series_progress(int *total);
void sd_series_abort(void);
