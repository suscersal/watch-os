#include "voice_ui.h"
#include "ai.h"
#include "audio.h"
#include "fs.h"
#include "sys_ui.h"
#include "watch_fonts.h"
#include "ws_style.h"
#include <stdio.h>
#include <string.h>

#define MIN_MS 600      // короче - скорее всего случайное нажатие

#define REC_RED 0xFF3B30

static char       g_path[112] = "data/voice.wav";
static lv_obj_t  *g_dlg, *g_time, *g_level, *g_hint;
static lv_timer_t *g_timer;
static voice_cb   g_cb;
static void      *g_ud;

void voice_init(const char *root)
{
    snprintf(g_path, sizeof g_path, "%s/voice.wav", root);
    fs_mkdir(root);
}

static void close_dialog(void)
{
    if (g_timer) { lv_timer_delete(g_timer); g_timer = NULL; }
    if (g_dlg) { lv_obj_delete_async(g_dlg); g_dlg = NULL; }
    g_time = g_level = g_hint = NULL;
}

static void finish(bool send)
{
    if (!g_dlg) return;
    voice_cb cb = g_cb;
    void *ud = g_ud;
    g_cb = NULL; g_ud = NULL;

    uint32_t ms = audio_rec_ms();
    audio_rec_stop();
    if (g_timer) { lv_timer_delete(g_timer); g_timer = NULL; }

    if (!send || ms < MIN_MS) {
        fs_remove(g_path);
        close_dialog();
        if (cb) cb(false, send ? "Слишком коротко" : "", ud);
        return;
    }

    if (g_hint) lv_label_set_text(g_hint, "Расшифровываю...");
    if (g_level) lv_obj_add_flag(g_level, LV_OBJ_FLAG_HIDDEN);
    lv_refr_now(NULL);                          // расшифровка блокирующая: сначала рисуем статус

    char text[512], err[96];
    bool ok = ai_transcribe(g_path, text, sizeof text, err, sizeof err);
    fs_remove(g_path);                          // запись голоса на часах не храним
    close_dialog();
    if (cb) cb(ok, ok ? text : err, ud);
}

static void stop_cb(lv_event_t *e)   { LV_UNUSED(e); finish(true); }
static void cancel_cb(lv_event_t *e) { LV_UNUSED(e); finish(false); }

static void tick_cb(lv_timer_t *t)
{
    LV_UNUSED(t);
    uint32_t ms = audio_rec_ms();
    if (ms >= AI_STT_MAX_MS) { finish(true); return; }
    if (g_time) lv_label_set_text_fmt(g_time, "%u:%02u", (unsigned)(ms / 60000), (unsigned)(ms / 1000 % 60));
    if (g_level) lv_bar_set_value(g_level, audio_rec_level(), LV_ANIM_OFF);
}

void voice_cancel(void)
{
    if (!g_dlg) return;
    audio_rec_stop();
    fs_remove(g_path);
    g_cb = NULL; g_ud = NULL;
    close_dialog();
}

void voice_listen(voice_cb cb, void *ud)
{
    if (g_dlg) return;                          // уже идёт запись
    sys_keyboard_hide();
    audio_stop();                               // не пишем вместе с воспроизведением
    if (!audio_rec_start(g_path)) {
        if (cb) cb(false, "Микрофон недоступен", ud);
        return;
    }
    g_cb = cb; g_ud = ud;

    g_dlg = lv_obj_create(lv_layer_top());      // затемнение, перехватывает все касания
    lv_obj_remove_style_all(g_dlg);
    lv_obj_set_size(g_dlg, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(g_dlg, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(g_dlg, LV_OPA_60, 0);
    lv_obj_add_flag(g_dlg, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *card = lv_obj_create(g_dlg);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_width(card, lv_pct(88));
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(WS_CARD), 0);
    lv_obj_set_style_radius(card, 28, 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_pad_all(card, 16, 0);
    lv_obj_set_style_pad_row(card, 12, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    g_hint = lv_label_create(card);
    lv_label_set_text(g_hint, "Говорите");
    lv_obj_set_style_text_color(g_hint, lv_color_white(), 0);
    lv_obj_set_style_text_font(g_hint, WATCH_FONT_LARGE, 0);

    g_time = lv_label_create(card);
    lv_label_set_text(g_time, "0:00");
    lv_obj_set_style_text_color(g_time, lv_color_hex(REC_RED), 0);
    lv_obj_set_style_text_font(g_time, WATCH_FONT_MID, 0);

    g_level = lv_bar_create(card);
    lv_obj_set_size(g_level, lv_pct(100), 8);
    lv_bar_set_range(g_level, 0, 100);
    lv_obj_set_style_bg_color(g_level, lv_color_hex(WS_FILL), 0);
    lv_obj_set_style_bg_color(g_level, lv_color_hex(REC_RED), LV_PART_INDICATOR);

    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_gap(row, 10, 0);
    for (int done = 0; done < 2; done++) {
        lv_obj_t *b = lv_button_create(row);
        lv_obj_set_height(b, 52);
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_style_radius(b, 26, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(done ? ws_accent() : WS_FILL), 0);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, done ? "Готово" : "Отмена");
        lv_obj_center(l);
        lv_obj_add_event_cb(b, done ? stop_cb : cancel_cb, LV_EVENT_CLICKED, NULL);
    }

    g_timer = lv_timer_create(tick_cb, 100, NULL);
}
