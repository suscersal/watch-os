// browser_app.c - Браузер: строка «поиск или адрес» -> список результатов -> страница простым текстом со ссылками.
// Страницы грузит и упрощает телефон (web.c), часы держат в памяти один кусок текста и его ссылки.
//
// Память. Внутренней RAM на плате мало (~20 КБ свободно), а всё меньше 256 байт malloc кладёт именно в неё
// (CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=256). Поэтому:
//  - всё состояние - одна структура bs_t в PSRAM (она больше 256 байт), статических буферов нет;
//  - стили общие (lv_obj_add_style), а не по несколько lv_obj_set_style_* на каждый объект;
//  - ссылка, фото и результат - это один кликабельный label, а не кнопка с надписями внутри;
//  - тексты и адреса остаются в bs_t, виджеты ссылаются на них по номеру (без strdup на каждую кнопку).
#include "browser_app.h"
#include "jpeg_img.h"
#include "sys_ui.h"
#include "voice_ui.h"
#include "watch_fonts.h"
#include "web.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HIST_MAX 6        // глубина «назад» по ссылкам внутри браузера

#define COL_BLUE   0x4285F4
#define COL_CARD   0x1F2937
#define COL_PRESS  0x374151
#define COL_LINK   0x60A5FA
#define COL_PHOTO  0x34D399
#define COL_DIM    0x9CA3AF

typedef struct {
    lv_obj_t *launcher, *root, *ta;
    lv_obj_t *res_scr;                      // экран результатов (живёт, пока не вернулись на главный)
    lv_obj_t *page_scr, *page_body;         // экран страницы: один на всё чтение, содержимое перестраивается
    lv_obj_t *prev;                         // куда возвращаться со страницы: результаты или главный экран
    web_page_t pg;                          // показанный кусок страницы: подписи ссылаются на его text
    web_result_t res[WEB_MAX_RESULTS];
    int nres;
    char hist[HIST_MAX][WEB_URL_MAX];       // адреса, с которых ушли по ссылке
    int hist_n;
    char cur[WEB_URL_MAX];                  // открытая страница
    int cur_chunk;
    struct { char url[WEB_URL_MAX]; int p, push, active; } nav;     // отложенная навигация
    struct { char url[WEB_URL_MAX]; char alt[80]; int active; } img;
} bs_t;

static bs_t *S;                             // NULL, пока приложение закрыто
static lv_obj_t *g_img_scr;
static jpeg_img_t *g_img;                   // раскодированная картинка (RGB565); живёт, пока открыт экран

static lv_style_t st_res, st_link, st_photo, st_pressed, st_title, st_host, st_dim, st_text;
static bool styles_ready;

static void card_style(lv_style_t *s, uint32_t fg, int height)
{
    lv_style_init(s);
    lv_style_set_width(s, lv_pct(100));
    lv_style_set_height(s, height);
    lv_style_set_bg_opa(s, LV_OPA_COVER);
    lv_style_set_bg_color(s, lv_color_hex(COL_CARD));
    lv_style_set_radius(s, 14);
    lv_style_set_pad_all(s, 10);
    lv_style_set_text_color(s, lv_color_hex(fg));
}

static void text_style(lv_style_t *s, uint32_t fg, const lv_font_t *font)
{
    lv_style_init(s);
    lv_style_set_width(s, lv_pct(100));
    lv_style_set_text_color(s, lv_color_hex(fg));
    if (font) lv_style_set_text_font(s, font);
}

static void styles_init(void)
{
    if (styles_ready) return;
    styles_ready = true;
    card_style(&st_res, COL_LINK, 96);
    card_style(&st_link, COL_LINK, 76);
    card_style(&st_photo, COL_PHOTO, 76);
    lv_style_init(&st_pressed);
    lv_style_set_bg_color(&st_pressed, lv_color_hex(COL_PRESS));
    text_style(&st_title, 0xFFFFFF, WATCH_FONT_BOLD_S);
    text_style(&st_host, 0x22C55E, WATCH_FONT_SMALL);
    text_style(&st_dim, COL_DIM, WATCH_FONT_SMALL);
    text_style(&st_text, 0xD1D5DB, NULL);
}

static lv_obj_t *slabel(lv_obj_t *p, const char *t, lv_style_t *st, bool is_static)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_add_style(l, st, 0);
    if (is_static) lv_label_set_text_static(l, t); else lv_label_set_text(l, t);
    return l;
}

