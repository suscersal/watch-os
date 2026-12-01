// web.h - веб-браузер часов: поиск и страницы приходят с телефона уже упрощёнными (docs/browser.md).
// Телефон (Watch AI) грузит страницу под VPN, убирает скрипты и вёрстку, режет текст на куски по ~1,5 КБ и присылает
// один кусок с его ссылками: часы держат в памяти только его.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WEB_MAX_RESULTS 8
#define WEB_MAX_LINKS   12
#define WEB_MAX_IMGS    6
#define WEB_IMG_MAX_JSON (96 * 1024)   // ответ с картинкой: JPEG до ~45 КБ в base64
#define WEB_TEXT_MAX    1700     // кусок текста (телефон режет по 1500 байт)
#define WEB_URL_MAX     256

typedef struct { char title[96]; char snippet[160]; char url[WEB_URL_MAX]; } web_result_t;
typedef struct { int idx; char text[64]; char url[WEB_URL_MAX]; } web_link_t;   // idx - номер [n] в тексте
typedef struct { int idx; char alt[80]; char url[WEB_URL_MAX]; } web_img_t;     // idx - номер [фN] в тексте
typedef struct {
    char title[96];
    int  chunks, chunk;              // всего кусков и номер этого (с нуля)
    char text[WEB_TEXT_MAX];
    int  nlinks;
    web_link_t links[WEB_MAX_LINKS];
    int  nimgs;
    web_img_t imgs[WEB_MAX_IMGS];
} web_page_t;

// Поиск: сколько результатов найдено (0..max) или -1 (причина в err). Блокирующий вызов.
int  web_search(const char *query, web_result_t *out, int max, char *err, size_t errn);
// Кусок p страницы url. false - причина в err. Блокирующий вызов.
bool web_page(const char *url, int p, web_page_t *out, char *err, size_t errn);

// Картинка по адресу: телефон скачивает, уменьшает и присылает baseline-JPEG. malloc-буфер с JPEG (free) и длина в *len,
// NULL при ошибке (причина в err). Блокирующий вызов. Показать: jpeg_img_decode() из jpeg_img.h.
uint8_t *web_image(const char *url, size_t *len, char *err, size_t errn);

// Похоже ли введённое на адрес сайта (http://..., https://... или слово.домен без пробелов).
bool web_looks_like_url(const char *s);
// Дописывает https://, если схемы нет.
void web_normalize_url(const char *s, char *out, size_t n);
// Адрес без схемы и пути: «ru.wikipedia.org».
void web_host_of(const char *url, char *out, size_t n);

// Разбор ответов телефона (вынесен для тестов).
int  web_parse_search(const char *json, web_result_t *out, int max);
bool web_parse_page(const char *json, web_page_t *out);
uint8_t *web_parse_image(const char *json, size_t *len);          // malloc JPEG из {"jpg":"<base64>"} или NULL
size_t web_b64_decode(const char *in, uint8_t *out, size_t outn); // base64 -> байты; 0 при ошибке
