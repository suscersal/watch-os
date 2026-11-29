// portal.h - вход в Wi-Fi с «captive portal» (страница входа в браузере, как в кафе, отеле, вузе).
// Часы делают то же, что окно входа на Android: находят страницу портала, показывают её форму на своём экране,
// отправляют введённое владельцем и проверяют, появился ли интернет. Запросы идут с MAC-адреса часов,
// поэтому авторизованным устройством становятся именно часы.
//
// Ядро без LVGL (портативно: ПК через net_curl.c, ESP32 через net_esp.c); экран - portal_ui.c.
//
// Что умеет: форма на обычном HTML (<form>, <input>, <select>, <button>), скрытые токены, куки, редиректы
// (HTTP, <meta refresh>, простой location=\"...\" в скрипте), несколько шагов (логин, потом код из SMS).
// Чего НЕ умеет: страницы, где форму рисует JavaScript (на экране будет «форма не найдена»), капчу и проверку «вы не бот».
// Обхода авторизации тут нет: владелец сам вводит свои данные, как в браузере.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define PORTAL_FIELDS_MAX 24
#define PORTAL_PAGE_MAX   (96 * 1024)    // сколько байт страницы читаем (остальное отбрасываем)

typedef enum {
    PF_TEXT,        // однострочное поле: text, tel, email, number, textarea...
    PF_PASSWORD,
    PF_CHECK,       // флажок (checkbox); отправляется, только если включён
    PF_HIDDEN,      // скрытое поле, а также выпадающий список (выбранный пункт) и радиокнопки: уходит как есть
    PF_SUBMIT,      // кнопка отправки; уходит только нажатая
} portal_ftype_t;

typedef struct {
    portal_ftype_t type;
    char *name;     // имя поля в запросе; "" у кнопки без имени
    char *value;    // значение: PF_TEXT/PF_PASSWORD вводит владелец, у PF_CHECK и PF_SUBMIT - то, что уйдёт при отправке
    char *label;    // подпись для экрана (label, placeholder, aria-label, title, иначе имя)
    bool  checked;  // PF_CHECK: включён; PF_HIDDEN: уйдёт ли поле (у радиогруппы без выбора нет); остальным не нужен
} portal_field_t;

typedef struct {
    char *action;   // абсолютный адрес отправки
    bool  post;     // method=post (иначе get)
    portal_field_t f[PORTAL_FIELDS_MAX];
    int   n;
    char *text;     // видимый текст формы (подсказка вроде «Введите код из SMS» или сообщение об ошибке)
} portal_form_t;

typedef struct {
    bool  has_form;
    portal_form_t form;   // выбранная форма (самая похожая на форму входа)
    char  title[96];      // <title>
    char  text[320];      // видимый текст страницы без подписей и кнопок: часто здесь и стоит сообщение об ошибке
    char  next_url[512];  // куда страница перенаправляет сама (<meta refresh> или location в скрипте), абсолютный; "" - никуда
} portal_page_t;

// ---------- разбор страницы (чистые функции, проверяются tests/portal_test.c) ----------
// Разбирает HTML. base_url нужен, чтобы сделать адреса абсолютными. Возвращает has_form.
// Результат освобождается через portal_page_free.
bool portal_parse(const char *html, const char *base_url, portal_page_t *out);
void portal_page_free(portal_page_t *pg);
bool portal_field_set(portal_form_t *f, int idx, const char *value);       // задать значение (копируется)
// Тело запроса application/x-www-form-urlencoded: все поля, которые отправил бы браузер. submit_idx - индекс нажатой кнопки
// (PF_SUBMIT) или -1. malloc; NULL при нехватке памяти.
char *portal_form_encode(const portal_form_t *f, int submit_idx);

// Склеивает адрес ref (абсолютный, //хост, /путь, ?запрос, относительный) с base. false: схема не http/https или не влезло в n байт.
bool portal_url_resolve(const char *base, const char *ref, char *out, size_t n);
bool portal_url_host(const char *url, char *host, size_t n);               // "хост:порт" без схемы

// ---------- вход ----------
typedef struct portal portal_t;

typedef enum {
    PORTAL_ONLINE,   // интернет есть (вход не нужен или уже выполнен)
    PORTAL_FORM,     // показать форму: portal_form()
    PORTAL_NOFORM,   // страница входа есть, но формы в ней нет (скорее всего, её строит JavaScript)
    PORTAL_ERROR,    // сеть, таймаут, ошибка сервера; текст в err
} portal_res_t;

portal_t *portal_new(void);
void      portal_free(portal_t *p);

// Проверка: запрос на generate_204. 204 - интернет есть; иначе сеть перехватывает запрос, и страница входа загружается
// (с редиректами и куками). Блокирует вызывающий поток на время сетевых запросов (до нескольких секунд).
portal_res_t portal_start(portal_t *p, char *err, size_t errn);

// Отправить текущую форму (submit_idx: индекс нажатой кнопки PF_SUBMIT или -1), загрузить ответ, затем снова проверить интернет.
portal_res_t portal_submit(portal_t *p, int submit_idx, char *err, size_t errn);

portal_form_t *portal_form(portal_t *p);               // текущая форма или NULL
const portal_page_t *portal_page(const portal_t *p);   // последняя загруженная страница
const char *portal_url(const portal_t *p);             // адрес последней загруженной страницы

// Адрес проверки интернета (по умолчанию http://connectivitycheck.gstatic.com/generate_204). Для тестов и своих сетей.
// В симуляторе на ПК его задаёт переменная окружения WATCH_PORTAL_PROBE.
void portal_set_probe_url(const char *url);
