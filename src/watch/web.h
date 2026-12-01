// web.h - веб-браузер часов: поиск и страницы приходят с телефона уже упрощёнными (docs/browser.md).
// Телефон (Watch AI) грузит страницу под VPN, убирает скрипты и вёрстку, режет текст на куски по ~1,5 КБ и присылает
// один кусок с его ссылками: часы держат в памяти только его.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define WEB_MAX_RESULTS 8
#define WEB_MAX_LINKS   12
#define WEB_TEXT_MAX    1700     // кусок текста (телефон режет по 1500 байт)
#define WEB_URL_MAX     256

typedef struct { char title[96]; char snippet[160]; char url[WEB_URL_MAX]; } web_result_t;
typedef struct { int idx; char text[64]; char url[WEB_URL_MAX]; } web_link_t;   // idx - номер [n] в тексте
typedef struct {
    char title[96];
    int  chunks, chunk;              // всего кусков и номер этого (с нуля)
    char text[WEB_TEXT_MAX];
    int  nlinks;
    web_link_t links[WEB_MAX_LINKS];
} web_page_t;

// Поиск: сколько результатов найдено (0..max) или -1 (причина в err). Блокирующий вызов.
int  web_search(const char *query, web_result_t *out, int max, char *err, size_t errn);
// Кусок p страницы url. false - причина в err. Блокирующий вызов.
bool web_page(const char *url, int p, web_page_t *out, char *err, size_t errn);

// Похоже ли введённое на адрес сайта (http://..., https://... или слово.домен без пробелов).
bool web_looks_like_url(const char *s);
// Дописывает https://, если схемы нет.
void web_normalize_url(const char *s, char *out, size_t n);
// Адрес без схемы и пути: «ru.wikipedia.org».
void web_host_of(const char *url, char *out, size_t n);

// Разбор ответов телефона (вынесен для тестов).
int  web_parse_search(const char *json, web_result_t *out, int max);
bool web_parse_page(const char *json, web_page_t *out);
