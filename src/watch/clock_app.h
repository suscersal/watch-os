// clock_app.h - приложение «Часы»: одно приложение с вкладками внизу (как «Часы» на Android) вместо трёх отдельных:
// Будильник, Секундомер, Таймер. Сама логика вкладок - alarm_app.c, stopwatch_app.c, timer_app.c (функции *_tab_build/*_tab_destroy);
// здесь экран, панель вкладок и переключение. Будильник, секундомер и таймер работают в фоне и при закрытых «Часах».
#pragma once
#include "lvgl_inc.h"

typedef enum { CLOCK_TAB_ALARM, CLOCK_TAB_STOPWATCH, CLOCK_TAB_TIMER, CLOCK_TAB_COUNT } clock_tab_t;

void clock_open_tab(lv_obj_t *launcher, clock_tab_t tab);
void clock_open(lv_obj_t *launcher);       // открывает вкладку, на которой «Часы» закрыли в прошлый раз (первый раз - будильник)
