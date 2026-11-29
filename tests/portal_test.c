// portal_test.c - проверка входа в сеть с captive portal (src/watch/portal.c): адреса, разбор HTML-форм,
// кодирование, устойчивость к мусору и (если передан адрес) весь сценарий против tests/portal_mock.py.
//   cmake --build build --target portal_test
// Вручную: ./bin/watch_portal_test              - только проверки без сети
//          ./bin/watch_portal_test http://127.0.0.1:8099 - ещё и вход в поддельный портал
#include "../src/watch/portal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
#define CHECK_STR(a, b) do { const char *_a = (a), *_b = (b); if (strcmp(_a, _b) != 0) { printf("FAIL %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, _a, _b); fails++; } } while (0)

static void resolve_case(const char *base, const char *ref, const char *want)
{
    char out[300];
    bool ok = portal_url_resolve(base, ref, out, sizeof out);
    if (!want) { if (ok) { printf("FAIL resolve(%s, %s) = %s, ожидали отказ\n", base, ref, out); fails++; } return; }
    if (!ok || strcmp(out, want) != 0) { printf("FAIL resolve(%s, %s) = %s, ожидали %s\n", base, ref, ok ? out : "(отказ)", want); fails++; }
}

static void url_tests(void)
{
    const char *b = "http://wifi.local:8080/a/b/login.html?x=1#f";
    resolve_case(b, "https://other.org/z?q=1#frag", "https://other.org/z?q=1");
    resolve_case(b, "//cdn.org/p", "http://cdn.org/p");
    resolve_case(b, "/root", "http://wifi.local:8080/root");
    resolve_case(b, "next.html", "http://wifi.local:8080/a/b/next.html");
    resolve_case(b, "../up.html", "http://wifi.local:8080/a/up.html");
    resolve_case(b, "../../../way/up", "http://wifi.local:8080/way/up");
    resolve_case(b, "./same", "http://wifi.local:8080/a/b/same");
    resolve_case(b, "?y=2", "http://wifi.local:8080/a/b/login.html?y=2");
    resolve_case(b, "", "http://wifi.local:8080/a/b/login.html?x=1");
    resolve_case(b, "#top", "http://wifi.local:8080/a/b/login.html?x=1");
    resolve_case(b, "login?a=../b", "http://wifi.local:8080/a/b/login?a=../b");
    resolve_case("http://h.org", "x", "http://h.org/x");
    resolve_case("http://h.org?q", "x", "http://h.org/x");
    resolve_case(b, "javascript:alert(1)", NULL);
    resolve_case(b, "mailto:a@b.c", NULL);
    resolve_case(b, "ftp://h/x", NULL);
    resolve_case("ftp://h/x", "y", NULL);
    resolve_case(b, "  /spaces  ", "http://wifi.local:8080/spaces");

    char host[64];
    CHECK(portal_url_host("https://user:pw@Host.Org:444/p", host, sizeof host));
    CHECK_STR(host, "Host.Org:444");
    CHECK(!portal_url_host("gopher://x", host, sizeof host));
    char tiny[4];
    CHECK(!portal_url_resolve("http://example.org/", "/very/long/path", tiny, sizeof tiny));
}

static const char LOGIN[] =
    "<!DOCTYPE html><html><head><title> Вход &amp; регистрация </title>"
    "<script>var s = \"<form action='/evil'><input name=evil></form>\"; location.href = '/js-next';</script>"
    "<style>form { color: red }</style></head><body>"
    "<!-- <form action='/comment'><input name=c></form> -->"
    "<form action='/lang' method='get'><select name='l'><option>ru</option></select><input type=submit value=OK></form>"
    "<h2>Вход&nbsp;в сеть</h2><p class=err>Неверный пароль &#33; &#x41;</p>"
    "<form method=POST action='auth/login?old=1' id=f>"
    "<input type=hidden name=csrf value='a&amp;b=c d'>"
    "<label for=u>Логин</label><input id=u name=user value='ivan' maxlength=20>"
    "<label>Пароль <input type=password name=pass></label>"
    "<input type=text name=email placeholder='Почта'>"
    "<input type=text name=honey style='display: none' value=''>"
    "<input type=text name=ro value=fixed readonly>"
    "<input type=text name=off value=x disabled>"
    "<input type=checkbox name=remember value=1 checked> <input type=checkbox name=news value=yes>"
    "<input type=radio name=plan value=a><input type=radio name=plan value=b checked><input type=radio name=plan value=c>"
    "<input type=radio name=pick value=x><input type=radio name=pick value=y>"
    "<select name=lang><option value=ru>Русский<option value=en selected>English</select>"
    "<select name=city><option>Москва</option><option>Тверь</option></select>"
    "<textarea name=note>line1\nline2 &lt;b&gt;</textarea>"
    "<button type=button onclick=go()>JS</button>"
    "<button type=submit name=act value=in>Войти</button>"
    "<button name=act value=reg>Регистрация <b>новая</b></button>"
    "<input type=submit value=\"Гость\">"
    "</form></body></html>";

