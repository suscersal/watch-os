#include "watchface.h"
#include "clock.h"
#include "messages.h"
#include "power.h"
#include "settings.h"
#include "statusbar.h"
#include "tilt.h"
#include "watch_fonts.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

void watch_launcher_home(void);   // launcher.c
static lv_obj_t   *g_launcher;
static lv_obj_t   *g_face, *g_time, *g_time2, *g_date, *g_unread, *g_hint, *g_picker;
static lv_obj_t   *g_hand_h, *g_hand_m, *g_hand_s;      // стрелки (вариант 2)
static lv_timer_t *g_timer;
static bool        g_hooks;
static bool        g_long;                              // долгое нажатие уже обработано: следующий CLICKED (отпускание) игнорируем
static int         g_kind;                              // показанный вариант: 0 классика, 1 два ряда, 2 стрелки, 3 параллакс
static lv_obj_t   *g_time_sh, *g_blob_a, *g_blob_b;     // параллакс: тень цифр и два светящихся пятна
static lv_timer_t *g_ptimer;                            // опрос наклона (только пока параллакс на экране)
static bool        g_par_acc;                           // акселерометр включён нами

#define FACE_W  410
#define FACE_H  502
#define CX      (FACE_W / 2)
#define CY      (FACE_H / 2)

static const char *const kind_names[SETTINGS_FACE_COUNT] = { "Классика", "Два ряда", "Стрелки", "Параллакс" };

// Точки стрелок живут дольше линий: lv_line хранит указатель, а не копию.
static lv_point_precise_t pts_h[2], pts_m[2], pts_s[2], pts_tick[12][2];

static const char *const days[]   = { "Вс", "Пн", "Вт", "Ср", "Чт", "Пт", "Сб" };
static const char *const months[] = { "янв", "фев", "мар", "апр", "мая", "июн", "июл", "авг", "сен", "окт", "ноя", "дек" };

static void set_text(lv_obj_t *l, const char *t) { if (strcmp(lv_label_get_text(l), t) != 0) lv_label_set_text(l, t); }

// Конец стрелки: угол в градусах от 12 часов по часовой, r - длина, tail - хвост за центром.
static void hand_set(lv_obj_t *line, lv_point_precise_t *p, int deg, int r, int tail)
{
    int sn = lv_trigo_sin((int16_t)deg), cs = lv_trigo_cos((int16_t)deg);
    p[0].x = CX - ((tail * sn) >> 15);
    p[0].y = CY + ((tail * cs) >> 15);
    p[1].x = CX + ((r * sn) >> 15);
    p[1].y = CY - ((r * cs) >> 15);
    lv_obj_invalidate(line);
}

static void refresh(void)
{
    if (!g_face) return;
    struct tm t;
    char b[64];
    bool have = clock_local(&t);
    if (have) {
        if (g_kind == 1) {
            snprintf(b, sizeof b, "%02d", t.tm_hour); set_text(g_time, b);
            snprintf(b, sizeof b, "%02d", t.tm_min);  set_text(g_time2, b);
        } else if (g_kind == 0 || g_kind == 3) {
            snprintf(b, sizeof b, "%02d:%02d", t.tm_hour, t.tm_min);
            set_text(g_time, b);
            if (g_time_sh) set_text(g_time_sh, b);
        } else {
            int h = t.tm_hour % 12;
            hand_set(g_hand_h, pts_h, h * 30 + t.tm_min / 2, 100, 0);
            hand_set(g_hand_m, pts_m, t.tm_min * 6 + t.tm_sec / 10, 150, 0);
            hand_set(g_hand_s, pts_s, t.tm_sec * 6, 160, 28);
        }
        snprintf(b, sizeof b, "%s, %d %s", days[t.tm_wday % 7], t.tm_mday, months[t.tm_mon % 12]);
        set_text(g_date, b);
        lv_obj_add_flag(g_hint, LV_OBJ_FLAG_HIDDEN);
    } else {
        if (g_kind == 1) { set_text(g_time, "--"); set_text(g_time2, "--"); }
        else if (g_kind == 0 || g_kind == 3) { set_text(g_time, "--:--"); if (g_time_sh) set_text(g_time_sh, "--:--"); }
        set_text(g_date, "Время не задано");
        lv_obj_remove_flag(g_hint, LV_OBJ_FLAG_HIDDEN);   // подсказка, как задать время
    }
    size_t n = messages_unread();
    if (n) { snprintf(b, sizeof b, LV_SYMBOL_ENVELOPE "  новых: %u", (unsigned)n); set_text(g_unread, b); lv_obj_remove_flag(g_unread, LV_OBJ_FLAG_HIDDEN); }
    else   lv_obj_add_flag(g_unread, LV_OBJ_FLAG_HIDDEN);
}

