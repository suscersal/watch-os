// clock_app.c - см. clock_app.h
#include "clock_app.h"
#include "alarm_app.h"
#include "stopwatch_app.h"
#include "sys_ui.h"
#include "timer_app.h"
#include "watch_fonts.h"
#include "ws_style.h"

static const char *const NAMES[CLOCK_TAB_COUNT] = { "Будильник", "Секундомер", "Таймер" };

static lv_obj_t *g_launcher, *scr, *body, *content, *title_lbl, *right_lbl, *tab_btn[CLOCK_TAB_COUNT];
static int cur = -1;                      // какая вкладка построена сейчас (-1 - никакая)
static int g_last_tab = CLOCK_TAB_ALARM;  // на какой закрыли в прошлый раз

static void destroy_tab(void)
{
    switch (cur) {
    case CLOCK_TAB_ALARM:     alarm_tab_destroy(); break;
    case CLOCK_TAB_STOPWATCH: stopwatch_tab_destroy(); break;
    case CLOCK_TAB_TIMER:     timer_tab_destroy(); break;
    default: break;
    }
    cur = -1;
}

static void style_tabs(void)
{
    for (int i = 0; i < CLOCK_TAB_COUNT; i++) {
        bool on = (i == cur);
        lv_obj_set_style_bg_opa(tab_btn[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(tab_btn[i], lv_color_hex(WS_FILL2), 0);
        lv_obj_t *l = lv_obj_get_child(tab_btn[i], 0);
        lv_obj_set_style_text_color(l, on ? lv_color_hex(ws_accent()) : lv_color_hex(WS_TEXT2), 0);
    }
}

static void select_tab(int t)
{
    if (t == cur) return;
    destroy_tab();
    if (content) lv_obj_delete(content);                   // вкладка настраивает свою область под себя: каждый раз берём чистую
    content = lv_obj_create(body);
    lv_obj_remove_style_all(content);
    lv_obj_set_width(content, lv_pct(100));
    lv_obj_set_flex_grow(content, 1);
    lv_obj_move_to_index(content, 0);                      // над панелью вкладок

    switch (t) {
    case CLOCK_TAB_ALARM:     alarm_tab_build(content, scr); break;
    case CLOCK_TAB_STOPWATCH: stopwatch_tab_build(content, scr); break;
    default:                  timer_tab_build(content, scr, right_lbl); t = CLOCK_TAB_TIMER; break;
    }
    cur = t;
    g_last_tab = t;
    lv_label_set_text(title_lbl, NAMES[t]);
    style_tabs();
}

static void tab_cb(lv_event_t *e) { select_tab((int)(uintptr_t)lv_event_get_user_data(e)); }

static void exit_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    destroy_tab();                                         // таймеры вкладок гасим сразу, не дожидаясь конца анимации
    lv_screen_load_anim(g_launcher, sys_exit_anim(), 200, 0, true);
}

static void deleted_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    destroy_tab();
    scr = body = content = title_lbl = right_lbl = NULL;
}

void clock_open_tab(lv_obj_t *launcher, clock_tab_t tab)
{
    g_launcher = launcher;
    cur = -1;
    content = NULL;
    scr = sys_screen_create_root_text(NAMES[tab], exit_cb, &body, "", &right_lbl);
    lv_obj_add_event_cb(scr, deleted_cb, LV_EVENT_DELETE, NULL);
    lv_obj_t *hdr = lv_obj_get_child(scr, 0);              // шапка: первая надпись в ней - заголовок (см. screen_build в sys_ui.c)
    title_lbl = lv_obj_get_child(hdr, 0);

    lv_obj_remove_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_all(body, 0, 0);
    lv_obj_set_style_pad_row(body, 0, 0);

    // панель вкладок внизу: поднята над полоской «домой» и скруглёнными углами
    lv_obj_t *bar = lv_obj_create(body);
    lv_obj_remove_style_all(bar);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(bar, 370, 56);
    lv_obj_set_style_margin_left(bar, 20, 0);
    lv_obj_set_style_margin_bottom(bar, 36, 0);          // выше полоски «домой»
    lv_obj_set_style_bg_color(bar, lv_color_hex(WS_CARD), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(bar, 28, 0);
    lv_obj_set_style_pad_all(bar, 4, 0);
    lv_obj_set_style_pad_column(bar, 4, 0);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    for (int i = 0; i < CLOCK_TAB_COUNT; i++) {
        lv_obj_t *b = lv_button_create(bar);
        lv_obj_set_height(b, lv_pct(100));
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_style_radius(b, 24, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, NAMES[i]);
        lv_obj_set_style_text_font(l, WATCH_FONT_SMALL, 0);
        lv_obj_center(l);
        lv_obj_add_event_cb(b, tab_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        tab_btn[i] = b;
    }

    select_tab((int)tab);
    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);   // лаунчер не удаляем
}

void clock_open(lv_obj_t *launcher) { clock_open_tab(launcher, (clock_tab_t)g_last_tab); }
