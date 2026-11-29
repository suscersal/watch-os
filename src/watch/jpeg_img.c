#include "jpeg_img.h"
#include "photos.h"
#include <stdlib.h>
#include <string.h>

// Структуры декодера лежат в приватном заголовке, в lvgl.h их нет, а путь к ним различается у ПК и ESP-IDF.
#if __has_include("src/draw/lv_image_decoder_private.h")
#include "src/draw/lv_image_decoder_private.h"
#elif __has_include("draw/lv_image_decoder_private.h")
#include "draw/lv_image_decoder_private.h"
#else
#include "lvgl/src/draw/lv_image_decoder_private.h"
#endif

// Объявлена в src/misc/cache/instance/lv_image_cache.h, которого нет в общем заголовке lvgl.h.
void lv_image_cache_drop(const void *src);

static uint16_t *jpeg_to_rgb565(const lv_image_dsc_t *jpg, int w, int h)
{
    uint16_t *pix = malloc((size_t)w * h * 2);
    if (!pix) return NULL;
    lv_image_decoder_dsc_t dd;
    memset(&dd, 0, sizeof dd);
    lv_image_decoder_args_t args;
    memset(&args, 0, sizeof args);
    args.no_cache = true;
    if (lv_image_decoder_open(&dd, jpg, &args) != LV_RESULT_OK) { free(pix); return NULL; }

    lv_area_t full = { 0, 0, w - 1, h - 1 };
    lv_area_t a = { LV_COORD_MIN, LV_COORD_MIN, LV_COORD_MIN, LV_COORD_MIN };
    bool ok = false;
    while (lv_image_decoder_get_area(&dd, &full, &a) == LV_RESULT_OK) {
        const uint8_t *src = dd.decoded ? dd.decoded->data : NULL;      // блок MCU, пиксели B,G,R подряд
        if (!src || a.x1 < 0 || a.y1 < 0 || a.x1 >= w || a.y1 >= h) break;
        int aw = a.x2 - a.x1 + 1, ah = a.y2 - a.y1 + 1;
        for (int y = 0; y < ah; y++) {
            uint16_t *row = pix + (size_t)(a.y1 + y) * w + a.x1;
            for (int x = 0; x < aw; x++, src += 3)
                row[x] = (uint16_t)(((src[2] & 0xF8) << 8) | ((src[1] & 0xFC) << 3) | (src[0] >> 3));
        }
        if (a.x2 >= w - 1 && a.y2 >= h - 1) { ok = true; break; }
    }
    lv_image_decoder_close(&dd);
    if (!ok) { free(pix); return NULL; }
    return pix;
}

jpeg_img_t *jpeg_img_decode(const uint8_t *d, size_t len, int max_w, int max_h)
{
    int w = 0, h = 0;
    if (!d || !photos_check_jpeg(d, len, max_w, max_h, &w, &h)) return NULL;

    lv_image_dsc_t jpg;                  // временный дескриптор JPEG в памяти (нужен декодеру только на время раскодирования)
    memset(&jpg, 0, sizeof jpg);
    jpg.header.magic = LV_IMAGE_HEADER_MAGIC;
    jpg.header.cf = LV_COLOR_FORMAT_RAW;
    jpg.header.w = (uint32_t)w;          // для JPEG из памяти декодер берёт размеры из заголовка dsc
    jpg.header.h = (uint32_t)h;
    jpg.data = d;
    jpg.data_size = (uint32_t)len;
    uint16_t *pix = jpeg_to_rgb565(&jpg, w, h);
    lv_image_cache_drop(&jpg);
    if (!pix) return NULL;

    jpeg_img_t *b = calloc(1, sizeof *b);
    if (!b) { free(pix); return NULL; }
    b->data = (uint8_t *)pix;
    b->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    b->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    b->dsc.header.w = (uint32_t)w;
    b->dsc.header.h = (uint32_t)h;
    b->dsc.header.stride = (uint32_t)w * 2;
    b->dsc.data = b->data;
    b->dsc.data_size = (uint32_t)((size_t)w * h * 2);
    return b;
}

void jpeg_img_free(jpeg_img_t *b)
{
    if (!b) return;
    lv_image_cache_drop(&b->dsc);
    free(b->data);
    free(b);
}