// Кликабельная карточка из одного label. Текст копируется (адреса остаются в bs_t, в событие идёт номер).
static lv_obj_t *card(lv_obj_t *p, const char *t, lv_style_t *st, lv_event_cb_t cb, int idx)
{
    lv_obj_t *l = slabel(p, t, st, false);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_add_flag(l, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_style(l, &st_pressed, LV_STATE_PRESSED);
    lv_obj_add_event_cb(l, cb, LV_EVENT_CLICKED, (void *)(intptr_t)idx);
    return l;
}

static lv_obj_t *button(lv_obj_t *p, const char *text, uint32_t bg, uint32_t fg, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_button_create(p);
    lv_obj_set_size(b, lv_pct(100), 48);
    lv_obj_set_style_radius(b, 24, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(fg), 0);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}

static void column(lv_obj_t *body)
{
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(body, 8, 0);
}

// ---------- Закрытие ----------

static void root_deleted_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    free(S);                                // экраны страницы и результатов к этому моменту уже удалены
    S = NULL;
}
static void res_deleted_cb(lv_event_t *e)  { LV_UNUSED(e); if (S) S->res_scr = NULL; }
static void page_deleted_cb(lv_event_t *e) { LV_UNUSED(e); if (S) { S->page_scr = S->page_body = NULL; S->hist_n = 0; } }

static void exit_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (S) lv_screen_load_anim(S->launcher, sys_exit_anim(), 200, 0, true);
}

// ---------- Просмотр картинки ----------

static void img_deleted_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    jpeg_img_free(g_img);
    g_img = NULL;
    g_img_scr = NULL;
}

static void img_back_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (!S) return;
    lv_screen_load_anim(S->page_scr ? S->page_scr : S->root, LV_SCREEN_LOAD_ANIM_MOVE_RIGHT, 200, 0, true);   // экран картинки удаляется
}

static void img_async(void *ud)
{
    LV_UNUSED(ud);
    if (!S) return;
    S->img.active = 0;
    char err[96] = "";
    sys_toast("Загружаю фото...");
    lv_refr_now(NULL);
    size_t n = 0;
    uint8_t *jpg = web_image(S->img.url, &n, err, sizeof err);
    if (!jpg) { sys_toast(err); return; }
    jpeg_img_t *b = jpeg_img_decode(jpg, n, 4096, 4096);
    free(jpg);                                              // дальше нужны только пиксели
    if (!b) { sys_toast("Не удалось показать фото"); return; }

    if (g_img_scr) lv_obj_delete(g_img_scr);               // на случай, если прошлый экран картинки ещё жив (освободит g_img)
    lv_obj_t *body;
    lv_obj_t *scr = sys_screen_create("Фото", img_back_cb, &body);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *im = lv_image_create(body);
    lv_image_set_src(im, &b->dsc);
    if (S->img.alt[0]) slabel(body, S->img.alt, &st_dim, false);
    g_img = b;
    g_img_scr = scr;
    lv_obj_add_event_cb(scr, img_deleted_cb, LV_EVENT_DELETE, NULL);
    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);                 // страница живёт
}

static void photo_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (!S || i < 0 || i >= S->pg.nimgs) return;
    snprintf(S->img.url, sizeof S->img.url, "%s", S->pg.imgs[i].url);
    snprintf(S->img.alt, sizeof S->img.alt, "%s", S->pg.imgs[i].alt);
    if (!S->img.active) { S->img.active = 1; lv_async_call(img_async, NULL); }
}

// ---------- Страница ----------

static void nav_async(void *ud);
static void request_page(const char *url, int p, int push)
{
    if (!S) return;
    snprintf(S->nav.url, sizeof S->nav.url, "%s", url);   // url может лежать в hist/cur/pg: копия до перестройки
    S->nav.p = p;
    S->nav.push = push;
    if (!S->nav.active) { S->nav.active = 1; lv_async_call(nav_async, NULL); }
}

static void link_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (S && i >= 0 && i < S->pg.nlinks) request_page(S->pg.links[i].url, 0, 1);
}

static void chunk_cb(lv_event_t *e)
{
    int step = (int)(intptr_t)lv_event_get_user_data(e);
    if (S) request_page(S->cur, S->cur_chunk + step, 0);
}

static void page_back_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (!S) return;
    if (S->hist_n > 0) {
        char url[WEB_URL_MAX];
        snprintf(url, sizeof url, "%s", S->hist[--S->hist_n]);
        request_page(url, 0, 0);
        return;
    }
    lv_screen_load_anim(S->prev ? S->prev : S->root, LV_SCREEN_LOAD_ANIM_MOVE_RIGHT, 200, 0, true);   // страница удаляется
}

