// update_res.h - обновление встроенных ресурсов (assets/blob: f00..f23.jpg, music.wav) с GitHub прямо с часов, без перепрошивки.
// Без LVGL (экран - update_app.c). Берутся отдельные файлы последнего релиза; список разрешённых имён общий с приёмом
// по Bluetooth/Wi-Fi (sync_resource_name). Пользовательские данные (data/, apps/, photos, music) не трогаются.
// Файл пишется во временный *.ota.tmp, проверяется размер и sha256 (если GitHub его дал) и только потом атомарно заменяет старый.
#pragma once
#include "update.h"
#include "sync_proto.h"

typedef struct {
    uint8_t  id;            // индекс в таблице sync_resource_name
    uint32_t size;
    char     url[320];      // browser_download_url, только github.com
    char     digest[65];    // sha256 (hex) или пусто
    bool     need;          // нужно скачать (файла нет или он отличается); заполняет update_res_mark
} update_res_item_t;

typedef struct {
    char              tag[64];
    int               count;                       // сколько разрешённых файлов нашлось в релизе
    update_res_item_t items[SYNC_RESOURCE_COUNT];
    int               need_count;                  // сколько из них надо скачать
    uint32_t          need_bytes;
} update_res_set_t;

// Разбор ответа GitHub API (первый релиз). Берутся только файлы из белого списка, ссылки только на github.com, размер до
// SYNC_RESOURCE_MAX_BYTES. false - в релизе нет ни одного ресурса.
bool update_res_parse(const char *json, update_res_set_t *out);

// Отмечает, какие файлы надо скачать: нет на часах, другого размера или (при известном digest) с другим sha256.
void update_res_mark(update_res_set_t *s);

// Запрос последнего релиза + update_res_mark. UPD_OK, UPD_E_NET или UPD_E_FORMAT.
int update_res_check(update_res_set_t *out, char *err, size_t errn);

// Скачивает и заменяет отмеченные файлы по одному. *done_files - сколько заменено (даже при ошибке посередине).
// При ошибке на файле старая версия остаётся нетронутой. Блокирующая; cb - общий прогресс по байтам.
int update_res_install(const update_res_set_t *s, update_progress_cb cb, void *ud, int *done_files, char *err, size_t errn);
