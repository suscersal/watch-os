// update.h - обновление прошивки с GitHub: узнать последний релиз, скачать watch_os.bin прямо в неактивный OTA-слот.
// Без LVGL (экран - update_app.c), поэтому проверяется тестом на ПК (tests/update_test.c).
//
// Откуда: релизы репозитория UPDATE_REPO. CI (.github/workflows/esp32.yml) публикует каждую сборку main как пред-релиз
// build-<коммит> и кладёт в неё watch_os.bin, поэтому берём САМЫЙ НОВЫЙ релиз, включая пред-релизы.
// Защита: HTTPS с проверкой сертификата; ссылка обязана вести на github.com; если у файла в релизе есть sha256 (поле digest),
// он сверяется ДО того, как слот станет загрузочным; ota_esp.c дополнительно проверяет, что это образ этого же проекта,
// esp_ota_end проверяет SHA-256 образа, а при сбое новой прошивки загрузчик откатывается сам.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef WATCH_UPDATE_REPO
#define WATCH_UPDATE_REPO "suscersal/watch-os"
#endif
#define UPDATE_REPO WATCH_UPDATE_REPO

enum { UPD_OK = 0, UPD_E_NET, UPD_E_NOOTA, UPD_E_BATTERY, UPD_E_SIZE, UPD_E_HASH, UPD_E_WRITE, UPD_E_FORMAT, UPD_E_SPACE };

typedef struct {
    char     tag[64];       // tag_name: "build-a6e6d84" или "v0.2.0"
    char     sha[48];       // target_commitish: полный хеш коммита (или имя ветки)
    char     url[320];      // browser_download_url файла watch_os.bin
    char     digest[65];    // sha256 файла (hex, нижний регистр) или пусто, если GitHub его не дал
    uint32_t size;          // размер watch_os.bin
    bool     prerelease;
} update_info_t;

// Разбирает ответ GitHub API: массив релизов (берётся первый) или один релиз. false - нет релиза с watch_os.bin.
bool update_parse_release(const char *json, update_info_t *out);

// Эта версия уже установлена? running - версия запущенной прошивки (plat_sysinfo().version: git describe, например "a6e6d84").
// Сборка с локальными правками ("-dirty") и неизвестная версия считаются НЕ совпавшими: обновление предложат.
bool update_is_installed(const update_info_t *u, const char *running);

// Совпадает ли запущенная прошивка с файлом релиза по SHA-256 (не зависит от строки версии, которую можно получить неверной:
// старая сборка, локальная сборка, устаревший git describe). 1 - совпадает, 0 - нет, -1 - узнать нельзя (нет digest у релиза
// или платформа не умеет читать слот): тогда решает update_is_installed().
int update_running_matches(const update_info_t *u);

// Запрос последнего релиза. UPD_OK или UPD_E_NET (err - причина) / UPD_E_FORMAT.
int update_check(update_info_t *out, char *err, size_t errn);

typedef void (*update_progress_cb)(uint32_t done, uint32_t total, void *ud);

// Скачивает и ставит: проверка платформы, размера и заряда (от 30% или на зарядке), запись в слот, sha256, ota_end,
// перезагрузка через пару секунд. Блокирующая; cb вызывается по ходу загрузки. UPD_OK или код ошибки (err - подробности).
int update_install(const update_info_t *u, update_progress_cb cb, void *ud, char *err, size_t errn);
