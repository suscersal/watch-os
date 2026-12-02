#include "memlog_ui.h"
#include <stdio.h>
#include "lvgl_inc.h"
#include "memguard.h"
#include "memlog.h"
#include "sys_ui.h"

#define TOAST_GAP_MS 20000      // не чаще одного уведомления в 20 с, в журнал пишется каждый отказ

static uint32_t g_last_ms;
static bool     g_shown;

static void timer_cb(lv_timer_t *t)
{
    (void)t;
    memlog_fail_t f;
    bool failed = memlog_poll(&f);
    bool hard = failed && f.hard;
    // Режим экономии памяти: несколько настоящих отказов подряд - отключаем неважные службы, пока не успокоится.
    memguard_event_t ev = memguard_tick(lv_tick_get(), hard ? f.count : 0);
    if (ev == MEMGUARD_ENTERED) {
        memlog_note("MEMGUARD on: фоновые службы отключены");
        sys_toast("Мало памяти: фоновые службы отключены");
        return;                                 // вместо окна: оно уже показывало причину при первых отказах
    }
    if (ev == MEMGUARD_LEFT) {
        memlog_note("MEMGUARD off: службы включены");
        sys_toast("Память в норме: службы включены");
    }
    if (!hard || memguard_active()) return;
    uint32_t now = lv_tick_get();
    if (g_shown && now - g_last_ms < TOAST_GAP_MS) return;
    g_shown = true;
    g_last_ms = now;
    // Уведомление (тост), а не окно с кнопками: оно не перехватывает касания и само пропадает. Коротко и с виновником:
    // функция и флаги - из ESP-IDF (heap_caps), по ним видно, кто просит память (DMA, internal и т.п.).
    // Полные данные (приложение и т.д.) остаются в журнале memlog.txt.
    char msg[160];
    snprintf(msg, sizeof msg,
             "Не хватает памяти: нужно %u Б (0x%x, %s)\nСвободно %u Б, блок %u Б",
             (unsigned)f.first_size, f.first_caps, f.first_fn,
             (unsigned)f.int_free, (unsigned)f.int_largest);
    sys_toast(msg);
}

void memlog_ui_init(void) { lv_timer_create(timer_cb, 500, NULL); }
