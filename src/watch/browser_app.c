// browser_app.c - Браузер: строка «поиск или адрес» -> список результатов -> страница простым текстом со ссылками.
// Страницы грузит и упрощает телефон (web.c), часы держат в памяти один кусок текста и его ссылки.
#include "browser_app.h"
#include "jpeg_img.h"
#include "sys_ui.h"
#include "voice_ui.h"
#include "watch_fonts.h"
#include "web.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HIST_MAX 8        // глубина «назад» по ссылкам внутри браузера

#define COL_BLUE   0x4285F4
#define COL_CARD   0x1F2937
#define COL_LINK   0x60A5FA
#define COL_DIM    0x9CA3AF

static lv_obj_t *g_launcher, *g_root, *g_ta;
static lv_obj_t *g_res_scr;                 // экран результатов (живёт, пока не вернулись на главный)
static lv_obj_t *g_page_scr, *g_page_body;  // экран страницы: один на всё чтение, содержимое перестраивается
static lv_obj_t *g_prev;                    // куда возвращаться со страницы: результаты или главный экран

static char g_hist[HIST_MAX][WEB_URL_MAX];  // адреса, с которых ушли по ссылке
static int  g_hist_n;
static char g_cur[WEB_URL_MAX];             // открытая страница
static int  g_cur_chunk;

// Отложенная навигация: кнопку, чей обработчик работает, из него же не удаляем.
static struct { char url[WEB_URL_MAX]; int p; int push; int active; } g_nav;

static void root_deleted_cb(lv_event_t *e)  { LV_UNUSED(e); g_root = g_ta = NULL; }
static void res_deleted_cb(lv_event_t *e)   { LV_UNUSED(e); g_res_scr = NULL; }
static void page_deleted_cb(lv_event_t *e)  { LV_UNUSED(e); g_page_scr = g_page_body = NULL; g_hist_n = 0; }

static void exit_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    lv_screen_load_anim(g_launcher, sys_exit_anim(), 200, 0, true);
}

static lv_obj_t *label(lv_obj_t *p, const char *t, uint32_t color, const lv_font_t *font)
{
    lv_obj_t *l = lv_label_create(p);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_text(l, t);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    if (font) lv_obj_set_style_text_font(l, font, 0);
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

static void free_ud_cb(lv_event_t *e) { free(lv_event_get_user_data(e)); }   // адрес лежит в malloc-копии, пока жива кнопка

// ---------- Просмотр картинки ----------

static lv_obj_t *g_img_scr;
static jpeg_img_t *g_img;                  // раскодированная картинка (RGB565); живёт, пока открыт экран
static struct { char url[WEB_URL_MAX]; char alt[80]; int active; } g_imgreq;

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
    lv_screen_load_anim(g_page_scr ? g_page_scr : g_root, LV_SCREEN_LOAD_ANIM_MOVE_RIGHT, 200, 0, true);   // экран картинки удаляется
}

static void img_async(void *ud)
{
    LV_UNUSED(ud);
    g_imgreq.active = 0;
    char err[96] = "";
    sys_toast("Загружаю фото...");
    lv_refr_now(NULL);
    size_t n = 0;
    uint8_t *jpg = web_image(g_imgreq.url, &n, err, sizeof err);
    if (!jpg) { sys_toast(err); return; }
    jpeg_img_t *b = jpeg_img_decode(jpg, n, 4096, 4096);
    free(jpg);                                              // дальше нужны только пиксели
    if (!b) { sys_toast("Не удалось показать фото"); return; }

    lv_obj_t *body;
    lv_obj_t *scr = sys_screen_create("Фото", img_back_cb, &body);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(body, 8, 0);
    lv_obj_t *im = lv_image_create(body);
    lv_image_set_src(im, &b->dsc);
    if (g_imgreq.alt[0]) label(body, g_imgreq.alt, COL_DIM, WATCH_FONT_SMALL);
    if (g_img_scr) lv_obj_delete(g_img_scr);               // на случай, если прошлый экран картинки ещё жив
    jpeg_img_free(g_img);
    g_img = b;
    g_img_scr = scr;
    lv_obj_add_event_cb(scr, img_deleted_cb, LV_EVENT_DELETE, NULL);
    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);                 // страница живёт
}

