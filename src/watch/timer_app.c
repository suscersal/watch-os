// Экран по макету: название и длительность сверху, "ОСТАЛОСЬ", крупные цифры, статус, кнопки "Сброс" и "Пауза",
// прогресс - оранжевая линия по рамке экрана (по часовой стрелке от середины верха).
#include "timer_app.h"
#include "clock.h"
#include "haptic.h"
#include "messages.h"
#include "sys_ui.h"
#include "watch_fonts.h"
#include "ws_style.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define W        410
#define H        502
#define FR_R     40        // радиус угла рамки
#define FR_W     5         // толщина рамки
#define ORANGE   0xFF8800

typedef enum { T_IDLE, T_RUN, T_PAUSE, T_DONE } tstate_t;

#define MAX_MIN   99          // барабан минут: 0..99
#define DEF_MS    60000u

// длительность, выбранная пользователем; помним её между запусками приложения
static uint32_t g_total_ms = DEF_MS;

// remain_ms - сколько оставалось в момент t0 (для T_RUN); для остальных состояний - текущий остаток
static struct { tstate_t st; uint32_t remain_ms, t0; } T;

static lv_obj_t *scr, *frame, *right_lbl, *cap_lbl, *time_lbl, *status_lbl, *btn_reset, *btn_main, *main_lbl;
static lv_timer_t *tick;      // обновляет экран, пока приложение открыто
static lv_timer_t *bg;        // следит за концом отсчёта, даже когда приложение закрыто
static void       (*g_change_cb)(void);
static bool        g_inited;  // состояние T заводится один раз и переживает закрытие приложения
#define MSG_ID_TIMER 0x54494D52u   // "TIMR": новый сигнал заменяет прежний в списке уведомлений

static uint32_t total_ms(void) { return g_total_ms; }

static void fmt_len(char *b, size_t n, uint32_t ms)       // "5 мин", "1 мин 30 с", "45 сек"
{
    unsigned m = ms / 60000, sec = ms / 1000 % 60;
    if (m && sec) snprintf(b, n, "%u мин %u с", m, sec);
    else if (m)   snprintf(b, n, "%u мин", m);
    else          snprintf(b, n, "%u сек", sec);
}

static uint32_t remaining(void)
{
    if (T.st != T_RUN) return T.remain_ms;
    uint32_t el = lv_tick_get() - T.t0;
    return el >= T.remain_ms ? 0 : T.remain_ms - el;
}

// ---------- рамка: дорожка и прогресс ----------
typedef struct { bool arc; float x1, y1, x2, y2, cx, cy, r; float a0; float len; } seg_t;
static seg_t S[9];
static float S_total;

static void build_path(void)
{
    const float hw = FR_W / 2.0f, r = FR_R - hw, cx = W / 2.0f;
    const float pi2 = 3.14159265f / 2.0f;
    seg_t *s = S;
    *s++ = (seg_t){ false, cx, hw, W - FR_R, hw, 0, 0, 0, 0, W - FR_R - cx };
    *s++ = (seg_t){ true, 0, 0, 0, 0, W - FR_R, FR_R, r, 270, pi2 * r };
    *s++ = (seg_t){ false, W - hw, FR_R, W - hw, H - FR_R, 0, 0, 0, 0, H - 2.0f * FR_R };
    *s++ = (seg_t){ true, 0, 0, 0, 0, W - FR_R, H - FR_R, r, 0, pi2 * r };
    *s++ = (seg_t){ false, W - FR_R, H - hw, FR_R, H - hw, 0, 0, 0, 0, W - 2.0f * FR_R };
    *s++ = (seg_t){ true, 0, 0, 0, 0, FR_R, H - FR_R, r, 90, pi2 * r };
    *s++ = (seg_t){ false, hw, H - FR_R, hw, FR_R, 0, 0, 0, 0, H - 2.0f * FR_R };
    *s++ = (seg_t){ true, 0, 0, 0, 0, FR_R, FR_R, r, 180, pi2 * r };
    *s++ = (seg_t){ false, FR_R, hw, cx, hw, 0, 0, 0, 0, cx - FR_R };
    S_total = 0;
    for (int i = 0; i < 9; i++) S_total += S[i].len;
}

