// game2048_app.c - игра 2048, написанная с упором на батарею (часы на AMOLED):
//  * ни одного таймера и ни одной анимации: пока палец не коснулся экрана, процессор ничего не рисует и спит;
//  * после хода перерисовываются только изменившиеся клетки и подписи (LVGL обновляет лишь «грязные» области);
//  * фон чисто чёрный, плитки тёмные и приглушённые: на AMOLED чёрный пиксель не светится и не потребляет энергию;
//  * свайп распознаётся по двум событиям (нажатие и отпускание), без опроса движения пальца;
//  * вибромотор только в конце партии, один короткий импульс;
//  * сохранение не после каждого хода (запись во флеш стоит энергии и ресурса), а при выходе, в конце партии
//    и раз в SAVE_EVERY ходов.
// Выход - кнопка «назад» (свайпы вправо и вверх заняты игрой) или аппаратная кнопка.
#include "game2048_app.h"
#include "game2048.h"
#include "haptic.h"
#include "plat.h"
#include "storage.h"
#include "sys_ui.h"
#include "watch_fonts.h"
#include "ws_style.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define APP_ID      "sys_2048"
#define GAP         8
#define SWIPE_MIN   28      // на столько пикселей надо сдвинуть палец, чтобы это считалось свайпом
#define SAVE_EVERY  32      // ходов между промежуточными сохранениями
#define WIN_EXP     11      // плитка 2048

static lv_obj_t *g_launcher, *scr, *board, *cell[G2048_CELLS], *cell_lbl[G2048_CELLS];
static lv_obj_t *score_lbl, *best_lbl, *over;
static uint8_t   shown[G2048_CELLS];       // что сейчас нарисовано в клетке (0xFF - ещё ничего)
static uint32_t  shown_score = 0xFFFFFFFFu, shown_best = 0xFFFFFFFFu;
static g2048_t   g;
static uint32_t  best;
static int       moves_unsaved;
static bool      won_shown, game_over, best_dirty;
static lv_point_t press_pt;
static bool      pressed;

// Приглушённая палитра: даже старшие плитки не светятся белым, чтобы не жечь AMOLED и глаза ночью.
static uint32_t tile_color(int e)
{
    static const uint32_t pal[] = {
        0x17171A,   // пусто
        0x34343A,   // 2
        0x433C33,   // 4
        0x7A4F25,   // 8
        0x8A4222,   // 16
        0x8A3327,   // 32
        0x8F2620,   // 64
        0x75681F,   // 128
        0x6B621A,   // 256
        0x5F6A1B,   // 512
        0x37693A,   // 1024
        0x2A7A5C,   // 2048
        0x286089,   // 4096
        0x3A4F94,   // 8192
        0x5A3F94,   // 16384+
    };
    int n = (int)(sizeof pal / sizeof pal[0]);
    return pal[e < n ? e : n - 1];
}

static const lv_font_t *tile_font(int e)
{
    if (e <= 9)  return WATCH_FONT_BOLD;       // до 512
    if (e <= 13) return WATCH_FONT_BOLD_S;     // 1024..8192
    return WATCH_FONT_SMALL;                   // 16384 и больше
}

// ---------- сохранение ----------
static void save_state(void)
{
    char s[G2048_CELLS + 1], num[16];
    if (game_over) {
        storage_remove(APP_ID, "board");       // следующая игра начнётся с нуля
    } else {
        g2048_save_board(&g, s);
        storage_set(APP_ID, "board", s);
        snprintf(num, sizeof num, "%lu", (unsigned long)g.score);
        storage_set(APP_ID, "score", num);
    }
    if (best_dirty) {
        snprintf(num, sizeof num, "%lu", (unsigned long)best);
        storage_set(APP_ID, "best", num);
        best_dirty = false;
    }
    moves_unsaved = 0;
}

static uint32_t new_seed(void)
{
    uint32_t s = 0;
    if (!plat_random(&s, sizeof s) || !s) s = lv_tick_get() * 2654435761u + 1;
    return s;
}

static void load_state(void)
{
    char buf[STORE_VAL];
    best = storage_get(APP_ID, "best", buf, sizeof buf) ? (uint32_t)strtoul(buf, NULL, 10) : 0;
    uint32_t score = storage_get(APP_ID, "score", buf, sizeof buf) ? (uint32_t)strtoul(buf, NULL, 10) : 0;
    if (storage_get(APP_ID, "board", buf, sizeof buf) && g2048_load_board(&g, buf, score, new_seed())) {
        game_over = !g2048_can_move(&g);
        won_shown = g2048_max_exp(&g) >= WIN_EXP;
    } else {
        g2048_new(&g, new_seed());
        game_over = won_shown = false;
    }
    if (g.score > best) best = g.score;
    best_dirty = false;
    moves_unsaved = 0;
}

