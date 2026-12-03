// taskman_app.h - системное приложение «Диспетчер»: потоки с загрузкой ЦП, графики ЦП и памяти, службы (запуск и остановка вручную).
#pragma once
#include "lvgl_inc.h"

void taskman_open(lv_obj_t *launcher);
