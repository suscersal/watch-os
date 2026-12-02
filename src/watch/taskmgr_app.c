// taskmgr_app.c - «Диспетчер»: сколько памяти свободно, включён ли режим экономии и какие фоновые службы работают.
// Службы берутся из memguard.h. Переключатель отключает службу вручную; пока включён режим экономии памяти,
// переключатели заблокированы (службы отключены автоматически), а служба, в которой человек сейчас, не отключается никогда.
#include "taskmgr_app.h"
#include "memguard.h"
#include "plat.h"
#include "sys_ui.h"
#include "watch_fonts.h"
#include "ws_style.h"
#include <stdio.h>
#include <string.h>

static lv_obj_t *g_launcher, *scr, *body;
static lv_timer_t *g_tick;
static struct {
    lv_obj_t *ram, *block, *psram, *up, *mode;
    lv_obj_t *name[MEMGUARD_MAX_HOOKS], *state[MEMGUARD_MAX_HOOKS], *sw[MEMGUARD_MAX_HOOKS];
    unsigned  n;
} U;

// Понятные названия служб (имя в memguard_register -> подпись на экране).
static const struct { const char *id, *title; } TITLES[] = {
    {"sys_gallery", "Галерея: кадры"},
    {"time",    "Время по сети"},
    {"imu",     "Датчик движения"},
};

static const char *title_of(const char *id)
{
    for (unsigned i = 0; i < sizeof TITLES / sizeof TITLES[0]; i++)
        if (strcmp(TITLES[i].id, id) == 0) return TITLES[i].title;
    return id;
}

static void update_ui(void)
{
    plat_heap_t h;
    plat_heap_stats(&h);
    char s[48];
    if (h.int_free) {
        snprintf(s, sizeof s, "%u КБ", (unsigned)(h.int_free / 1024));          lv_label_set_text(U.ram, s);
        snprintf(s, sizeof s, "%u КБ", (unsigned)(h.int_largest / 1024));       lv_label_set_text(U.block, s);
    } else {
        lv_label_set_text(U.ram, "-"); lv_label_set_text(U.block, "-");         // ПК: куча не ограничена
    }
    snprintf(s, sizeof s, "%u МБ", (unsigned)(h.psram_free / (1024 * 1024)));   lv_label_set_text(U.psram, s);
    snprintf(s, sizeof s, "%u ч %02u мин", h.uptime_s / 3600u, (h.uptime_s / 60u) % 60u); lv_label_set_text(U.up, s);
    lv_label_set_text(U.mode, memguard_active() ? "Включён" : "Выключен");
    lv_obj_set_style_text_color(U.mode, memguard_active() ? lv_color_hex(0xFF9F0A) : lv_color_white(), 0);

    for (unsigned i = 0; i < U.n; i++) {
        bool shed = memguard_hook_shed(i), busy = memguard_hook_busy(i);
        const char *st = busy ? "сейчас открыта" : !shed ? "работает" : memguard_hook_manual(i) ? "отключена вами" : "мало памяти";
        lv_label_set_text(U.state[i], st);
        if (shed) lv_obj_remove_state(U.sw[i], LV_STATE_CHECKED); else lv_obj_add_state(U.sw[i], LV_STATE_CHECKED);
        // автоматически отключённые и открытые сейчас службы вручную не трогаем
        if (memguard_active() || busy) lv_obj_add_state(U.sw[i], LV_STATE_DISABLED);
        else                           lv_obj_remove_state(U.sw[i], LV_STATE_DISABLED);
    }
}

static void tick_cb(lv_timer_t *t) { LV_UNUSED(t); update_ui(); }

static void sw_cb(lv_event_t *e)
{
    unsigned i = (unsigned)(uintptr_t)lv_event_get_user_data(e);
    bool on = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
    memguard_hook_set_manual(i, !on);
    update_ui();
}

static void deleted_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (g_tick) lv_timer_delete(g_tick);
    g_tick = NULL;
    memset(&U, 0, sizeof U);
    scr = body = NULL;
}

static void back_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    lv_screen_load_anim(g_launcher, sys_exit_anim(), 200, 0, true);
}

// Строка «подпись слева, значение справа»; возвращает метку значения.
static lv_obj_t *add_row(lv_obj_t *card, const char *title)
{
    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *l = lv_label_create(row);
    lv_label_set_text(l, title);
    lv_obj_set_style_text_color(l, lv_color_hex(WS_TEXT2), 0);
    lv_obj_t *v = lv_label_create(row);
    lv_label_set_text(v, "-");
    lv_obj_set_style_text_color(v, lv_color_white(), 0);
    return v;
}

void taskmgr_open(lv_obj_t *launcher)
{
    g_launcher = launcher;
    memset(&U, 0, sizeof U);
    scr = sys_screen_create_root("Диспетчер", back_cb, &body);
    lv_obj_add_event_cb(scr, deleted_cb, LV_EVENT_DELETE, NULL);

    lv_obj_t *mem = ws_card(body);
    lv_obj_set_flex_flow(mem, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(mem, 10, 0);
    U.ram   = add_row(mem, "Свободно RAM");
    U.block = add_row(mem, "Крупный блок");
    U.psram = add_row(mem, "Свободно PSRAM");
    U.up    = add_row(mem, "Работает");
    U.mode  = add_row(mem, "Экономия памяти");

    lv_obj_t *hint = lv_label_create(body);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(hint, lv_pct(100));
    lv_obj_set_style_text_font(hint, WATCH_FONT_SMALL, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(WS_TEXT2), 0);
    lv_label_set_text(hint, "Фоновые службы. При нехватке памяти часы отключают их сами, кроме той, в которой вы сейчас.");

    lv_obj_t *svc = ws_card(body);
    lv_obj_set_flex_flow(svc, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(svc, 12, 0);
    U.n = memguard_hook_count();
    if (U.n > MEMGUARD_MAX_HOOKS) U.n = MEMGUARD_MAX_HOOKS;
    for (unsigned i = 0; i < U.n; i++) {
        lv_obj_t *row = lv_obj_create(svc);
        lv_obj_remove_style_all(row);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t *col = lv_obj_create(row);
        lv_obj_remove_style_all(col);
        lv_obj_remove_flag(col, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        U.name[i] = lv_label_create(col);
        lv_label_set_text(U.name[i], title_of(memguard_hook_name(i)));
        lv_obj_set_style_text_color(U.name[i], lv_color_white(), 0);
        U.state[i] = lv_label_create(col);
        lv_obj_set_style_text_font(U.state[i], WATCH_FONT_SMALL, 0);
        lv_obj_set_style_text_color(U.state[i], lv_color_hex(WS_TEXT2), 0);
        U.sw[i] = lv_switch_create(row);
        lv_obj_add_event_cb(U.sw[i], sw_cb, LV_EVENT_VALUE_CHANGED, (void *)(uintptr_t)i);
    }

    update_ui();
    g_tick = lv_timer_create(tick_cb, 1000, NULL);
    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);   // лаунчер не удаляем
}
