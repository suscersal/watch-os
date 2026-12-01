#include "memlog_ui.h"
#include <stdio.h>
#include "lvgl_inc.h"
#include "memlog.h"
#include "sys_ui.h"

#define DIALOG_GAP_MS 20000     // не чаще одного окна в 20 с, в журнал пишется каждый отказ

static uint32_t g_last_ms;
static bool     g_shown;

static void timer_cb(lv_timer_t *t)
{
    (void)t;
    memlog_fail_t f;
    if (!memlog_poll(&f) || !f.hard) return;
    uint32_t now = lv_tick_get();
    if (g_shown && now - g_last_ms < DIALOG_GAP_MS) return;
    g_shown = true;
    g_last_ms = now;
    char msg[300];
    snprintf(msg, sizeof msg,
             "Не хватило оперативной памяти: нужно %u Б, свободно %u Б, самый большой блок %u Б%s%s.\n"
             "Журнал можно выгрузить в приложении на телефоне: «Выгрузить журнал памяти».",
             (unsigned)f.first_size, (unsigned)f.int_free, (unsigned)f.int_largest,
             f.app[0] ? ", приложение " : "", f.app);
    sys_confirm("Не хватает памяти", msg, NULL, NULL);
}

void memlog_ui_init(void) { lv_timer_create(timer_cb, 500, NULL); }