static float progress(void)
{
    if (T.st == T_DONE) return 1.0f;
    uint32_t tot = total_ms();
    return tot ? 1.0f - (float)remaining() / (float)tot : 0.0f;
}

static void frame_draw_cb(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(frame, &a);
    float left = progress() * S_total;
    for (int i = 0; i < 9 && left > 0.01f; i++) {
        const seg_t *s = &S[i];
        float take = left < s->len ? left : s->len;
        left -= take;
        float f = take / s->len;
        if (!s->arc) {
            lv_draw_line_dsc_t ld;
            lv_draw_line_dsc_init(&ld);
            ld.color = lv_color_hex(ORANGE);
            ld.width = FR_W;
            ld.round_start = ld.round_end = 1;
            ld.p1.x = a.x1 + s->x1;                 ld.p1.y = a.y1 + s->y1;
            ld.p2.x = a.x1 + s->x1 + (s->x2 - s->x1) * f;
            ld.p2.y = a.y1 + s->y1 + (s->y2 - s->y1) * f;
            lv_draw_line(layer, &ld);
        } else {
            lv_draw_arc_dsc_t ad;
            lv_draw_arc_dsc_init(&ad);
            ad.color = lv_color_hex(ORANGE);
            ad.width = FR_W;
            ad.rounded = 1;
            ad.center.x = (int32_t)(a.x1 + s->cx);
            ad.center.y = (int32_t)(a.y1 + s->cy);
            ad.radius = (uint16_t)s->r;
            ad.start_angle = (lv_value_precise_t)s->a0;
            ad.end_angle = (lv_value_precise_t)(s->a0 + 90.0f * f);
            lv_draw_arc(layer, &ad);
        }
    }
}

static void changed(void) { if (g_change_cb) g_change_cb(); }

// ---------- конец отсчёта ----------
// Время вышло: состояние DONE и уведомление (включает экран и показывает тост, если часы не заблокированы PIN).
static void check_done(void)
{
    if (T.st != T_RUN || remaining() != 0) return;
    T.st = T_DONE;
    T.remain_ms = 0;
    char len[24], txt[48];
    fmt_len(len, sizeof len, total_ms());
    snprintf(txt, sizeof txt, "Прошло: %s", len);
    int64_t now;
    messages_add(MSG_ID_TIMER, clock_utc(&now) ? (uint32_t)now : 0, "Таймер", "Время вышло", txt);
    haptic_timer_done();
    changed();
}

static void refresh(void);

static void bg_cb(lv_timer_t *t)
{
    check_done();
    if (scr) refresh();
    if (T.st != T_RUN) lv_timer_pause(t);          // ничего не идёт - процессор не будим
}

static void bg_start(void)
{
    if (bg) lv_timer_resume(bg); else bg = lv_timer_create(bg_cb, 250, NULL);
}

// ---------- обновление экрана ----------
static void refresh(void)
{
    if (!scr) return;
    check_done();
    uint32_t rem = remaining();
    uint32_t secs = (rem + 999) / 1000;            // округляем вверх: 7 секунд с хвостиком показываем как 00:08, пока не пройдёт
    char b[12];
    snprintf(b, sizeof b, "%02u:%02u", (unsigned)(secs / 60), (unsigned)(secs % 60));
    lv_label_set_text(time_lbl, b);
    char len[24];
    fmt_len(len, sizeof len, total_ms());
    lv_label_set_text(right_lbl, len);

    const char *cap = "ОСТАЛОСЬ", *status = "Идёт отсчёт", *main_txt = "Пауза", *reset_txt = "Сброс";
    switch (T.st) {
    case T_IDLE:  cap = "УСТАНОВЛЕНО"; status = "Нажмите на время"; main_txt = "Старт"; break;
    case T_RUN:   break;
    case T_PAUSE: status = "Пауза"; main_txt = "Продолжить"; break;
    case T_DONE:  cap = "ГОТОВО"; status = "Время вышло"; main_txt = "Заново"; break;
    }
    lv_label_set_text(cap_lbl, cap);
    lv_label_set_text(status_lbl, status);
    lv_label_set_text(main_lbl, main_txt);
    lv_obj_t *rl = lv_obj_get_child(btn_reset, 0);
    if (rl) lv_label_set_text(rl, reset_txt);
    lv_obj_invalidate(frame);
}

