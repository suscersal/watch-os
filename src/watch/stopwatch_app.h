// stopwatch_app.h - встроенное приложение "Секундомер": старт/стоп, круги, сброс.
// Отсчёт идёт и при закрытом приложении (считается по lv_tick_get, таймеров не держит).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "lvgl_inc.h"

void stopwatch_open(lv_obj_t *launcher);

bool     stopwatch_running(void);
uint32_t stopwatch_elapsed_ms(void);
bool     stopwatch_active(void);     // идёт или остановлен, но не сброшен (для значка в строке состояния)
void     stopwatch_pause(void);      // идёт -> стоп
void     stopwatch_resume(void);     // стоп -> идёт
void     stopwatch_reset(void);      // обнулить время и круги
