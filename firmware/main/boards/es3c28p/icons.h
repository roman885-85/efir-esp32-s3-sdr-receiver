/* Значки: великі анімовані для плиток головного екрана й малі для кнопок нижнього ряду. Малюються примітивами
 * (лінії, кола, дуги, трикутники) прямо в буфер смуги; кольори — готові RGB565 з cp_rgb (порядок байтів панелі). */
#pragma once
#include <stdint.h>
enum { ICON_SPEC, ICON_PANO, ICON_LISTEN, ICON_CHAN, ICON_INTERF, ICON_HUNT, ICON_DECODE, ICON_EXT, ICON_SET, ICON_HELP, ICON_SMART, ICON_COUNT };
/* rgb — колір плитки; t — час у секундах: анімації плавні й спокійні, швидкість не залежить від частоти кадрів. */
void icon_draw(int kind, uint16_t *buf, int w, int h, int cx, int cy, float t, const uint8_t rgb[3]);
enum { SI_HOME, SI_MORE, SI_LEFT, SI_RIGHT, SI_BACK, SI_UP, SI_DOWN, SI_SPEAKER, SI_TRASH, SI_PAUSE, SI_SPEC, SI_BARS, SI_WIFI,
       SI_BOLT, SI_RESET, SI_TARGET, SI_LOCK, SI_NOTE, SI_CHIP, SI_CHECK, SI_RADAR, SI_GEAR, SI_WAVE, SI_KEYPAD, SI_INFO, SI_EXPAND, SI_COUNT };
/* Малий значок ~18×18 з центром (cx, cy); c — колір, bg — тло (для вирізів). */
void icon_small(int kind, uint16_t *buf, int w, int h, int cx, int cy, uint16_t c, uint16_t bg);
/* Батарея в шапці: контур 22×11 з носиком, заповнення за рівнем, блискавка при заряджанні. */
void icon_battery(uint16_t *buf, int w, int h, int x, int y, int pct, int charging, uint16_t fill, uint16_t edge, uint16_t bolt);
