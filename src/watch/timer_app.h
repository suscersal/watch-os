// timer_app.h - встроенное приложение "Таймер": обратный отсчёт, прогресс рисуется по рамке экрана.
// Таймер живёт и при закрытом приложении; строка состояния (statusbar) показывает его и управляет им через функции ниже.
#pragma once
#include <stdint.h>
#include "lvgl_inc.h"

// Экран - вкладка приложения «Часы» (clock_app.h); эти две функции вызывает только оно.
// right - надпись справа в шапке: таймер показывает в ней длительность и открывает по нажатию выбор времени.
void timer_tab_build(lv_obj_t *content, lv_obj_t *hub_scr, lv_obj_t *right);
void timer_tab_destroy(void);

typedef enum { TIMER_IDLE, TIMER_RUNNING, TIMER_PAUSED, TIMER_DONE } timer_state_t;

timer_state_t timer_state(void);
uint32_t      timer_remaining_ms(void);   // сколько осталось (в IDLE - заданная длительность, в DONE - 0)
uint32_t      timer_total_ms(void);       // заданная длительность
void          timer_pause(void);          // идёт -> пауза
void          timer_resume(void);         // пауза -> идёт; после "время вышло" - запустить заново
void          timer_stop(void);           // сбросить: таймер больше не активен
void          timer_set_change_cb(void (*cb)(void));   // вызывается при каждой смене состояния