// ---------- параллакс (вариант 3): цифры, тень и пятна света «парят» на разной глубине от наклона руки ----------
#define PAR_MS      66      // период кадра при включённом экране (около 15 кадров/с)
#define PAR_IDLE_MS 500     // экран выключен или открыто приложение: только проверяем, не пора ли проснуться
#define PAR_GAIN    2.2f    // наклон 27 градусов (0.45 g) уже даёт максимум
#define PAR_SIGN    1.0f    // -1, если слои двигаются не в ту сторону (оси датчика: tilt_set_cfg в tilt.c)

static void par_acc(bool on)
{
    if (on == g_par_acc) return;
    g_par_acc = on;
    if (on) tilt_start(); else tilt_stop();
}

static void par_stop(void)
{
    if (g_ptimer) { lv_timer_delete(g_ptimer); g_ptimer = NULL; }
    par_acc(false);
    g_time_sh = g_blob_a = g_blob_b = NULL;
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static void shift(lv_obj_t *o, float dx, float dy)
{
    if (!o) return;
    int x = (int)(dx < 0 ? dx - 0.5f : dx + 0.5f), y = (int)(dy < 0 ? dy - 0.5f : dy + 0.5f);
    if (lv_obj_get_style_translate_x(o, 0) != x) lv_obj_set_style_translate_x(o, x, 0);     // не трогаем, если не сдвинулось: меньше перерисовки
    if (lv_obj_get_style_translate_y(o, 0) != y) lv_obj_set_style_translate_y(o, y, 0);
}

static void par_cb(lv_timer_t *t)
{
    if (!g_face || g_kind != 3) return;
    bool active = !power_screen_off() && g_launcher && lv_screen_active() == g_launcher && !g_picker;
    if (active != g_par_acc) { par_acc(active); lv_timer_set_period(t, active ? PAR_MS : PAR_IDLE_MS); }
    if (!active) return;
    tilt_t v;
    if (!tilt_update(&v)) return;
    // v.x: «вверх» вдоль экрана вправо, v.y: вдоль экрана вверх. Опустили правый край: v.x < 0, ближние слои съезжают вправо.
    float tx = clampf(v.x * PAR_GAIN * PAR_SIGN, -1.0f, 1.0f);
    float ty = clampf(v.y * PAR_GAIN * PAR_SIGN, -1.0f, 1.0f);
    shift(g_blob_a,  tx * 34, -ty * 34);      // дальние слои: против движения ближних, сильнее всех
    shift(g_blob_b,  tx * 22, -ty * 22);
    shift(g_time_sh, tx * 14, -ty * 14);      // тень цифр
    shift(g_time,   -tx * 6,   ty * 6);       // сами цифры: ближе всех, «съезжают» в сторону опущенного края
    shift(g_date,   -tx * 3,   ty * 3);
}

// Мягкое пятно света: три вложенных круга с прозрачностью (градиента нет: так дешевле для программной отрисовки).
static lv_obj_t *blob_create(int d, uint32_t col)
{
    static const int   pct[3] = { 100, 70, 42 };
    static const lv_opa_t op[3] = { 28, 28, 46 };
    lv_obj_t *c = lv_obj_create(g_face);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, d, d);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < 3; i++) {
        lv_obj_t *r = lv_obj_create(c);
        lv_obj_remove_style_all(r);
        lv_obj_set_size(r, d * pct[i] / 100, d * pct[i] / 100);
        lv_obj_set_style_radius(r, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(r, lv_color_hex(col), 0);
        lv_obj_set_style_bg_opa(r, op[i], 0);
        lv_obj_remove_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_center(r);
    }
    return c;
}

static void timer_cb(lv_timer_t *t) { LV_UNUSED(t); if (!power_screen_off()) refresh(); }