static void tick_cb(lv_timer_t *t) { LV_UNUSED(t); if (T.st == T_RUN) refresh(); }

static void start_from(uint32_t remain)
{
    T.remain_ms = remain;
    T.t0 = lv_tick_get();
    T.st = T_RUN;
    bg_start();
}

static void main_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    haptic_tick();
    switch (T.st) {
    case T_IDLE:  start_from(total_ms()); break;
    case T_RUN:   T.remain_ms = remaining(); T.st = T_PAUSE; break;
    case T_PAUSE: start_from(T.remain_ms); break;
    case T_DONE:  start_from(total_ms()); break;
    }
    refresh();
    changed();
}

static void reset_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    haptic_tick();
    T.st = T_IDLE;
    T.remain_ms = total_ms();
    refresh();
    changed();
}

static lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color, int y, int w);

// ---------- выбор времени ----------
static lv_obj_t *pk_scr, *pk_min, *pk_sec;

static void picker_close(void)
{
    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_MOVE_RIGHT, 200, 0, true);   // экран выбора удаляется
    pk_scr = pk_min = pk_sec = NULL;
    refresh();
}

static void picker_back_cb(lv_event_t *e) { LV_UNUSED(e); picker_close(); }

static void picker_set(uint32_t ms)
{
    unsigned m = ms / 60000, sec = ms / 1000 % 60;
    if (m > MAX_MIN) m = MAX_MIN;
    lv_roller_set_selected(pk_min, m, LV_ANIM_OFF);
    lv_roller_set_selected(pk_sec, sec, LV_ANIM_OFF);
}

static void picker_done_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    uint32_t ms = (lv_roller_get_selected(pk_min) * 60u + lv_roller_get_selected(pk_sec)) * 1000u;
    if (ms == 0) { sys_toast("Выберите время"); return; }
    g_total_ms = ms;
    T.st = T_IDLE;
    T.remain_ms = ms;
    picker_close();
    changed();
}

static void picker_chip_cb(lv_event_t *e)
{
    picker_set((uint32_t)(uintptr_t)lv_event_get_user_data(e));
}

static lv_obj_t *picker_roller(lv_obj_t *body, int x, int count)
{
    static char opts[300 + 1];                       // "00\n01\n...": до 100 значений по 3 символа
    int n = 0;
    for (int i = 0; i < count; i++) n += snprintf(opts + n, sizeof opts - (size_t)n, i ? "\n%02d" : "%02d", i);
    lv_obj_t *r = lv_roller_create(body);
    lv_roller_set_options(r, opts, LV_ROLLER_MODE_INFINITE);
    lv_roller_set_visible_row_count(r, 3);
    lv_obj_set_width(r, 140);
    lv_obj_set_height(r, 172);
    lv_obj_set_pos(r, x, 24);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(r, 0, 0);
    lv_obj_set_style_text_font(r, WATCH_FONT_LARGE, 0);
    lv_obj_set_style_text_color(r, lv_color_hex(0x5A5A5E), 0);
    lv_obj_set_style_text_line_space(r, 18, 0);
    lv_obj_set_style_bg_color(r, lv_color_hex(WS_CARD), LV_PART_SELECTED);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_PART_SELECTED);
    lv_obj_set_style_radius(r, 20, LV_PART_SELECTED);
    lv_obj_set_style_text_font(r, WATCH_FONT_BOLD, LV_PART_SELECTED);
    lv_obj_set_style_text_color(r, lv_color_white(), LV_PART_SELECTED);
    return r;
}