// ---------- перерисовка: только то, что изменилось ----------
static void refresh(void)
{
    for (int i = 0; i < G2048_CELLS; i++) {
        if (shown[i] == g.t[i]) continue;
        shown[i] = g.t[i];
        int e = g.t[i];
        lv_obj_set_style_bg_color(cell[i], lv_color_hex(tile_color(e)), 0);
        if (!e) { lv_obj_add_flag(cell_lbl[i], LV_OBJ_FLAG_HIDDEN); continue; }
        char t[16];
        snprintf(t, sizeof t, "%lu", (unsigned long)(1u << (e & 31)));
        lv_label_set_text(cell_lbl[i], t);
        lv_obj_set_style_text_font(cell_lbl[i], tile_font(e), 0);
        lv_obj_set_style_text_color(cell_lbl[i], lv_color_hex(e <= 2 ? 0xD0D0D4 : 0xEFEFEF), 0);
        lv_obj_remove_flag(cell_lbl[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_center(cell_lbl[i]);
    }
    char t[16];
    if (shown_score != g.score) {
        shown_score = g.score;
        snprintf(t, sizeof t, "%lu", (unsigned long)g.score);
        lv_label_set_text(score_lbl, t);
    }
    if (shown_best != best) {
        shown_best = best;
        snprintf(t, sizeof t, "%lu", (unsigned long)best);
        lv_label_set_text(best_lbl, t);
    }
    if (game_over) lv_obj_remove_flag(over, LV_OBJ_FLAG_HIDDEN);
    else           lv_obj_add_flag(over, LV_OBJ_FLAG_HIDDEN);
}

static void new_game(void)
{
    g2048_new(&g, new_seed());
    game_over = won_shown = false;
    save_state();
    refresh();
}

// ---------- ввод ----------
static void do_move(int dir)
{
    if (game_over) return;
    if (!g2048_move(&g, dir, NULL)) return;      // ход ничего не изменил: не рисуем и не пишем
    if (g.score > best) { best = g.score; best_dirty = true; }
    if (!g2048_can_move(&g)) {
        game_over = true;
        save_state();                            // партия окончена: рекорд сохраняем сразу
        haptic_tick();
    } else if (++moves_unsaved >= SAVE_EVERY) {
        save_state();
    }
    if (!won_shown && g2048_max_exp(&g) >= WIN_EXP) {
        won_shown = true;
        sys_toast("2048! Можно играть дальше");
    }
    refresh();
}

static void touch_cb(lv_event_t *e)
{
    lv_indev_t *in = lv_indev_active();
    if (!in) return;
    lv_event_code_t c = lv_event_get_code(e);
    lv_point_t p;
    lv_indev_get_point(in, &p);
    if (c == LV_EVENT_PRESSED) { press_pt = p; pressed = true; return; }
    if (c != LV_EVENT_RELEASED || !pressed) return;
    pressed = false;
    int dx = p.x - press_pt.x, dy = p.y - press_pt.y;
    int ax = abs(dx), ay = abs(dy);
    if (ax < SWIPE_MIN && ay < SWIPE_MIN) return;
    if (ax >= ay) do_move(dx > 0 ? G2048_RIGHT : G2048_LEFT);
    else          do_move(dy > 0 ? G2048_DOWN  : G2048_UP);
}

static void back_cb(lv_event_t *e)
{
    LV_UNUSED(e);                                // зовётся и кнопкой, и sys_screen_exit(): e может быть NULL
    save_state();
    lv_screen_load_anim(g_launcher, LV_SCREEN_LOAD_ANIM_MOVE_RIGHT, 200, 0, true);
}

static void confirm_cb(bool ok, void *ud)
{
    LV_UNUSED(ud);
    if (ok && scr) new_game();
}

static void restart_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (game_over) new_game();
    else sys_confirm("Новая игра", "Начать заново? Текущая партия пропадёт.", confirm_cb, NULL);
}

static void again_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    new_game();
}

static void deleted_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    scr = board = score_lbl = best_lbl = over = NULL;
    for (int i = 0; i < G2048_CELLS; i++) cell[i] = cell_lbl[i] = NULL;
}

// ---------- построение экрана ----------
static lv_obj_t *plain_box(lv_obj_t *parent, int x, int y, int w, int h, uint32_t bg, int radius)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);   // нажатия идут на сам экран
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_shadow_width(o, 0, 0);
    return o;
}