// Тело страницы уже очищено, S->pg заполнена.
static void build_page(const char *url)
{
    lv_obj_t *body = S->page_body;
    const web_page_t *pg = &S->pg;
    column(body);
    char host[96];
    web_host_of(url, host, sizeof host);
    if (pg->title[0]) slabel(body, pg->title, &st_title, true);
    else slabel(body, host, &st_title, false);
    slabel(body, host, &st_host, false);
    slabel(body, pg->text[0] ? pg->text : "(пусто)", &st_text, true);   // текст не копируется: он лежит в S->pg

    if (pg->chunks > 1) {
        lv_obj_t *row = lv_obj_create(body);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, lv_pct(100), 52);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        char cnt[24];
        snprintf(cnt, sizeof cnt, "%d / %d", pg->chunk + 1, pg->chunks);
        for (int i = 0; i < 3; i++) {
            if (i == 1) {
                lv_obj_t *c = lv_label_create(row);
                lv_label_set_text(c, cnt);
                lv_obj_set_style_text_color(c, lv_color_hex(COL_DIM), 0);
                continue;
            }
            int step = i == 0 ? -1 : 1;
            lv_obj_t *b = button(row, step < 0 ? LV_SYMBOL_LEFT : LV_SYMBOL_RIGHT, COL_BLUE, 0xFFFFFF, chunk_cb, (void *)(intptr_t)step);
            lv_obj_set_size(b, 90, 44);
            if ((step < 0 && pg->chunk == 0) || (step > 0 && pg->chunk + 1 >= pg->chunks)) {
                lv_obj_add_state(b, LV_STATE_DISABLED);
                lv_obj_set_style_bg_opa(b, LV_OPA_40, 0);
            }
        }
    }
    char t[112];
    if (pg->nlinks > 0) {
        slabel(body, "Ссылки", &st_dim, true);
        for (int i = 0; i < pg->nlinks; i++) {
            snprintf(t, sizeof t, "[%d] %s", pg->links[i].idx, pg->links[i].text);
            card(body, t, &st_link, link_cb, i);
        }
    }
    if (pg->nimgs > 0) {
        slabel(body, "Фото", &st_dim, true);
        for (int i = 0; i < pg->nimgs; i++) {
            snprintf(t, sizeof t, LV_SYMBOL_IMAGE " [ф%d] %s", pg->imgs[i].idx, pg->imgs[i].alt);
            card(body, t, &st_photo, photo_cb, i);
        }
    }
    lv_obj_scroll_to_y(body, 0, LV_ANIM_OFF);
}

static void nav_async(void *ud)
{
    LV_UNUSED(ud);
    if (!S) return;
    S->nav.active = 0;
    char url[WEB_URL_MAX], err[96] = "";
    snprintf(url, sizeof url, "%s", S->nav.url);
    int p = S->nav.p < 0 ? 0 : S->nav.p, push = S->nav.push;

    sys_toast("Загружаю...");
    lv_refr_now(NULL);                                       // запрос блокирующий: сначала рисуем статус
    web_page_t *pg = malloc(sizeof *pg);                     // временный: старая страница на экране ссылается на S->pg
    if (!pg) { sys_toast("Нет памяти"); return; }
    if (!web_page(url, p, pg, err, sizeof err)) { sys_toast(err); free(pg); return; }

    if (push && S->cur[0] && S->page_scr) {
        if (S->hist_n == HIST_MAX) { memmove(S->hist[0], S->hist[1], sizeof S->hist[0] * (HIST_MAX - 1)); S->hist_n--; }
        snprintf(S->hist[S->hist_n++], sizeof S->hist[0], "%s", S->cur);
    }
    snprintf(S->cur, sizeof S->cur, "%s", url);
    S->cur_chunk = pg->chunk;

    if (!S->page_scr) {
        S->hist_n = 0;
        S->page_scr = sys_screen_create("Страница", page_back_cb, &S->page_body);
        lv_obj_add_event_cb(S->page_scr, page_deleted_cb, LV_EVENT_DELETE, NULL);
        lv_screen_load_anim(S->page_scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);     // предыдущий экран живёт
    }
    lv_obj_clean(S->page_body);                              // подписи со ссылками на старый S->pg.text удалены
    memcpy(&S->pg, pg, sizeof S->pg);
    free(pg);
    build_page(url);
}

// ---------- Результаты поиска ----------

static void result_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (S && i >= 0 && i < S->nres) request_page(S->res[i].url, 0, 0);
}

static void res_back_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (S) lv_screen_load_anim(S->root, LV_SCREEN_LOAD_ANIM_MOVE_RIGHT, 200, 0, true);   // результаты удаляются
}

