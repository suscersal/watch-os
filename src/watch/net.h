// net.h - сеть для ядра. Для ПК реализация на libcurl (net_curl.c), для ESP32 будет на esp_http_client.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// HTTP(S) GET. Возвращает malloc-буфер с нулём в конце или NULL (тогда err содержит причину).
// Разрешены только http:// и https://; ответ больше max_size обрывается; таймаут 10 с.
char *net_get(const char *url, size_t max_size, char *err, size_t errn);

// Потоковая загрузка большого файла (прошивка): тело ответа 200 отдаётся кусками в cb, в памяти не копится.
// cb вернул false - загрузка прерывается (err: "write failed"). expect != 0 - размер должен совпасть точно.
// Только https:// (и http:// для проверок на ПК); редиректы следуются. Таймаут на чтение 20 с.
typedef bool (*net_chunk_cb)(const uint8_t *d, size_t n, void *ud);
bool net_download(const char *url, size_t expect, net_chunk_cb cb, void *ud, char *err, size_t errn);

// HTTP POST с телом JSON (для моста ИИ через телефон). Возвращает malloc-буфер с ответом при ЛЮБОМ статусе HTTP
// (статус кладёт в *status), или NULL, если связи нет (тогда err содержит причину). Ответ больше max_size обрывается.
char *net_post_json(const char *url, const char *json, size_t max_size, int timeout_s, int *status, char *err, size_t errn);

// Адрес телефона в сети раздачи: на ESP32 это шлюз Wi-Fi, на ПК 127.0.0.1 (или переменная WATCH_AI_HOST).
bool net_phone_host(char *host, size_t n);

// Один HTTP(S)-запрос для входа в сеть с порталом (portal.c). В отличие от net_get слой НЕ ходит по редиректам и не ведёт куки:
// статус, Location и все Set-Cookie отдаются как есть, а ходить по ним и хранить куки должен вызывающий (portal.c).
typedef struct {
    int    status;            // код HTTP (204, 302, 200...)
    char   location[512];     // заголовок Location или ""
    char   cookies[1536];     // все Set-Cookie, по одному на строку (через '\n'); что не поместилось, отброшено
    char  *body;              // malloc, с нулём в конце; или NULL, если тела нет
    size_t body_len;
    bool   truncated;         // тело длиннее max_body: сохранено начало
} net_http_t;

// method: "GET" или "POST"; headers: строки "Имя: значение" через '\n' или NULL;
// post_body: тело application/x-www-form-urlencoded (только для POST).
// true - ответ получен (при любом статусе); false - связи нет, err содержит причину.
// Тело ответа освобождается через net_http_free (можно вызывать и после неудачи).
bool net_http(const char *method, const char *url, const char *headers, const char *post_body,
              size_t max_body, int timeout_s, net_http_t *out, char *err, size_t errn);
void net_http_free(net_http_t *r);