static lv_obj_t *score_card(lv_obj_t *parent, int x, int y, int w, const char *caption)
{
    lv_obj_t *card = plain_box(parent, x, y, w, 56, WS_CARD, 16);
    lv_obj_t *cap = lv_label_create(card);
    lv_label_set_text(cap, caption);
    lv_obj_set_style_text_font(cap, WATCH_FONT_SMALL, 0);
    lv_obj_set_style_text_color(cap, lv_color_hex(WS_TEXT2), 0);
    lv_obj_align(cap, LV_ALIGN_TOP_MID, 0, 6);
    lv_obj_t *val = lv_label_create(card);
    lv_label_set_text(val, "0");
    lv_obj_set_style_text_font(val, WATCH_FONT_BOLD_S, 0);
    lv_obj_set_style_text_color(val, lv_color_white(), 0);
    lv_obj_align(val, LV_ALIGN_BOTTOM_MID, 0, -6);
    return val;
}

void game2048_open(lv_obj_t *launcher)
{
    g_launcher = launcher;
    load_state();
    memset(shown, 0xFF, sizeof shown);
    shown_score = shown_best = 0xFFFFFFFFu;
    pressed = false;

    int W = (int)lv_display_get_horizontal_resolution(NULL);
    int H = (int)lv_display_get_vertical_resolution(NULL);
    if (W < 200 || H < 250) { W = 410; H = 502; }

    scr = lv_obj_create(NULL);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_set_style_text_font(scr, WATCH_FONT_BODY, 0);
    lv_obj_set_user_data(scr, (void *)back_cb);            // аппаратная кнопка выходит через sys_screen_exit()
    lv_obj_add_event_cb(scr, deleted_cb, LV_EVENT_DELETE, NULL);
    lv_obj_add_event_cb(scr, touch_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(scr, touch_cb, LV_EVENT_RELEASED, NULL);

    // верхний ряд: назад, счёт, рекорд, заново (ниже общей строки состояния и в дуге скруглённого угла)
    ws_round_button(scr, 56, LV_SYMBOL_LEFT, WS_CARD, 0xFFFFFF, NULL, back_cb, NULL);
    lv_obj_t *back = lv_obj_get_child(scr, -1);
    lv_obj_set_pos(back, 24, 29);
    score_lbl = score_card(scr, 92, 29, 104, "Счёт");
    best_lbl  = score_card(scr, 204, 29, 104, "Рекорд");
    ws_round_button(scr, 48, LV_SYMBOL_REFRESH, WS_CARD, 0xFFFFFF, NULL, restart_cb, NULL);
    lv_obj_t *rb = lv_obj_get_child(scr, -1);
    lv_obj_set_pos(rb, 316, 33);

    // поле
    int bs = W - 70;
    if (bs > H - 162) bs = H - 162;
    int tile = (bs - 5 * GAP) / 4;
    bs = tile * 4 + 5 * GAP;
    int bx = (W - bs) / 2, by = 104;
    board = plain_box(scr, bx, by, bs, bs, WS_CARD, 18);
    for (int i = 0; i < G2048_CELLS; i++) {
        int r = i / 4, c = i % 4;
        cell[i] = plain_box(board, GAP + c * (tile + GAP), GAP + r * (tile + GAP), tile, tile, tile_color(0), 12);
        cell_lbl[i] = lv_label_create(cell[i]);
        lv_obj_add_flag(cell_lbl[i], LV_OBJ_FLAG_HIDDEN);
    }

    // конец партии: затемнение поля, надпись и кнопка (скрыто, пока игра идёт)
    over = plain_box(scr, bx, by, bs, bs, 0x000000, 18);
    lv_obj_set_style_bg_opa(over, LV_OPA_80, 0);
    lv_obj_add_flag(over, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *ol = lv_label_create(over);
    lv_label_set_text(ol, "Игра окончена");
    lv_obj_set_style_text_font(ol, WATCH_FONT_BOLD, 0);
    lv_obj_set_style_text_color(ol, lv_color_white(), 0);
    lv_obj_align(ol, LV_ALIGN_CENTER, 0, -38);
    lv_obj_t *ab = lv_button_create(over);
    lv_obj_set_size(ab, 170, 56);
    lv_obj_set_style_radius(ab, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(ab, 0, 0);
    lv_obj_set_style_bg_color(ab, lv_color_hex(WS_ORANGE), 0);
    lv_obj_set_style_bg_color(ab, lv_color_hex(WS_FILL2), LV_STATE_PRESSED);
    lv_obj_align(ab, LV_ALIGN_CENTER, 0, 36);
    lv_obj_add_event_cb(ab, again_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *al = lv_label_create(ab);
    lv_label_set_text(al, "Заново");
    lv_obj_set_style_text_font(al, WATCH_FONT_BOLD_S, 0);
    lv_obj_set_style_text_color(al, lv_color_white(), 0);
    lv_obj_center(al);

    refresh();
    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
}