static void img_cb(lv_event_t *e)
{
    const web_img_t *m = lv_event_get_user_data(e);         // копия в malloc, живёт, пока жива кнопка
    snprintf(g_imgreq.url, sizeof g_imgreq.url, "%s", m->url);
    snprintf(g_imgreq.alt, sizeof g_imgreq.alt, "%s", m->alt);
    if (!g_imgreq.active) { g_imgreq.active = 1; lv_async_call(img_async, NULL); }
}

// ---------- Страница ----------

static void nav_async(void *ud);
static void request_page(const char *url, int p, int push)
{
    snprintf(g_nav.url, sizeof g_nav.url, "%s", url);   // url может лежать в g_hist или g_cur: копия до перестройки
    g_nav.p = p;
    g_nav.push = push;
    if (!g_nav.active) { g_nav.active = 1; lv_async_call(nav_async, NULL); }
}

static void link_cb(lv_event_t *e)
{
    const char *url = lv_event_get_user_data(e);        // request_page копирует адрес до перестройки страницы
    request_page(url, 0, 1);
}

static void chunk_cb(lv_event_t *e)
{
    int step = (int)(intptr_t)lv_event_get_user_data(e);
    request_page(g_cur, g_cur_chunk + step, 0);
}

static void page_back_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (g_hist_n > 0) {
        char url[WEB_URL_MAX];
        snprintf(url, sizeof url, "%s", g_hist[--g_hist_n]);
        request_page(url, 0, 0);
        return;
    }
    lv_screen_load_anim(g_prev ? g_prev : g_root, LV_SCREEN_LOAD_ANIM_MOVE_RIGHT, 200, 0, true);   // страница удаляется
}