static void face_deleted_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (g_timer) { lv_timer_delete(g_timer); g_timer = NULL; }
    par_stop();
    g_face = g_time = g_time2 = g_date = g_unread = g_hint = g_picker = NULL;
    g_hand_h = g_hand_m = g_hand_s = NULL;
}

static void slide_done_cb(lv_anim_t *a) { lv_obj_delete_async((lv_obj_t *)a->var); }

static void slide_y_cb(void *obj, int32_t v) { lv_obj_set_y(obj, v); }

void watchface_hide(bool animate)
{
    if (!g_face) return;
    lv_obj_t *f = g_face;
    g_face = NULL;                      // дальше лаунчер считает, что циферблата нет, а объект доживает анимацию
    if (g_timer) { lv_timer_delete(g_timer); g_timer = NULL; }
    par_stop();
    g_time = g_time2 = g_date = g_unread = g_hint = g_picker = NULL;
    g_hand_h = g_hand_m = g_hand_s = NULL;
    lv_obj_remove_event_cb(f, face_deleted_cb);
    lv_obj_remove_flag(f, LV_OBJ_FLAG_CLICKABLE);
    if (!animate) { lv_obj_delete(f); return; }
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, f);
    lv_anim_set_values(&a, 0, -lv_obj_get_height(f));
    lv_anim_set_duration(&a, 220);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in);
    lv_anim_set_exec_cb(&a, slide_y_cb);
    lv_anim_set_completed_cb(&a, slide_done_cb);
    lv_anim_start(&a);
}

static void picker_open(void);

static void face_event_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) g_long = false;
    else if (c == LV_EVENT_LONG_PRESSED) { g_long = true; picker_open(); }
    else if (c == LV_EVENT_CLICKED) { if (g_long) g_long = false; else watchface_hide(true); }   // CLICKED приходит и после долгого нажатия
    else if (c == LV_EVENT_GESTURE && lv_indev_get_gesture_dir(lv_indev_active()) == LV_DIR_TOP) watchface_hide(true);
}

// Свайп вниз по сетке (если она не прокручивается) возвращает циферблат.
static void launcher_gesture_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (!g_face && lv_indev_get_gesture_dir(lv_indev_active()) == LV_DIR_BOTTOM) watchface_show(g_launcher);
}

static void on_wake(void)
{
    if (g_launcher && lv_screen_active() == g_launcher && !g_face) watchface_show(g_launcher);
}

static void msgs_changed(void) { refresh(); }

static lv_obj_t *make_label(const lv_font_t *f, uint32_t color)
{
    lv_obj_t *l = lv_label_create(g_face);
    if (f) lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, "");
    return l;
}

