#include "disguise.h"
#include "clock.h"
#include "lock_screen.h"
#include "power.h"
#include "statusbar.h"
#include "sys_ui.h"
#include "watch_fonts.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

#define SERIES 5      // сколько нажатий подряд переключают режим
#define GAP_MS 1500   // максимум между соседними нажатиями

static bool        g_on;
static int         g_n;
static uint32_t    g_last;
static lv_obj_t   *g_ov, *g_time, *g_date;
static lv_timer_t *g_tmr;

static const char *const days[]   = { "Вс", "Пн", "Вт", "Ср", "Чт", "Пт", "Сб" };
static const char *const months[] = { "янв", "фев", "мар", "апр", "мая", "июн", "июл", "авг", "сен", "окт", "ноя", "дек" };

bool disguise_active(void) { return g_on; }

static void set_text(lv_obj_t *l, const char *t) { if (strcmp(lv_label_get_text(l), t) != 0) lv_label_set_text(l, t); }

static void refresh(void)
{
    if (!g_ov || power_screen_off()) return;
    struct tm t;
    char b[64];
    if (clock_local(&t)) {
        snprintf(b, sizeof b, "%02d:%02d", t.tm_hour, t.tm_min);
        set_text(g_time, b);
        snprintf(b, sizeof b, "%s, %d %s", days[t.tm_wday % 7], t.tm_mday, months[t.tm_mon % 12]);
        set_text(g_date, b);
    } else {
        set_text(g_time, "--:--");
        set_text(g_date, "");
    }
}

static void tick_cb(lv_timer_t *t) { LV_UNUSED(t); refresh(); }

static void show(void)
{
    if (g_ov) return;
    g_ov = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(g_ov);
    lv_obj_remove_flag(g_ov, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_ov, LV_OBJ_FLAG_CLICKABLE);                 // перехватывает все касания
    lv_obj_set_size(g_ov, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(g_ov, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(g_ov, LV_OPA_COVER, 0);

    g_time = lv_label_create(g_ov);
    lv_obj_set_style_text_font(g_time, WATCH_FONT_TIME, 0);
    lv_obj_set_style_text_color(g_time, lv_color_white(), 0);
    lv_label_set_text(g_time, "--:--");
    lv_obj_align(g_time, LV_ALIGN_CENTER, 0, -50);

    g_date = lv_label_create(g_ov);
    lv_obj_set_style_text_font(g_date, WATCH_FONT_BODY, 0);
    lv_obj_set_style_text_color(g_date, lv_color_hex(0x9CA3AF), 0);
    lv_label_set_text(g_date, "");
    lv_obj_align(g_date, LV_ALIGN_CENTER, 0, 40);

    // Ниже всего на слое: выключенный экран (чёрная накладка power.c), будильник и клавиатура остаются поверх.
    lv_obj_move_background(g_ov);
    g_tmr = lv_timer_create(tick_cb, 1000, NULL);
    refresh();
}

static void hide(void)
{
    if (g_tmr) { lv_timer_delete(g_tmr); g_tmr = NULL; }
    if (g_ov)  { lv_obj_delete(g_ov); g_ov = g_time = g_date = NULL; }
}

static void toggle(void)
{
    g_on = !g_on;
    if (g_on) {
        sys_keyboard_hide();
        sys_confirm_close();
        statusbar_popup_close();
        show();
        lock_screen_set_masked(true);        // окно PIN (если есть) не должно выдавать часы
    } else {
        hide();
        lock_screen_set_masked(false);
        lock_screen_lock();                  // обратно в обычный режим - снова под PIN (без PIN ничего не делает)
    }
    if (power_screen_off()) power_wake();    // пятое нажатие всегда включает экран: видно, что режим переключился
    else lv_display_trigger_activity(NULL);
}

bool disguise_pwr_press(void)
{
    if (g_n && lv_tick_elaps(g_last) > GAP_MS) g_n = 0;
    g_last = lv_tick_get();
    if (++g_n < SERIES) return false;
    g_n = 0;
    toggle();
    return true;
}