static void build_page(const web_page_t *pg, const char *url)
{
    lv_obj_clean(g_page_body);
    column(g_page_body);
    char host[96];
    web_host_of(url, host, sizeof host);
    label(g_page_body, pg->title[0] ? pg->title : host, 0xFFFFFF, WATCH_FONT_BOLD_S);
    label(g_page_body, host, 0x22C55E, WATCH_FONT_SMALL);
    label(g_page_body, pg->text[0] ? pg->text : "(пусто)", 0xD1D5DB, NULL);

    if (pg->chunks > 1) {
        lv_obj_t *row = lv_obj_create(g_page_body);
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
    if (pg->nlinks > 0) {
        label(g_page_body, "Ссылки", COL_DIM, WATCH_FONT_SMALL);
        for (int i = 0; i < pg->nlinks; i++) {
            lv_obj_t *b = lv_button_create(g_page_body);
            lv_obj_set_size(b, lv_pct(100), LV_SIZE_CONTENT);
            lv_obj_set_style_radius(b, 14, 0);
            lv_obj_set_style_shadow_width(b, 0, 0);
            lv_obj_set_style_bg_color(b, lv_color_hex(COL_CARD), 0);
            lv_obj_set_style_pad_all(b, 10, 0);
            char t[80];
            snprintf(t, sizeof t, "[%d] %s", pg->links[i].idx, pg->links[i].text);
            lv_obj_t *l = label(b, t, COL_LINK, NULL);
            lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
            lv_obj_set_height(l, 52);
            char *u = strdup(pg->links[i].url);
            lv_obj_add_event_cb(b, link_cb, LV_EVENT_CLICKED, u);
            lv_obj_add_event_cb(b, free_ud_cb, LV_EVENT_DELETE, u);
        }
    }
    if (pg->nimgs > 0) {
        label(g_page_body, "Фото", COL_DIM, WATCH_FONT_SMALL);
        for (int i = 0; i < pg->nimgs; i++) {
            lv_obj_t *b = lv_button_create(g_page_body);
            lv_obj_set_size(b, lv_pct(100), LV_SIZE_CONTENT);
            lv_obj_set_style_radius(b, 14, 0);
            lv_obj_set_style_shadow_width(b, 0, 0);
            lv_obj_set_style_bg_color(b, lv_color_hex(COL_CARD), 0);
            lv_obj_set_style_pad_all(b, 10, 0);
            char t[112];
            snprintf(t, sizeof t, LV_SYMBOL_IMAGE " [ф%d] %s", pg->imgs[i].idx, pg->imgs[i].alt);
            lv_obj_t *l = label(b, t, 0x34D399, NULL);
            lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
            lv_obj_set_height(l, 52);
            web_img_t *m = malloc(sizeof *m);
            if (!m) continue;
            *m = pg->imgs[i];
            lv_obj_add_event_cb(b, img_cb, LV_EVENT_CLICKED, m);
            lv_obj_add_event_cb(b, free_ud_cb, LV_EVENT_DELETE, m);
        }
    }
    lv_obj_scroll_to_y(g_page_body, 0, LV_ANIM_OFF);
}

static void nav_async(void *ud)
{
    LV_UNUSED(ud);
    g_nav.active = 0;
    char url[WEB_URL_MAX], err[96] = "";
    snprintf(url, sizeof url, "%s", g_nav.url);
    int p = g_nav.p < 0 ? 0 : g_nav.p, push = g_nav.push;

    sys_toast("Загружаю...");
    lv_refr_now(NULL);                                       // запрос блокирующий: сначала рисуем статус
    web_page_t *pg = malloc(sizeof *pg);
    if (!pg) { sys_toast("Нет памяти"); return; }
    if (!web_page(url, p, pg, err, sizeof err)) { sys_toast(err); free(pg); return; }

    if (push && g_cur[0] && g_page_scr) {
        if (g_hist_n == HIST_MAX) { memmove(g_hist[0], g_hist[1], sizeof g_hist[0] * (HIST_MAX - 1)); g_hist_n--; }
        snprintf(g_hist[g_hist_n++], sizeof g_hist[0], "%s", g_cur);
    }
    snprintf(g_cur, sizeof g_cur, "%s", url);
    g_cur_chunk = pg->chunk;

    if (!g_page_scr) {
        g_hist_n = 0;
        g_page_scr = sys_screen_create("Страница", page_back_cb, &g_page_body);
        lv_obj_add_event_cb(g_page_scr, page_deleted_cb, LV_EVENT_DELETE, NULL);
        lv_screen_load_anim(g_page_scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);     // предыдущий экран живёт
    }
    build_page(pg, url);
    free(pg);
}

// ---------- Результаты поиска ----------

static void result_cb(lv_event_t *e)
{
    char *url = lv_event_get_user_data(e);
    request_page(url, 0, 0);
}

static void res_back_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    lv_screen_load_anim(g_root, LV_SCREEN_LOAD_ANIM_MOVE_RIGHT, 200, 0, true);   // результаты удаляются
}

static void show_results(const web_result_t *rs, int n, const char *query)
{
    lv_obj_t *body;
    lv_obj_t *scr = sys_screen_create("Результаты", res_back_cb, &body);
    column(body);
    label(body, query, COL_DIM, WATCH_FONT_SMALL);
    for (int i = 0; i < n; i++) {
        lv_obj_t *b = lv_button_create(body);
        lv_obj_set_size(b, lv_pct(100), LV_SIZE_CONTENT);
        lv_obj_set_style_radius(b, 14, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(COL_CARD), 0);
        lv_obj_set_style_pad_all(b, 10, 0);
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(b, 2, 0);
        lv_obj_t *t = label(b, rs[i].title, COL_LINK, WATCH_FONT_BOLD_S);
        lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
        lv_obj_set_height(t, 52);
        if (rs[i].snippet[0]) {
            lv_obj_t *s = label(b, rs[i].snippet, 0xD1D5DB, WATCH_FONT_SMALL);
            lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
            lv_obj_set_height(s, 38);
        }
        char host[96];
        web_host_of(rs[i].url, host, sizeof host);
        label(b, host, 0x22C55E, WATCH_FONT_SMALL);
        char *url = strdup(rs[i].url);                      // живёт, пока жива кнопка
        lv_obj_add_event_cb(b, result_cb, LV_EVENT_CLICKED, url);
        lv_obj_add_event_cb(b, free_ud_cb, LV_EVENT_DELETE, url);
    }
    if (n == 0) label(body, "Ничего не найдено", COL_DIM, NULL);
    g_res_scr = scr;
    g_prev = scr;
    lv_obj_add_event_cb(scr, res_deleted_cb, LV_EVENT_DELETE, NULL);
    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);              // главный экран живёт
}

