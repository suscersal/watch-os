// stopwatch_app.h - встроенное приложение "Секундомер": старт/стоп, круги, сброс.
// Отсчёт идёт и при закрытом приложении (считается по lv_tick_get, таймеров не держит).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "lvgl_inc.h"

// Экран - вкладка приложения «Часы» (clock_app.h); эти две функции вызывает только оно.
void stopwatch_tab_build(lv_obj_t *content, lv_obj_t *hub_scr);
void stopwatch_tab_destroy(void);

bool     stopwatch_running(void);
uint32_t stopwatch_elapsed_ms(void);
bool     stopwatch_active(void);     // идёт или остановлен, но не сброшен (для значка в строке состояния)
void     stopwatch_pause(void);      // идёт -> стоп
void     stopwatch_resume(void);     // стоп -> идёт
void     stopwatch_reset(void);      // обнулить время и круги