static int find(const portal_form_t *f, const char *name)
{
    for (int i = 0; i < f->n; i++) if (strcmp(f->f[i].name, name) == 0) return i;
    return -1;
}

static void parse_tests(void)
{
    portal_page_t pg;
    CHECK(portal_parse(LOGIN, "http://portal.net/start/index.html", &pg));
    portal_form_t *f = &pg.form;
    CHECK_STR(pg.title, "Вход & регистрация");
    CHECK_STR(f->action, "http://portal.net/start/auth/login?old=1");
    CHECK(f->post);
    CHECK(strstr(pg.text, "Неверный пароль ! A") != NULL);        // текст страницы с разобранными сущностями
    CHECK(strstr(pg.text, "Вход в сеть") != NULL);                // &nbsp; стал пробелом
    CHECK(strstr(pg.text, "evil") == NULL && strstr(pg.text, "color") == NULL);   // скрипт и стиль в текст не попадают
    CHECK_STR(pg.next_url, "http://portal.net/js-next");    // простое перенаправление из скрипта

    int i;
    CHECK((i = find(f, "csrf")) >= 0 && f->f[i].type == PF_HIDDEN && strcmp(f->f[i].value, "a&b=c d") == 0);
    CHECK((i = find(f, "user")) >= 0 && f->f[i].type == PF_TEXT);
    CHECK_STR(f->f[i].label, "Логин");                            // label for=
    CHECK_STR(f->f[i].value, "ivan");
    CHECK((i = find(f, "pass")) >= 0 && f->f[i].type == PF_PASSWORD);
    CHECK_STR(f->f[i].label, "Пароль");                           // label вокруг поля
    CHECK((i = find(f, "email")) >= 0 && f->f[i].type == PF_TEXT);
    CHECK_STR(f->f[i].label, "Почта");                            // placeholder
    CHECK((i = find(f, "honey")) >= 0 && f->f[i].type == PF_HIDDEN);   // скрытое стилем: уходит пустым
    CHECK((i = find(f, "ro")) >= 0 && f->f[i].type == PF_HIDDEN);      // только для чтения: как есть
    CHECK(find(f, "off") < 0);                                         // disabled не отправляется
    CHECK((i = find(f, "remember")) >= 0 && f->f[i].type == PF_CHECK && f->f[i].checked);
    CHECK((i = find(f, "news")) >= 0 && f->f[i].type == PF_CHECK && !f->f[i].checked);
    CHECK((i = find(f, "plan")) >= 0 && strcmp(f->f[i].value, "b") == 0 && f->f[i].checked);   // радиогруппа: отмеченный
    CHECK((i = find(f, "pick")) >= 0 && !f->f[i].checked);                                      // без выбора: не отправляется
    CHECK((i = find(f, "lang")) >= 0 && strcmp(f->f[i].value, "en") == 0);                     // select: selected
    CHECK((i = find(f, "city")) >= 0 && strcmp(f->f[i].value, "Москва") == 0);                 // select: первый, значение из текста
    CHECK((i = find(f, "note")) >= 0 && strcmp(f->f[i].value, "line1\nline2 <b>") == 0);
    CHECK(find(f, "evil") < 0 && find(f, "c") < 0);

    int act_in = -1, act_reg = -1, guest = -1;
    for (int k = 0; k < f->n; k++) {
        if (f->f[k].type != PF_SUBMIT) continue;
        if (strcmp(f->f[k].value, "in") == 0) act_in = k;
        else if (strcmp(f->f[k].value, "reg") == 0) act_reg = k;
        else guest = k;
    }
    CHECK(act_in >= 0 && strcmp(f->f[act_in].label, "Войти") == 0);
    CHECK(act_reg >= 0 && strcmp(f->f[act_reg].label, "Регистрация новая") == 0);   // текст внутри <b> тоже
    CHECK(guest >= 0 && strcmp(f->f[guest].label, "Гость") == 0);

    // кодирование: порядок, процентное кодирование, флажки, нажатая кнопка
    portal_field_set(f, find(f, "user"), "Иван Петров&Co");
    portal_field_set(f, find(f, "pass"), "p+w=1");
    char *enc = portal_form_encode(f, act_reg);
    CHECK(enc != NULL);
    CHECK(strstr(enc, "csrf=a%26b%3Dc+d&user=%D0%98%D0%B2%D0%B0%D0%BD+%D0%9F%D0%B5%D1%82%D1%80%D0%BE%D0%B2%26Co&pass=p%2Bw%3D1") == enc);
    CHECK(strstr(enc, "remember=1") && !strstr(enc, "news="));
    CHECK(strstr(enc, "plan=b") && !strstr(enc, "pick="));
    CHECK(strstr(enc, "honey=&") != NULL);
    CHECK(strstr(enc, "act=reg") && !strstr(enc, "act=in"));
    CHECK(!strstr(enc, "off=") && !strstr(enc, "Гость"));
    free(enc);
    enc = portal_form_encode(f, -1);
    CHECK(enc && !strstr(enc, "act="));
    free(enc);
    portal_page_free(&pg);
}

