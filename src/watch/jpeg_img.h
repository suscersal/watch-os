// jpeg_img.h - JPEG из памяти -> готовые пиксели RGB565 для lv_image.
// Общий код галереи и виджета "image" в JSON-приложениях. Раскодируем один раз сами: декодер TJpgDec в LVGL
// при каждой перерисовке полосы читает файл с начала и рисует кадр десятки секунд.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "lvgl_inc.h"

typedef struct { lv_image_dsc_t dsc; uint8_t *data; } jpeg_img_t;

// d/len - JPEG (baseline). NULL, если не JPEG, не влезает в max_w x max_h или не хватило памяти. d не забирается.
jpeg_img_t *jpeg_img_decode(const uint8_t *d, size_t len, int max_w, int max_h);
void        jpeg_img_free(jpeg_img_t *b);   // сбрасывает запись кэша LVGL и освобождает память; NULL допустим