static void show_results(const char *query)
{
    lv_obj_t *body;
    lv_obj_t *scr = sys_screen_create("Результаты", res_back_cb, &body);
    column(body);
    slabel(body, query, &st_dim, false);
    for (int i = 0; i < S->nres; i++) {
        char host[96], t[WEB_URL_MAX];
        web_host_of(S->res[i].url, host, sizeof host);
        snprintf(t, sizeof t, "%s\n%s", S->res[i].title, host);
        card(body, t, &st_res, result_cb, i);
    }
    if (S->nres == 0) slabel(body, "Ничего не найдено", &st_dim, true);
    S->res_scr = scr;
    S->prev = scr;
    lv_obj_add_event_cb(scr, res_deleted_cb, LV_EVENT_DELETE, NULL);
    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);              // главный экран живёт
}

// ---------- Главный экран ----------

static void go_async(void *ud)
{
    LV_UNUSED(ud);
    if (!S || !S->ta) return;
    char q[200];
    snprintf(q, sizeof q, "%s", lv_textarea_get_text(S->ta));
    char *s = q;
    while (*s == ' ') s++;
    size_t l = strlen(s);
    while (l && s[l - 1] == ' ') s[--l] = '\0';
    if (!*s) { sys_toast("Введите запрос или адрес"); return; }
    sys_keyboard_hide();

    if (web_looks_like_url(s)) {
        char url[WEB_URL_MAX];
        web_normalize_url(s, url, sizeof url);
        S->prev = S->root;
        request_page(url, 0, 0);
        return;
    }
    char err[96] = "";
    sys_toast("Ищу...");
    lv_refr_now(NULL);
    int n = web_search(s, S->res, WEB_MAX_RESULTS, err, sizeof err);
    if (n < 0) { sys_toast(err); return; }
    S->nres = n;
    show_results(s);
}

static void go_cb(lv_event_t *e) { LV_UNUSED(e); lv_async_call(go_async, NULL); }

static void ta_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_FOCUSED || c == LV_EVENT_CLICKED) sys_keyboard_attach(lv_event_get_target_obj(e));
    else if (c == LV_EVENT_READY) lv_async_call(go_async, NULL);      // Enter на клавиатуре
}

static void voice_done(bool ok, const char *text, void *ud)
{
    LV_UNUSED(ud);
    if (!S || !S->ta) return;                           // приложение закрыли, пока шла запись
    if (!ok) { if (text && text[0]) sys_toast(text); return; }
    lv_textarea_set_text(S->ta, text);
    lv_async_call(go_async, NULL);
}

static void voice_btn_cb(lv_event_t *e) { LV_UNUSED(e); voice_listen(voice_done, NULL); }

void browser_open(lv_obj_t *launcher)
{
    free(S);                                            // на случай, если прошлый запуск не дошёл до root_deleted_cb
    S = calloc(1, sizeof *S);                           // больше 256 байт: уходит в PSRAM, а не во внутреннюю RAM
    if (!S) { sys_toast("Нет памяти"); return; }
    styles_init();
    S->launcher = launcher;

    lv_obj_t *body;
    S->root = sys_screen_create_root("Браузер", exit_cb, &body);
    lv_obj_add_event_cb(S->root, root_deleted_cb, LV_EVENT_DELETE, NULL);
    column(body);
    S->prev = S->root;

    S->ta = lv_textarea_create(body);
    lv_obj_set_width(S->ta, lv_pct(100));
    lv_textarea_set_one_line(S->ta, true);
    lv_textarea_set_max_length(S->ta, 180);
    lv_textarea_set_placeholder_text(S->ta, "Поиск или адрес сайта");
    lv_obj_set_style_bg_color(S->ta, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_text_color(S->ta, lv_color_white(), 0);
    lv_obj_set_style_text_color(S->ta, lv_color_hex(COL_DIM), LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_border_width(S->ta, 0, 0);
    lv_obj_set_style_radius(S->ta, 20, 0);
    lv_obj_set_style_pad_all(S->ta, 14, 0);
    lv_obj_add_event_cb(S->ta, ta_cb, LV_EVENT_ALL, NULL);

    button(body, "Найти", COL_BLUE, 0xFFFFFF, go_cb, NULL);
    button(body, LV_SYMBOL_AUDIO " Голосом", COL_CARD, 0xFFFFFF, voice_btn_cb, NULL);
    slabel(body, "Страницы упрощаются на телефоне: только текст и ссылки. Нужно приложение Watch AI.", &st_dim, true);

    lv_screen_load_anim(S->root, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
}