static void parse_misc_tests(void)
{
    portal_page_t pg;
    // страница, где форму строит скрипт
    CHECK(!portal_parse("<html><body><div id=app></div><script>render(\"<form><input name=a></form>\")</script></body></html>", "http://h/x", &pg));
    CHECK(pg.next_url[0] == '\0');
    portal_page_free(&pg);

    // <meta refresh> с кавычками и относительным адресом
    CHECK(!portal_parse("<head><META HTTP-EQUIV=\"Refresh\" CONTENT=\"2; URL='../go/login'\"></head>", "http://h/a/b/c", &pg));
    CHECK_STR(pg.next_url, "http://h/a/go/login");
    portal_page_free(&pg);

    // скрипт с конкатенацией и с чужой схемой не считаем адресом
    CHECK(!portal_parse("<script>location.href = '/x?id=' + id; location = 'javascript:void(0)';</script>", "http://h/", &pg));
    CHECK(pg.next_url[0] == '\0');
    portal_page_free(&pg);

    // из нескольких форм выбирается та, где пароль, и форма без видимых полей не выбирается
    CHECK(portal_parse("<form action=/s><input type=text name=q><input type=submit></form>"
                       "<form action=/p><input name=a><input type=password name=b></form>"
                       "<form action=/h><input type=hidden name=z></form>", "http://h/", &pg));
    CHECK_STR(pg.form.action, "http://h/p");
    portal_page_free(&pg);
    CHECK(!portal_parse("<form action=/h><input type=hidden name=z></form>", "http://h/", &pg));
    portal_page_free(&pg);

    // форма «Принять условия»: только скрытое поле и кнопка
    CHECK(portal_parse("<form method=post><input type=hidden name=t value=1><button>Принять</button></form>", "http://h/accept", &pg));
    CHECK_STR(pg.form.action, "http://h/accept");           // action не задан: адрес самой страницы
    CHECK(pg.form.n == 2 && pg.form.f[1].type == PF_SUBMIT);
    CHECK_STR(pg.form.f[1].label, "Принять");
    portal_page_free(&pg);

    // без action и подписей: подписью служит имя поля, кнопка получает «Отправить»
    CHECK(portal_parse("<form><input name=code><input type=submit></form>", "http://h/c", &pg));
    CHECK_STR(pg.form.f[0].label, "code");
    CHECK(pg.form.f[1].type == PF_SUBMIT && strcmp(pg.form.f[1].label, "Отправить") == 0);
    CHECK(!pg.form.post);
    portal_page_free(&pg);

    // очень много полей: лишние отбрасываются, ничего не падает
    char *many = malloc(64 * 1024);
    size_t o = (size_t)sprintf(many, "<form>");
    for (int i = 0; i < 300; i++) o += (size_t)sprintf(many + o, "<input name=f%d value=%d>", i, i);
    strcpy(many + o, "</form>");
    CHECK(portal_parse(many, "http://h/", &pg));
    CHECK(pg.form.n == PORTAL_FIELDS_MAX);
    portal_page_free(&pg);
    free(many);
}

