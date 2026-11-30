// timesync_parse.h - разбор ответа сервера времени (формат worldtimeapi.org/api/ip) для синхронизации по HTTP.
// Чистая функция без сети и LVGL: общая для ESP32 (esp32/main/time_http.c) и проверяется тестом на ПК.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// Достаёт из JSON поля "unixtime" (секунды, UTC) и "utc_offset" ("+03:00", "-0430", "Z"; смещение в минутах).
// Возвращает false, если ответ не JSON (например, страница портала), поля нет или время раньше 2017 года.
bool timesync_parse(const char *json, int64_t *unix_s, int *tz_min);
