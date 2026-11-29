// portal_ui.c - экран «Вход в сеть»: рисует форму captive portal (portal.c) и отправляет её. Описание: portal_ui.h.
#include "portal_ui.h"
#include "portal.h"
#include "sys_ui.h"
#include "watch_fonts.h"
#include <stdio.h>
#include <string.h>

#define INFO_MAX 240          // сколько символов подсказки/ошибки портала показываем

static struct {
    portal_t     *p;
    portal_res_t  res;
    char          err[160];
    lv_obj_t     *scr, *body;
    lv_event_cb_t back_cb;
    lv_obj_t     *ta[PORTAL_FIELDS_MAX];     // поле ввода для PF_TEXT/PF_PASSWORD
    lv_obj_t     *cb[PORTAL_FIELDS_MAX];     // флажок для PF_CHECK
} g;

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

static lv_obj_t *button(lv_obj_t *p, const char *t, uint32_t color, lv_event_cb_t cb, intptr_t ud)
{
    lv_obj_t *b = lv_button_create(p);
    lv_obj_set_size(b, lv_pct(100), 52);
    lv_obj_set_style_radius(b, 14, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_width(l, lv_pct(90));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(l, t);
    lv_obj_center(l);
    lv_obj_set_user_data(b, (void *)ud);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    return b;
}

static void scr_deleted_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    portal_free(g.p);
    memset(&g, 0, sizeof g);
}

static void ta_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_FOCUSED || c == LV_EVENT_CLICKED) sys_keyboard_attach(lv_event_get_target_obj(e));
}

static void eye_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    portal_form_t *f = portal_form(g.p);
    if (!f) return;
    for (int i = 0; i < f->n; i++)
        if (f->f[i].type == PF_PASSWORD && g.ta[i]) lv_textarea_set_password_mode(g.ta[i], !lv_textarea_get_password_mode(g.ta[i]));
}

static void build(void);

static void rebuild_async(void *ud)
{
    LV_UNUSED(ud);
    if (g.scr) build();                  // экран мог закрыться, пока шёл запрос
}

// Забирает введённое с экрана в форму (после этого строка с паролем живёт только в форме и удаляется вместе с ней).
static void collect(void)
{
    portal_form_t *f = portal_form(g.p);
    if (!f) return;
    for (int i = 0; i < f->n; i++) {
        if (g.ta[i]) portal_field_set(f, i, lv_textarea_get_text(g.ta[i]));
        if (g.cb[i]) f->f[i].checked = lv_obj_has_state(g.cb[i], LV_STATE_CHECKED);
    }
}

static void busy(const char *text)
{
    sys_keyboard_hide();
    sys_toast(text);
    lv_refr_now(NULL);                   // запросы блокируют: сначала рисуем статус
}

static void result(portal_res_t r)
{
    if (r == PORTAL_ONLINE) {
        sys_toast("Вход выполнен, интернет есть");
        if (g.back_cb) g.back_cb(NULL);
        return;
    }
    if (r == PORTAL_ERROR) {             // сетевая ошибка: форму не трогаем, введённое остаётся
        char m[220];
        snprintf(m, sizeof m, "Не удалось: %s", g.err);
        sys_toast(m);
        return;
    }
    g.res = r;
    lv_async_call(rebuild_async, NULL);  // кнопка, на которую нажали, удаляется при перерисовке: делаем это не из её обработчика
}

static void submit_cb(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target_obj(e)) - 1;   // 0 в user_data = кнопки в форме нет
    collect();
    busy("Отправка...");
    result(portal_submit(g.p, idx, g.err, sizeof g.err));
}

static void retry_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    busy("Проверка сети...");
    result(portal_start(g.p, g.err, sizeof g.err));
}