// Устойчивость: любое начало фикстуры и случайный мусор не должны ронять разбор (проверяет AddressSanitizer).
static void robustness_tests(void)
{
    size_t n = strlen(LOGIN);
    char *buf = malloc(n + 1);
    for (size_t cut = 0; cut <= n; cut++) {
        memcpy(buf, LOGIN, cut);
        buf[cut] = '\0';
        portal_page_t pg;
        portal_parse(buf, "http://h/p", &pg);
        portal_page_free(&pg);
    }
    free(buf);
    unsigned seed = 7;
    static const char alphabet[] = "<>/=\"' &;#!-abcdefinptsuvlmo\n";
    for (int round = 0; round < 3000; round++) {
        char junk[400];
        int len = 1 + (int)(seed % 399);
        for (int i = 0; i < len; i++) { seed = seed * 1103515245u + 12345u; junk[i] = alphabet[(seed >> 16) % (sizeof alphabet - 1)]; }
        junk[len] = '\0';
        portal_page_t pg;
        portal_parse(junk, "http://h/p", &pg);
        portal_page_free(&pg);
    }
    portal_page_t pg;
    portal_parse(NULL, "http://h/", &pg);
    portal_page_free(&pg);
    portal_parse("<input name=a>", NULL, &pg);                    // без базового адреса и вне формы
    CHECK(!pg.has_form);
    portal_page_free(&pg);
}

// ---------- весь сценарий против tests/portal_mock.py ----------
static void run_flow(const char *base)
{
    char err[160], probe[200];
    snprintf(probe, sizeof probe, "%s/generate_204", base);
    portal_set_probe_url(probe);

    portal_t *p = portal_new();
    portal_res_t r = portal_start(p, err, sizeof err);
    if (r != PORTAL_FORM) { printf("FAIL start: %d %s\n", r, err); fails++; portal_free(p); return; }
    portal_form_t *f = portal_form(p);
    CHECK(f && f->post);
    CHECK(strstr(portal_url(p), "/login") != NULL);
    CHECK(strstr(f->action, "/step1") != NULL);
    int ph = find(f, "phone"), ag = find(f, "agree"), go = find(f, "go"), tr = find(f, "trap");
    CHECK(ph >= 0 && ag >= 0 && tr >= 0 && f->f[tr].type == PF_HIDDEN);
    CHECK_STR(f->f[ph].label, "Номер телефона");
    CHECK(f->f[ag].type == PF_CHECK && strstr(f->f[ag].label, "Согласен с условиями «Кафе»") != NULL);
    int sub = -1;
    for (int i = 0; i < f->n; i++) if (f->f[i].type == PF_SUBMIT) sub = i;
    CHECK(sub >= 0 && strcmp(f->f[sub].label, "Получить код") == 0 && go == sub);
    CHECK(strstr(portal_page(p)->text, "Добро пожаловать в Wi-Fi Cafe") != NULL);

    // 1. слишком короткий номер: портал возвращает ту же форму с текстом ошибки
    portal_field_set(f, ph, "123");
    f->f[ag].checked = true;
    r = portal_submit(p, sub, err, sizeof err);
    CHECK(r == PORTAL_FORM);
    f = portal_form(p);
    CHECK(f && strstr(portal_page(p)->text, "Неверный номер телефона") != NULL);
    ph = find(f, "phone"); ag = find(f, "agree");

    // 2. нет согласия
    portal_field_set(f, ph, "+79991234567");
    f->f[ag].checked = false;
    r = portal_submit(p, find(f, "go"), err, sizeof err);
    CHECK(r == PORTAL_FORM && strstr(portal_page(p)->text, "Нужно согласие") != NULL);
    f = portal_form(p);
    ph = find(f, "phone"); ag = find(f, "agree");

    // 3. всё верно: портал ведёт на шаг с кодом (редирект 302 после POST)
    portal_field_set(f, ph, "+79991234567");
    f->f[ag].checked = true;
    r = portal_submit(p, find(f, "go"), err, sizeof err);
    if (r != PORTAL_FORM) { printf("FAIL step1: %d %s\n", r, err); fails++; portal_free(p); return; }
    f = portal_form(p);
    CHECK(strstr(portal_url(p), "/code") != NULL);
    int code = find(f, "code");
    CHECK(code >= 0 && strcmp(f->f[code].label, "Код из SMS") == 0);
    CHECK(strstr(portal_page(p)->text, "отправили код") != NULL);

    // 4. неверный код
    portal_field_set(f, code, "0000");
    r = portal_submit(p, -1, err, sizeof err);
    CHECK(r == PORTAL_FORM && strstr(portal_page(p)->text, "Неверный код") != NULL);
    f = portal_form(p);
    code = find(f, "code");

    // 5. верный код: интернет появился
    portal_field_set(f, code, "1234");
    r = portal_submit(p, -1, err, sizeof err);
    if (r != PORTAL_ONLINE) { printf("FAIL final: %d %s\n", r, err); fails++; }
    portal_free(p);

    // после входа проверка сразу говорит «интернет есть»
    p = portal_new();
    CHECK(portal_start(p, err, sizeof err) == PORTAL_ONLINE);
    portal_free(p);
}

