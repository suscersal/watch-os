// web_test.c - разбор ответов телефона для браузера (web.c) и вспомогательные функции. Без LVGL, с ASan/UBSan.
#include "web.h"
#include "ai.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

// Подмена связи с телефоном: запоминает путь и тело, отдаёт заготовленный ответ.
static const char *g_reply; static char g_path[32], g_body[512];
char *ai_phone_post(const char *path, const char *body, size_t max, int timeout_s, char *err, size_t errn)
{
    (void)max; (void)timeout_s;
    snprintf(g_path, sizeof g_path, "%s", path);
    snprintf(g_body, sizeof g_body, "%s", body);
    if (!g_reply) { snprintf(err, errn, "Phone app not running"); return NULL; }
    return strdup(g_reply);
}

int main(void)
{
    web_result_t rs[WEB_MAX_RESULTS];
    int n = web_parse_search("{\"results\":[{\"t\":\"Котлин\",\"s\":\"язык\",\"u\":\"https://a.org/\"},{\"t\":\"без адреса\",\"s\":\"x\",\"u\":\"\"},{\"t\":\"B\",\"s\":\"\",\"u\":\"https://b.org/x\"}]}", rs, WEB_MAX_RESULTS);
    CHECK(n == 2 && !strcmp(rs[0].title, "Котлин") && !strcmp(rs[1].url, "https://b.org/x"));
    CHECK(web_parse_search("not json", rs, WEB_MAX_RESULTS) == -1 && web_parse_search("{\"x\":1}", rs, WEB_MAX_RESULTS) == -1);
    CHECK(web_parse_search("{\"results\":[{\"u\":\"a\"},{\"u\":\"b\"},{\"u\":\"c\"}]}", rs, 2) == 2);

    // слишком длинный заголовок режется по границе символа (кириллица - 2 байта)
    char big[400] = "{\"results\":[{\"t\":\"";
    for (int i = 0; i < 100; i++) strcat(big, "я");
    strcat(big, "\",\"u\":\"https://c\"}]}");
    CHECK(web_parse_search(big, rs, WEB_MAX_RESULTS) == 1 && strlen(rs[0].title) == 94 && (unsigned char)rs[0].title[93] == 0x8F);

    web_page_t *pg = malloc(sizeof *pg);
    CHECK(web_parse_page("{\"title\":\"T\",\"n\":3,\"p\":1,\"text\":\"Привет [1]\\nмир\",\"links\":[{\"i\":1,\"t\":\"l1\",\"u\":\"https://x/1\"}]}", pg));
    CHECK(pg->chunks == 3 && pg->chunk == 1 && !strcmp(pg->text, "Привет [1]\nмир") && pg->nlinks == 1 && pg->links[0].idx == 1);
    CHECK(!web_parse_page("oops", pg));
    CHECK(web_parse_page("{\"text\":\"x\"}", pg) && pg->chunks == 1 && pg->nlinks == 0);

    // картинки
    CHECK(web_parse_page("{\"text\":\"x [ф1]\",\"imgs\":[{\"i\":1,\"a\":\"Кот\",\"u\":\"https://i/1.jpg\"},{\"i\":2,\"u\":\"\"}]}", pg) && pg->nimgs == 1 && pg->imgs[0].idx == 1 && !strcmp(pg->imgs[0].alt, "Кот") && !strcmp(pg->imgs[0].url, "https://i/1.jpg"));
    uint8_t raw[16];
    CHECK(web_b64_decode("SGVsbG8=", raw, sizeof raw) == 5 && !memcmp(raw, "Hello", 5));
    CHECK(web_b64_decode("SGVs\nbG8h", raw, sizeof raw) == 6 && !memcmp(raw, "Hello!", 6));
    CHECK(web_b64_decode("SGVsbG8*", raw, sizeof raw) == 0 && web_b64_decode("SGVsbG8=", raw, 3) == 0);
    size_t il = 0;
    uint8_t *im = web_parse_image("{\"w\":1,\"h\":1,\"jpg\":\"/9j/4AAQ\"}", &il);
    CHECK(im && il == 6 && im[0] == 0xFF && im[1] == 0xD8 && im[2] == 0xFF); free(im);
    CHECK(!web_parse_image("{\"w\":1}", &il) && !web_parse_image("bad", &il) && il == 0);

    // запросы
    char err[96] = "";
    g_reply = "{\"results\":[{\"t\":\"A\",\"s\":\"s\",\"u\":\"https://a\"}]}";
    CHECK(web_search("кот \"и\" пёс", rs, WEB_MAX_RESULTS, err, sizeof err) == 1);
    CHECK(!strcmp(g_path, "/search") && strstr(g_body, "\"q\":") && strstr(g_body, "\\\"и\\\""));
    g_reply = "{\"title\":\"T\",\"n\":1,\"p\":0,\"text\":\"t\",\"links\":[]}";
    CHECK(web_page("https://a/b?c=1", 2, pg, err, sizeof err));
    CHECK(!strcmp(g_path, "/page") && strstr(g_body, "\"url\":\"https://a/b?c=1\"") && strstr(g_body, "\"p\":2"));
    g_reply = "{\"w\":1,\"h\":1,\"jpg\":\"/9j/4AAQ\"}";
    im = web_image("https://i/1.jpg", &il, err, sizeof err);
    CHECK(im && il == 6 && !strcmp(g_path, "/img") && strstr(g_body, "\"url\":\"https://i/1.jpg\"")); free(im);
    g_reply = NULL;
    CHECK(web_search("x", rs, WEB_MAX_RESULTS, err, sizeof err) == -1 && !strcmp(err, "Phone app not running"));
    CHECK(!web_page("https://a", 0, pg, err, sizeof err));
    g_reply = "garbage";
    CHECK(web_search("x", rs, WEB_MAX_RESULTS, err, sizeof err) == -1 && !strcmp(err, "Bad answer from phone"));
    free(pg);

    // адрес или поиск
    CHECK(web_looks_like_url("https://a.org") && web_looks_like_url("http://x") && web_looks_like_url("ru.wikipedia.org/wiki/X"));
    CHECK(!web_looks_like_url("как сварить борщ") && !web_looks_like_url("котики") && !web_looks_like_url("a. b") && !web_looks_like_url(".") && !web_looks_like_url("конец."));
    char u[64];
    web_normalize_url("a.org/x", u, sizeof u); CHECK(!strcmp(u, "https://a.org/x"));
    web_normalize_url("http://a.org", u, sizeof u); CHECK(!strcmp(u, "http://a.org"));
    web_host_of("https://ru.wikipedia.org/wiki/X?y=1", u, sizeof u); CHECK(!strcmp(u, "ru.wikipedia.org"));
    web_host_of("a.org", u, sizeof u); CHECK(!strcmp(u, "a.org"));

    printf(fails ? "RESULT: FAIL (%d)\n" : "RESULT: PASS\n", fails);
    return fails != 0;
}
