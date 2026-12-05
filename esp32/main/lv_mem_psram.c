// lv_mem_psram.c - память LVGL (объекты, стили, подписи) лежит в PSRAM, а не во внутренней RAM.
// Раньше LVGL брал память через malloc, а ESP-IDF (CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=256) кладёт блоки до 256 байт
// во внутреннюю RAM. Любой виджет, стиль и подпись - как раз такие блоки, поэтому «Диспетчер» и «Проводник» с
// десятками файлов съедали всю внутреннюю RAM, а при отказе выделения часы перезагружались.
// Включается через CONFIG_LV_USE_CUSTOM_MALLOC (sdkconfig.defaults). Если PSRAM не хватило - запасной путь во внутреннюю RAM.
// Без проверки LV_USE_STDLIB_MALLOC: в сборке этого компонента условие оказывалось ложным, файл выходил пустым, и линковка
// падала на lv_malloc_core/lv_mem_init (undefined reference). Функции нужны всегда, пока выбран CUSTOM.
#include "lvgl.h"
#include "esp_heap_caps.h"

#define LV_CAPS_PSRAM (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)

void lv_mem_init(void) {}
void lv_mem_deinit(void) {}

lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes)
{
    LV_UNUSED(mem);
    LV_UNUSED(bytes);
    return NULL;
}

void lv_mem_remove_pool(lv_mem_pool_t pool) { LV_UNUSED(pool); }

void *lv_malloc_core(size_t size)
{
    void *p = heap_caps_malloc(size, LV_CAPS_PSRAM);
    return p ? p : heap_caps_malloc(size, MALLOC_CAP_8BIT);
}

void *lv_realloc_core(void *p, size_t new_size)
{
    void *q = heap_caps_realloc(p, new_size, LV_CAPS_PSRAM);
    return q ? q : heap_caps_realloc(p, new_size, MALLOC_CAP_8BIT);
}

void lv_free_core(void *p) { heap_caps_free(p); }

void lv_mem_monitor_core(lv_mem_monitor_t *mon_p) { LV_UNUSED(mon_p); }

lv_result_t lv_mem_test_core(void) { return LV_RESULT_OK; }