static void run_other(const char *base)
{
    char err[160], probe[200];
    portal_t *p;

    // страница, где форму рисует JavaScript: «формы нет», а не падение
    snprintf(probe, sizeof probe, "%s/probe_js", base);
    portal_set_probe_url(probe);
    p = portal_new();
    CHECK(portal_start(p, err, sizeof err) == PORTAL_NOFORM);
    CHECK(portal_form(p) == NULL);
    CHECK_STR(portal_page(p)->title, "Loading");
    portal_free(p);

    // <meta refresh> ведёт на страницу входа
    snprintf(probe, sizeof probe, "%s/probe_meta", base);
    portal_set_probe_url(probe);
    p = portal_new();
    CHECK(portal_start(p, err, sizeof err) == PORTAL_FORM);
    CHECK(strstr(portal_url(p), "/login") != NULL);
    portal_free(p);

    // ответ 511 с формой входа в теле считается страницей входа, а не ошибкой
    snprintf(probe, sizeof probe, "%s/probe_511", base);
    portal_set_probe_url(probe);
    p = portal_new();
    CHECK(portal_start(p, err, sizeof err) == PORTAL_FORM);
    portal_free(p);

    // огромная страница: читаем только начало, не падаем и не упираемся в память
    snprintf(probe, sizeof probe, "%s/big", base);
    portal_set_probe_url(probe);
    p = portal_new();
    CHECK(portal_start(p, err, sizeof err) == PORTAL_NOFORM);
    portal_free(p);

    // 404 и недоступный сервер: понятная ошибка
    snprintf(probe, sizeof probe, "%s/nothing", base);
    portal_set_probe_url(probe);
    p = portal_new();
    CHECK(portal_start(p, err, sizeof err) == PORTAL_ERROR && strstr(err, "404") != NULL);
    portal_free(p);
    portal_set_probe_url("http://127.0.0.1:1/generate_204");
    p = portal_new();
    CHECK(portal_start(p, err, sizeof err) == PORTAL_ERROR && err[0] != '\0');
    portal_free(p);
}

int main(int argc, char **argv)
{
    url_tests();
    parse_tests();
    parse_misc_tests();
    robustness_tests();
    if (argc > 1) {
        run_flow(argv[1]);
        run_other(argv[1]);
    }
    if (fails) { printf("portal_test: %d ошибок\n", fails); return 1; }
    printf("portal_test: всё в порядке%s\n", argc > 1 ? " (с порталом)" : " (без сети)");
    return 0;
}