static void picker_open(void)
{
    lv_obj_t *body;
    pk_scr = sys_screen_create("Время", picker_back_cb, &body);
    lv_obj_remove_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_layout(body, LV_LAYOUT_NONE);
    lv_obj_set_style_pad_all(body, 0, 0);

    lv_obj_t *l1 = label(body, "МИНУТЫ", WATCH_FONT_SMALL, 0x8E8E93, 0, 140);
    lv_obj_set_pos(l1, 45, 0);
    lv_obj_t *l2 = label(body, "СЕКУНДЫ", WATCH_FONT_SMALL, 0x8E8E93, 0, 140);
    lv_obj_set_pos(l2, 225, 0);
    pk_min = picker_roller(body, 45, MAX_MIN + 1);
    pk_sec = picker_roller(body, 225, 60);
    picker_set(total_ms());

    static const struct { const char *name; uint32_t ms; } chips[4] = {
        { "30 с", 30000 }, { "1 мин", 60000 }, { "5 мин", 300000 }, { "10 мин", 600000 } };
    for (int i = 0; i < 4; i++) {
        lv_obj_t *c = lv_button_create(body);
        lv_obj_set_size(c, 84, 46);
        lv_obj_set_pos(c, 20 + i * 90, 206);
        lv_obj_set_style_radius(c, 23, 0);
        lv_obj_set_style_shadow_width(c, 0, 0);
        lv_obj_set_style_pad_all(c, 0, 0);
        lv_obj_set_style_bg_color(c, lv_color_hex(WS_FILL), 0);
        lv_obj_set_style_bg_color(c, lv_color_hex(WS_FILL2), LV_STATE_PRESSED);
        lv_obj_t *t = lv_label_create(c);
        lv_label_set_text(t, chips[i].name);
        lv_obj_set_style_text_font(t, WATCH_FONT_BODY, 0);
        lv_obj_set_style_text_color(t, lv_color_white(), 0);
        lv_obj_center(t);
        lv_obj_add_event_cb(c, picker_chip_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)chips[i].ms);
    }

    lv_obj_t *ok = lv_button_create(body);
    lv_obj_set_size(ok, 330, 65);
    lv_obj_set_pos(ok, 40, 276);
    lv_obj_set_style_radius(ok, 33, 0);
    lv_obj_set_style_shadow_width(ok, 0, 0);
    lv_obj_set_style_bg_color(ok, lv_color_hex(ORANGE), 0);
    lv_obj_set_style_bg_color(ok, lv_color_hex(0xC66A00), LV_STATE_PRESSED);
    lv_obj_t *ol = lv_label_create(ok);
    lv_label_set_text(ol, "Готово");
    lv_obj_set_style_text_font(ol, WATCH_FONT_BOLD_S, 0);
    lv_obj_set_style_text_color(ol, lv_color_black(), 0);
    lv_obj_center(ol);
    lv_obj_add_event_cb(ok, picker_done_cb, LV_EVENT_CLICKED, NULL);

    lv_screen_load_anim(pk_scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);     // экран таймера остаётся
}

static void duration_cb(lv_event_t *e)          // нажатие на время: выбрать длительность (только пока не запущено)
{
    LV_UNUSED(e);
    if (T.st != T_IDLE && T.st != T_DONE) return;
    picker_open();
}

static lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color, int y, int w)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_width(l, w);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(l, (W - w) / 2, y);
    return l;
}

static lv_obj_t *pill(lv_obj_t *body, int x, int w, uint32_t bg, uint32_t fg, lv_event_cb_t cb, lv_obj_t **text_out)
{
    lv_obj_t *b = lv_button_create(body);
    lv_obj_set_size(b, w, 65);
    lv_obj_set_pos(b, x, 275);
    lv_obj_set_style_radius(b, 33, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg == ORANGE ? 0xC66A00 : WS_FILL2), LV_STATE_PRESSED);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, "");
    lv_obj_set_style_text_font(l, WATCH_FONT_BOLD_S, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(fg), 0);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    if (text_out) *text_out = l;
    return b;
}