// Содержимое циферблата выбранного варианта. Общие части (дата, непрочитанные, подсказка, стрелка вверх) есть у всех.
static void build_content(int kind)
{
    if (kind < 0 || kind >= SETTINGS_FACE_COUNT) kind = 0;
    g_kind = kind;
    g_time = g_time2 = g_hand_h = g_hand_m = g_hand_s = NULL;
    g_time_sh = g_blob_a = g_blob_b = NULL;
    int date_y = 0, unread_y = 120, hint_y = 170;

    if (kind == 0) {
        g_time = make_label(WATCH_FONT_TIME, 0xFFFFFF);
        lv_label_set_text(g_time, "--:--");
        lv_obj_align(g_time, LV_ALIGN_CENTER, 0, -50);
    } else if (kind == 3) {
        g_blob_a = blob_create(210, 0xFF9F0A);                          // слои от дальнего к ближнему
        lv_obj_align(g_blob_a, LV_ALIGN_CENTER, -60, -100);
        g_blob_b = blob_create(190, 0x0A84FF);
        lv_obj_align(g_blob_b, LV_ALIGN_CENTER, 70, 80);
        g_time_sh = make_label(WATCH_FONT_TIME, 0xB36B00);              // тень цифр акцентным цветом
        lv_label_set_text(g_time_sh, "--:--");
        lv_obj_align(g_time_sh, LV_ALIGN_CENTER, 0, -50);
        g_time = make_label(WATCH_FONT_TIME, 0xFFFFFF);
        lv_label_set_text(g_time, "--:--");
        lv_obj_align(g_time, LV_ALIGN_CENTER, 0, -50);
        g_ptimer = lv_timer_create(par_cb, PAR_MS, NULL);
    } else if (kind == 1) {
        g_time = make_label(WATCH_FONT_TIME, 0xFFFFFF);                 // часы
        g_time2 = make_label(WATCH_FONT_TIME, 0xFF9F0A);                // минуты акцентным цветом
        lv_label_set_text(g_time, "--");
        lv_label_set_text(g_time2, "--");
        lv_obj_align(g_time, LV_ALIGN_CENTER, 0, -118);
        lv_obj_align(g_time2, LV_ALIGN_CENTER, 0, 0);
        date_y = 100; unread_y = 150; hint_y = 195;
    } else {
        for (int i = 0; i < 12; i++) {                                   // деления: длиннее на 12, 3, 6, 9
            int deg = i * 30, r1 = (i % 3 == 0) ? 170 : 182, r2 = 196;
            int sn = lv_trigo_sin((int16_t)deg), cs = lv_trigo_cos((int16_t)deg);
            pts_tick[i][0].x = CX + ((r1 * sn) >> 15); pts_tick[i][0].y = CY - ((r1 * cs) >> 15);
            pts_tick[i][1].x = CX + ((r2 * sn) >> 15); pts_tick[i][1].y = CY - ((r2 * cs) >> 15);
            lv_obj_t *tk = lv_line_create(g_face);
            lv_line_set_points(tk, pts_tick[i], 2);
            lv_obj_set_style_line_width(tk, (i % 3 == 0) ? 5 : 3, 0);
            lv_obj_set_style_line_color(tk, lv_color_hex((i % 3 == 0) ? 0xFFFFFF : 0x6B7280), 0);
            lv_obj_set_style_line_rounded(tk, true, 0);
        }
        static lv_point_precise_t *const pp[3] = { pts_h, pts_m, pts_s };
        static const int      wd[3] = { 9, 6, 3 };
        static const uint32_t cl[3] = { 0xFFFFFF, 0xFFFFFF, 0xFF9F0A };
        lv_obj_t **hands[3] = { &g_hand_h, &g_hand_m, &g_hand_s };
        for (int i = 0; i < 3; i++) {
            pp[i][0].x = CX; pp[i][0].y = CY; pp[i][1].x = CX; pp[i][1].y = CY - 60;
            lv_obj_t *h = lv_line_create(g_face);
            lv_line_set_points(h, pp[i], 2);
            lv_obj_set_style_line_width(h, wd[i], 0);
            lv_obj_set_style_line_color(h, lv_color_hex(cl[i]), 0);
            lv_obj_set_style_line_rounded(h, true, 0);
            *hands[i] = h;
        }
        lv_obj_t *hub = lv_obj_create(g_face);                           // втулка в центре
        lv_obj_remove_style_all(hub);
        lv_obj_set_size(hub, 14, 14);
        lv_obj_set_style_radius(hub, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(hub, lv_color_hex(0xFF9F0A), 0);
        lv_obj_set_style_bg_opa(hub, LV_OPA_COVER, 0);
        lv_obj_align(hub, LV_ALIGN_CENTER, 0, 0);
        lv_obj_remove_flag(hub, LV_OBJ_FLAG_CLICKABLE);
        date_y = 80; unread_y = 120; hint_y = -90;
    }

    g_date = make_label(WATCH_FONT_LARGE, 0x9CA3AF);
    if (kind == 0 || kind == 3) lv_obj_align_to(g_date, g_time, LV_ALIGN_OUT_BOTTOM_MID, 0, 18);
    else lv_obj_align(g_date, LV_ALIGN_CENTER, 0, date_y);

    g_unread = make_label(NULL, 0x22C55E);
    lv_obj_align(g_unread, LV_ALIGN_CENTER, 0, unread_y);

    g_hint = make_label(WATCH_FONT_SMALL, 0x6B7280);
    lv_label_set_long_mode(g_hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_hint, kind == 2 ? 220 : 300);
    lv_obj_set_style_text_align(g_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(g_hint, "Задайте время: откройте «Связь» и подключите приложение на телефоне");
    lv_obj_align(g_hint, LV_ALIGN_CENTER, 0, hint_y);

    lv_obj_t *up = lv_label_create(g_face);
    lv_obj_set_style_text_color(up, lv_color_hex(0x4B5563), 0);
    lv_label_set_text(up, LV_SYMBOL_UP);
    lv_obj_align(up, LV_ALIGN_BOTTOM_MID, 0, -14);
}

// ---------- выбор циферблата (долгое нажатие) ----------
static void picker_close(void)
{
    if (g_picker) { lv_obj_delete(g_picker); g_picker = NULL; }
}

static void picker_bg_cb(lv_event_t *e) { LV_UNUSED(e); picker_close(); }

static void picker_pick_cb(lv_event_t *e)
{
    int kind = (int)(intptr_t)lv_event_get_user_data(e);
    watchface_set_kind(kind);
}

static void picker_open(void)
{
    if (!g_face || g_picker) return;
    g_picker = lv_obj_create(g_face);
    lv_obj_remove_style_all(g_picker);
    lv_obj_set_size(g_picker, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(g_picker, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(g_picker, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_picker, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(g_picker, LV_OBJ_FLAG_GESTURE_BUBBLE);            // свайп поверх выбора не должен закрывать циферблат
    lv_obj_add_event_cb(g_picker, picker_bg_cb, LV_EVENT_CLICKED, NULL); // касание мимо кнопок закрывает выбор

    lv_obj_t *ttl = lv_label_create(g_picker);
    lv_obj_set_style_text_font(ttl, WATCH_FONT_BOLD, 0);
    lv_obj_set_style_text_color(ttl, lv_color_white(), 0);
    lv_label_set_text(ttl, "Циферблат");
    lv_obj_align(ttl, LV_ALIGN_TOP_MID, 0, 70);

    for (int i = 0; i < SETTINGS_FACE_COUNT; i++) {
        lv_obj_t *b = lv_button_create(g_picker);
        lv_obj_set_size(b, 300, 64);
        lv_obj_align(b, LV_ALIGN_TOP_MID, 0, 140 + i * 82);
        lv_obj_set_style_radius(b, 32, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(i == g_kind ? 0x30D158 : 0x19191C), 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x303034), LV_STATE_PRESSED);
        lv_obj_remove_flag(b, LV_OBJ_FLAG_GESTURE_BUBBLE);
        lv_obj_add_event_cb(b, picker_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *l = lv_label_create(b);
        lv_obj_set_style_text_color(l, lv_color_white(), 0);
        lv_label_set_text(l, kind_names[i]);
        lv_obj_center(l);
    }
}

void watchface_set_kind(int kind)
{
    if (kind < 0 || kind >= SETTINGS_FACE_COUNT) kind = 0;
    settings_set_face(kind);
    if (!g_face) return;
    picker_close();
    par_stop();
    lv_obj_clean(g_face);                                                // стираем содержимое, сам циферблат и его таймер остаются
    g_time = g_time2 = g_date = g_unread = g_hint = NULL;
    g_hand_h = g_hand_m = g_hand_s = NULL;
    build_content(kind);
    refresh();
}

void watchface_show(lv_obj_t *launcher)
{
    g_launcher = launcher;
    if (!g_hooks) {
        g_hooks = true;
        power_set_wake_cb(on_wake);
        messages_set_change_cb(msgs_changed);
        lv_obj_add_event_cb(launcher, launcher_gesture_cb, LV_EVENT_GESTURE, NULL);
    }
    if (g_face) return;
    watch_launcher_home();                 // из папки возвращаемся на главный экран, пока циферблата ещё нет (иначе сетка ляжет поверх него)

    g_face = lv_obj_create(launcher);
    lv_obj_remove_style_all(g_face);
    lv_obj_remove_flag(g_face, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(g_face, lv_pct(100), lv_pct(100));
    lv_obj_set_pos(g_face, 0, 0);
    lv_obj_set_style_bg_color(g_face, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(g_face, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(g_face, face_event_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(g_face, face_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(g_face, face_event_cb, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_add_event_cb(g_face, face_event_cb, LV_EVENT_GESTURE, NULL);
    lv_obj_add_event_cb(g_face, face_deleted_cb, LV_EVENT_DELETE, NULL);

    build_content(settings_face());

    g_timer = lv_timer_create(timer_cb, 1000, NULL);
    lv_obj_move_foreground(g_face);
    refresh();
}

bool watchface_visible(void) { return g_face != NULL; }
