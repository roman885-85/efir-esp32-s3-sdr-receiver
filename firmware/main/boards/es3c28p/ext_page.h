/* Сторінка «Модулі»: вибір зовнішнього модуля, перевірка, сканування рівня по діапазону, приймання пакетів. */
#pragma once
#include <stdbool.h>
void ext_page_enter(void);
void ext_page_leave(void);
void ext_page_redraw(void);
bool ext_page_step(void);   /* один крок (кілька точок сканування або опитування пакетів) і малювання */
bool ext_page_key(int k);   /* true — клавішу оброблено */
void ext_page_load(void);   /* тип модуля з NVS (викликати один раз при старті) */
int ext_page_type(void);    /* вибраний тип модуля (EXT_*) — для перевірок з хоста: CFG? ext= */
void ext_page_set_type(int t); /* вибір зі списку модулів і SET ext= (зберігається в NVS) */
int ext_page_band(void);       /* вибраний діапазон сканування (індекс у ext_bands) */
void ext_page_set_band(int b); /* вибір діапазону зі списку */
void ext_page_set_preset(int i); /* вибір набору LoRa зі списку (індекс ext_lora_preset_label) */
