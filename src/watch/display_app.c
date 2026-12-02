#include "display_app.h"
#include "ws_style.h"
#include "power.h"
#include "sys_ui.h"
#include <stdio.h>

static lv_obj_t *g_launcher;
static lv_obj_t *scr, *body, *bright_label;

// 0 = никогда
static const int dim_opts[] = { 0, 15, 30, 60, 300 };
static const int off_opts[] = { 0, 30, 60, 300, 600 };
static const int poweroff_opts[] = { 0, 300, 600, 1800, 3600 };
#define NOPT 5

static void deleted_cb(lv_event_t *e) { LV_UNUSED(e); scr = body = bright_label = NULL; }

static void back_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    lv_screen_load_anim(g_launcher, sys_exit_anim(), 200, 0, true);
}

static void show_bright(int pct)
{
    if (!bright_label) return;
    char b[32];
    snprintf(b, sizeof b, "Яркость: %d%%", pct);
    lv_label_set_text(bright_label, b);
}

static void slider_cb(lv_event_t *e)
{
    int v = (int)lv_slider_get_value(lv_event_get_target_obj(e));
    show_bright(v);
    power_preview_brightness(v);                 // видно сразу, но во флеш пишем только при отпускании
}

static void slider_release_cb(lv_event_t *e)
{
    int dim, off, br;
    power_get_settings(&dim, &off, &br);
    power_set_settings(dim, off, (int)lv_slider_get_value(lv_event_get_target_obj(e)));
}

static void dropdown_cb(lv_event_t *e)
{
    lv_obj_t *dd = lv_event_get_target_obj(e);
    uint32_t sel = lv_dropdown_get_selected(dd);
    if (sel >= NOPT) return;
    if (lv_event_get_user_data(e) == (void *)poweroff_opts) { power_set_poweroff_s(poweroff_opts[sel]); return; }
    int dim, off, br;
    power_get_settings(&dim, &off, &br);
    if (lv_event_get_user_data(e) == (void *)dim_opts) dim = dim_opts[sel];
    else                                              off = off_opts[sel];
    power_set_settings(dim, off, br);            // при конфликте (off не позже dim) power сам поправит off
}

static void raise_cb(lv_event_t *e)
{
    power_set_raise(lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED));
}

static void aod_cb(lv_event_t *e)
{
    power_set_aod(lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED));
}

static void add_dropdown(const char *title, const char *options, const int *opts, int current)
{
    lv_obj_t *h = lv_label_create(body);
    lv_label_set_text(h, title);
    lv_obj_set_style_text_color(h, lv_color_hex(0x9CA3AF), 0);
    lv_obj_t *dd = lv_dropdown_create(body);
    lv_obj_set_width(dd, lv_pct(100));
    ws_style_dropdown(dd);
    lv_dropdown_set_options(dd, options);
    uint32_t sel = 0;
    for (uint32_t i = 0; i < NOPT; i++) if (opts[i] == current) sel = i;
    lv_dropdown_set_selected(dd, sel);
    lv_obj_add_event_cb(dd, dropdown_cb, LV_EVENT_VALUE_CHANGED, (void *)opts);
}

void display_open(lv_obj_t *launcher)
{
    g_launcher = launcher;
    scr = sys_screen_create_root("Экран", back_cb, &body);
    lv_obj_add_event_cb(scr, deleted_cb, LV_EVENT_DELETE, NULL);

    int dim, off, br;
    power_get_settings(&dim, &off, &br);

    bright_label = lv_label_create(body);
    lv_obj_set_style_text_color(bright_label, lv_color_white(), 0);
    show_bright(br);
    lv_obj_t *sl = lv_slider_create(body);
    lv_obj_set_width(sl, lv_pct(90));
    lv_obj_set_style_pad_all(sl, 6, LV_PART_KNOB);
    lv_obj_set_style_bg_color(sl, lv_color_hex(WS_FILL2), 0);
    lv_obj_set_style_bg_color(sl, lv_color_hex(ws_accent()), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sl, lv_color_white(), LV_PART_KNOB);
    lv_slider_set_range(sl, 5, 100);
    lv_slider_set_value(sl, br, LV_ANIM_OFF);
    lv_obj_add_event_cb(sl, slider_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(sl, slider_release_cb, LV_EVENT_RELEASED, NULL);

    add_dropdown("Затемнять через", "Никогда\n15 с\n30 с\n1 мин\n5 мин", dim_opts, dim);
    add_dropdown("Выключать экран через", "Никогда\n30 с\n1 мин\n5 мин\n10 мин", off_opts, off);
    add_dropdown("Выключать часы через", "Никогда\n5 мин\n10 мин\n30 мин\n1 ч", poweroff_opts, power_get_poweroff_s());

    lv_obj_t *row = lv_obj_create(body);                       // «Raise to wake»: экран включается при подъёме руки
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, lv_pct(100), 44);
    lv_obj_t *rl = lv_label_create(row);
    lv_label_set_text(rl, "Включать при подъёме руки");
    lv_obj_set_style_text_color(rl, lv_color_white(), 0);
    lv_obj_align(rl, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, 0, 0);
    if (power_raise_enabled()) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, raise_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *row2 = lv_obj_create(body);                      // Always-On Display: вместо выключения экрана показывать время
    lv_obj_remove_style_all(row2);
    lv_obj_set_size(row2, lv_pct(100), 44);
    lv_obj_t *al = lv_label_create(row2);
    lv_label_set_text(al, "Время на спящем экране");
    lv_obj_set_style_text_color(al, lv_color_white(), 0);
    lv_obj_align(al, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t *asw = lv_switch_create(row2);
    lv_obj_align(asw, LV_ALIGN_RIGHT_MID, 0, 0);
    if (power_aod_enabled()) lv_obj_add_state(asw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(asw, aod_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);   // лаунчер не удаляем
}
