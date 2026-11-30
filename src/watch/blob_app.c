// blob_app.c - «Блоб»: модель вращается на месте, как тарелка в микроволновке, и играет музыка.
// Модель заранее отрендерена в 24 JPEG-кадра оборота (assets/blob/f00..f23.jpg, 320x320, tools/render_blob.py),
// поэтому 3D на часах не считается: на каждый тик раскодируется один кадр (~5 КБ в ОЗУ на кадр, все кадры - ~110 КБ).
// Для батареи: таймер кадров живёт только пока приложение открыто; нажатие ставит на паузу и вращение, и музыку
// (на паузе таймер остановлен и экран не перерисовывается). Музыка (assets/blob/music.wav) играет по кругу.
// Выход - свайп вправо (каркас sys_screen_create_root) или аппаратная кнопка.
#include "blob_app.h"
#include "fs.h"
#include "audio.h"
#include "jpeg_img.h"
#include "sys_ui.h"
#include "watch_fonts.h"
#include "ws_style.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef WATCH_ROOT
#define WATCH_ROOT ""
#endif
#define BLOB_DIR   WATCH_ROOT "assets/blob"
#define FRAMES     24
#define FRAME_MS   90       // ~11 кадров/с: оборот за ~2 с
#define IMG_SIZE   320

static lv_obj_t   *g_launcher, *scr, *img, *hint;
static lv_timer_t *tick;
static char       *data[FRAMES];
static size_t      len[FRAMES];
static int         cur, loaded;
static jpeg_img_t *shown;
static bool        paused;

static void show_frame(int i)
{
    if (!data[i] || !img) return;
    jpeg_img_t *n = jpeg_img_decode((const uint8_t *)data[i], len[i], IMG_SIZE, IMG_SIZE);
    if (!n) return;
    lv_image_set_src(img, &n->dsc);
    if (shown) jpeg_img_free(shown);
    shown = n;
}

static void tick_cb(lv_timer_t *t)
{
    LV_UNUSED(t);
    cur = (cur + 1) % FRAMES;
    show_frame(cur);
    if (audio_finished()) audio_play(BLOB_DIR "/music.wav", 23500);   // по кругу
}

static void set_paused(bool p)
{
    paused = p;
    if (p) { lv_timer_pause(tick); audio_pause(); }
    else   { lv_timer_resume(tick); audio_resume(); }
    if (hint) lv_label_set_text(hint, p ? "Пауза - коснитесь" : "Коснитесь для паузы");
}

static void tap_cb(lv_event_t *e) { LV_UNUSED(e); set_paused(!paused); }

static void stop_all(void)
{
    if (tick) { lv_timer_delete(tick); tick = NULL; }
    audio_stop();
}

static void back_cb(lv_event_t *e)
{
    LV_UNUSED(e);                                // может быть NULL (аппаратная кнопка)
    stop_all();
    lv_screen_load_anim(g_launcher, sys_exit_anim(), 200, 0, true);
}

static void deleted_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    stop_all();
    if (shown) { jpeg_img_free(shown); shown = NULL; }
    for (int i = 0; i < FRAMES; i++) { free(data[i]); data[i] = NULL; }
    scr = img = hint = NULL;
}

void blob_open(lv_obj_t *launcher)
{
    g_launcher = launcher;
    lv_obj_t *body;
    scr = sys_screen_create_root("Блоб", back_cb, &body);
    lv_obj_add_event_cb(scr, deleted_cb, LV_EVENT_DELETE, NULL);
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_remove_flag(body, LV_OBJ_FLAG_SCROLLABLE);

    loaded = 0;
    for (int i = 0; i < FRAMES; i++) {
        char p[96];
        snprintf(p, sizeof p, BLOB_DIR "/f%02d.jpg", i);
        size_t n = 0;
        data[i] = fs_read_file_n(p, 64 * 1024, &n);
        len[i] = data[i] ? n : 0;
        if (data[i]) loaded++;
    }

    img = lv_image_create(body);
    lv_obj_align(img, LV_ALIGN_CENTER, 0, -10);
    lv_obj_add_flag(img, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(img, tap_cb, LV_EVENT_CLICKED, NULL);

    hint = lv_label_create(body);
    lv_obj_set_style_text_font(hint, WATCH_FONT_SMALL, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(WS_TEXT2), 0);
    lv_obj_set_width(hint, LV_PCT(100));
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -14);

    cur = 0;
    paused = false;
    if (loaded) {
        show_frame(0);
        lv_label_set_text(hint, "Коснитесь для паузы");
        audio_play(BLOB_DIR "/music.wav", 23500);
        tick = lv_timer_create(tick_cb, FRAME_MS, NULL);
    } else {
        lv_label_set_text(hint, "Нет файлов assets/blob");
    }
    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
}
