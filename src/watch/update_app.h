// update_app.h - системное приложение «Обновление»: проверяет последний релиз на GitHub и ставит прошивку по Wi-Fi.
// Логика - update.c; здесь только экран.
#pragma once
#include "lvgl_inc.h"

void update_open(lv_obj_t *launcher);