// Вкладка «Таймер» экрана «Часы» (clock_app.c): right - надпись справа в шапке (длительность, по нажатию - выбор).
void timer_tab_build(lv_obj_t *body, lv_obj_t *hub_scr, lv_obj_t *right)
{
    build_path();
    if (!g_inited) {                     // первый запуск; дальше идущий или готовый таймер не трогаем
        g_inited = true;
        memset(&T, 0, sizeof T);
        T.st = T_IDLE;
        T.remain_ms = total_ms();
    }

    scr = hub_scr;
    right_lbl = right;
    lv_obj_remove_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_layout(body, LV_LAYOUT_NONE);
    lv_obj_set_style_pad_all(body, 0, 0);
    lv_obj_add_flag(right_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(right_lbl, 16);
    lv_obj_add_event_cb(right_lbl, duration_cb, LV_EVENT_CLICKED, NULL);

    cap_lbl = label(body, "", WATCH_FONT_SMALL, 0x8E8E93, 71, 300);
    lv_obj_set_style_text_letter_space(cap_lbl, 2, 0);
    time_lbl = label(body, "", WATCH_FONT_DIGITS, 0xFFFFFF, 110, 380);
    lv_obj_add_flag(time_lbl, LV_OBJ_FLAG_CLICKABLE);                       // нажатие на цифры тоже открывает выбор времени
    lv_obj_set_ext_click_area(time_lbl, 10);
    lv_obj_add_event_cb(time_lbl, duration_cb, LV_EVENT_CLICKED, NULL);
    status_lbl = label(body, "", WATCH_FONT_BODY, 0xA4A5AA, 213, 340);
    btn_reset = pill(body, 39, 112, WS_FILL, 0xFFFFFF, reset_cb, NULL);
    btn_main  = pill(body, 163, 206, ORANGE, 0x000000, main_cb, &main_lbl);

    // рамка поверх всего: дорожка серая, прогресс рисуется поверх
    frame = lv_obj_create(scr);
    lv_obj_remove_style_all(frame);
    lv_obj_remove_flag(frame, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(frame, LV_OBJ_FLAG_FLOATING);
    lv_obj_set_size(frame, W, H);
    lv_obj_set_pos(frame, 0, 0);
    lv_obj_set_style_radius(frame, FR_R, 0);
    lv_obj_set_style_border_width(frame, FR_W, 0);
    lv_obj_set_style_border_color(frame, lv_color_hex(WS_FILL2), 0);
    lv_obj_set_style_border_opa(frame, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(frame, frame_draw_cb, LV_EVENT_DRAW_POST, NULL);

    tick = lv_timer_create(tick_cb, 100, NULL);
    refresh();
}

void timer_tab_destroy(void)
{
    if (tick) { lv_timer_delete(tick); tick = NULL; }
    if (right_lbl) {                                       // надпись принадлежит шапке «Часов»: отдаём чистой
        lv_obj_remove_event_cb(right_lbl, duration_cb);
        lv_obj_remove_flag(right_lbl, LV_OBJ_FLAG_CLICKABLE);
        lv_label_set_text(right_lbl, "");
    }
    if (frame) lv_obj_delete(frame);
    frame = right_lbl = NULL;
    scr = NULL;
}

// ---------- управление извне ----------
timer_state_t timer_state(void) { check_done(); return (timer_state_t)T.st; }
uint32_t timer_total_ms(void)   { return total_ms(); }
uint32_t timer_remaining_ms(void) { return T.st == T_IDLE ? total_ms() : remaining(); }

void timer_pause(void)
{
    if (T.st != T_RUN) return;
    T.remain_ms = remaining();
    T.st = T_PAUSE;
    refresh();
    changed();
}

void timer_resume(void)
{
    if (T.st == T_PAUSE) start_from(T.remain_ms);
    else if (T.st == T_DONE) start_from(total_ms());
    else return;
    refresh();
    changed();
}

void timer_stop(void)
{
    T.st = T_IDLE;
    T.remain_ms = total_ms();
    refresh();
    changed();
}

void timer_set_change_cb(void (*cb)(void)) { g_change_cb = cb; }
