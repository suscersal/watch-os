// alarm_app.h - встроенное приложение "Будильник": до 8 будильников (время, дни недели, вкл/выкл),
// хранятся в <root>/alarms.json. Проверка идёт в фоне раз в секунду и при закрытом приложении:
// экран включается, мотор вибрирует, на весь экран окно "Стоп" / "Отложить 5 мин" (поверх блокировки).
#pragma once
#include <stdbool.h>
#include "lvgl_inc.h"

void alarm_init(const char *data_root);   // один раз при старте, после clock_init/lv_init: читает файл и запускает проверку
// Экран - вкладка приложения «Часы» (clock_app.h); эти две функции вызывает только оно.
void alarm_tab_build(lv_obj_t *content, lv_obj_t *hub_scr);
void alarm_tab_destroy(void);
bool alarm_any_active(void);               // есть включённый будильник или отложенный звонок (для значка в строке состояния)
