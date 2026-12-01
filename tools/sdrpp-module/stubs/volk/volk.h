/* Мінімальний stub volk/volk.h: лише символи, які використовують заголовки ядра SDR++ (dsp/buffer).
 * Реальні функції резолвляться у рантаймі з libvolk, що її вже завантажив застосунок SDR++ (-undefined dynamic_lookup). */
#pragma once
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
void*  volk_malloc(size_t size, size_t alignment);
void   volk_free(void* ptr);
size_t volk_get_alignment(void);
#ifdef __cplusplus
}
#endif