// ---------- Главный экран ----------

static void go_async(void *ud)
{
    LV_UNUSED(ud);
    if (!g_ta) return;
    char q[200];
    snprintf(q, sizeof q, "%s", lv_textarea_get_text(g_ta));
    char *s = q;
    while (*s == ' ') s++;
    size_t l = strlen(s);
    while (l && s[l - 1] == ' ') s[--l] = '\0';
    if (!*s) { sys_toast("Введите запрос или адрес"); return; }
    sys_keyboard_hide();

    if (web_looks_like_url(s)) {
        char url[WEB_URL_MAX];
        web_normalize_url(s, url, sizeof url);
        g_prev = g_root;
        request_page(url, 0, 0);
        return;
    }
    char err[96] = "";
    sys_toast("Ищу...");
    lv_refr_now(NULL);
    web_result_t *rs = malloc(sizeof *rs * WEB_MAX_RESULTS);
    if (!rs) { sys_toast("Нет памяти"); return; }
    int n = web_search(s, rs, WEB_MAX_RESULTS, err, sizeof err);
    if (n < 0) sys_toast(err);
    else show_results(rs, n, s);
    free(rs);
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
    if (!g_ta) return;                                  // приложение закрыли, пока шла запись
    if (!ok) { if (text && text[0]) sys_toast(text); return; }
    lv_textarea_set_text(g_ta, text);
    lv_async_call(go_async, NULL);
}

static void voice_btn_cb(lv_event_t *e) { LV_UNUSED(e); voice_listen(voice_done, NULL); }

void browser_open(lv_obj_t *launcher)
{
    g_launcher = launcher;
    g_res_scr = g_page_scr = g_page_body = NULL;
    g_hist_n = 0;
    g_cur[0] = '\0';
    lv_obj_t *body;
    g_root = sys_screen_create_root("Браузер", exit_cb, &body);
    lv_obj_add_event_cb(g_root, root_deleted_cb, LV_EVENT_DELETE, NULL);
    column(body);
    g_prev = g_root;

    g_ta = lv_textarea_create(body);
    lv_obj_set_width(g_ta, lv_pct(100));
    lv_textarea_set_one_line(g_ta, true);
    lv_textarea_set_max_length(g_ta, 180);
    lv_textarea_set_placeholder_text(g_ta, "Поиск или адрес сайта");
    lv_obj_set_style_bg_color(g_ta, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_text_color(g_ta, lv_color_white(), 0);
    lv_obj_set_style_text_color(g_ta, lv_color_hex(COL_DIM), LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_border_width(g_ta, 0, 0);
    lv_obj_set_style_radius(g_ta, 20, 0);
    lv_obj_set_style_pad_all(g_ta, 14, 0);
    lv_obj_add_event_cb(g_ta, ta_cb, LV_EVENT_ALL, NULL);

    button(body, "Найти", COL_BLUE, 0xFFFFFF, go_cb, NULL);
    button(body, LV_SYMBOL_AUDIO " Голосом", COL_CARD, 0xFFFFFF, voice_btn_cb, NULL);
    label(body, "Страницы упрощаются на телефоне: только текст и ссылки. Нужно приложение Watch AI.", COL_DIM, WATCH_FONT_SMALL);

    lv_screen_load_anim(g_root, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
}