static void build(void)
{
    lv_obj_clean(g.body);
    memset(g.ta, 0, sizeof g.ta);
    memset(g.cb, 0, sizeof g.cb);
    const portal_page_t *pg = portal_page(g.p);

    // Куда уйдут данные: адрес страницы и защищена ли связь (пароль в открытом виде видно всем в сети)
    char host[96] = "";
    portal_url_host(portal_url(g.p), host, sizeof host);
    bool https = strncmp(portal_url(g.p), "https://", 8) == 0;
    label(g.body, host, 0x9CA3AF, WATCH_FONT_SMALL);
    label(g.body, https ? "Защищённое соединение (HTTPS)" : "Соединение не защищено (HTTP): данные видны в сети",
          https ? 0x22C55E : 0xF59E0B, WATCH_FONT_SMALL);

    portal_form_t *f = g.res == PORTAL_FORM ? portal_form(g.p) : NULL;
    if (!f) {
        label(g.body, pg->title[0] ? pg->title : "Страница входа", 0xFFFFFF, WATCH_FONT_BOLD_S);
        label(g.body, "В этой странице нет формы: скорее всего, её строит JavaScript, а часы его не выполняют. "
                      "Войдите через телефон и подключите часы к его раздаче Wi-Fi (хотспот).", 0xD1D5DB, NULL);
        button(g.body, "Проверить снова", 0x3B82F6, retry_cb, 0);
        return;
    }

    // подсказка или ошибка портала: текст формы, а если его нет, текст страницы
    const char *info = f->text && f->text[0] ? f->text : pg->text;
    if (info[0]) {
        char buf[INFO_MAX + 8];
        size_t len = strlen(info), cut = len > INFO_MAX ? INFO_MAX : len;
        while (cut > 0 && cut < len && ((unsigned char)info[cut] & 0xC0) == 0x80) cut--;   // не режем символ UTF-8 посередине
        snprintf(buf, sizeof buf, "%.*s%s", (int)cut, info, cut < len ? "..." : "");
        label(g.body, buf, 0xFFFFFF, NULL);
    } else if (pg->title[0]) {
        label(g.body, pg->title, 0xFFFFFF, WATCH_FONT_BOLD_S);
    }

    bool eye = false;
    int nsub = 0;
    for (int i = 0; i < f->n; i++) {
        portal_field_t *x = &f->f[i];
        const char *lab = x->label ? x->label : "";
        if (x->type == PF_TEXT || x->type == PF_PASSWORD) {
            label(g.body, lab, 0x9CA3AF, NULL);
            lv_obj_t *ta = lv_textarea_create(g.body);
            lv_obj_set_width(ta, lv_pct(100));
            lv_textarea_set_one_line(ta, true);
            lv_textarea_set_max_length(ta, 128);
            if (x->type == PF_PASSWORD) { lv_textarea_set_password_mode(ta, true); eye = true; }
            if (x->value && x->value[0]) lv_textarea_set_text(ta, x->value);
            lv_obj_add_event_cb(ta, ta_cb, LV_EVENT_ALL, NULL);
            g.ta[i] = ta;
        } else if (x->type == PF_CHECK) {
            lv_obj_t *c = lv_checkbox_create(g.body);
            lv_checkbox_set_text(c, lab);
            lv_obj_set_width(c, lv_pct(100));
            lv_obj_set_style_text_color(c, lv_color_hex(0xFFFFFF), 0);
            if (x->checked) lv_obj_add_state(c, LV_STATE_CHECKED);
            g.cb[i] = c;
        } else if (x->type == PF_SUBMIT) {
            nsub++;
        }
    }
    if (eye) button(g.body, "Показать / скрыть пароль", 0x374151, eye_cb, 0);

    int shown = 0;
    for (int i = 0; i < f->n; i++) {
        if (f->f[i].type != PF_SUBMIT) continue;
        button(g.body, f->f[i].label && f->f[i].label[0] ? f->f[i].label : "Отправить", shown == 0 ? 0x3B82F6 : 0x374151, submit_cb, i + 1);
        shown++;
    }
    if (nsub == 0) button(g.body, "Отправить", 0x3B82F6, submit_cb, 0);    // кнопку страница рисует скриптом: отправляем форму как есть
}

lv_obj_t *portal_ui_open(lv_event_cb_t back_cb)
{
    if (g.p) return NULL;                // экран уже открыт
    busy("Проверка сети...");
    portal_t *p = portal_new();
    char err[160];
    if (!p) { sys_toast("Не хватает памяти"); return NULL; }
    portal_res_t r = portal_start(p, err, sizeof err);
    if (r == PORTAL_ONLINE) { sys_toast("Интернет есть, вход не нужен"); portal_free(p); return NULL; }
    if (r == PORTAL_ERROR) {
        char m[220];
        snprintf(m, sizeof m, "Не удалось проверить сеть: %s", err);
        sys_toast(m);
        portal_free(p);
        return NULL;
    }
    g.p = p;
    g.res = r;
    g.back_cb = back_cb;
    g.scr = sys_screen_create("Вход в сеть", back_cb, &g.body);
    lv_obj_add_event_cb(g.scr, scr_deleted_cb, LV_EVENT_DELETE, NULL);
    build();
    return g.scr;
}
