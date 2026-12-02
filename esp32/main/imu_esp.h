// imu_esp.h - акселерометр QMI8658: пробуждение экрана при подъёме руки.
#pragma once
#include <stdbool.h>

// После bsp_display_start_with_config() и power_init(). Запускает опрос датчика в отдельной задаче.
void imu_esp_start(void);
// Режим экономии памяти (watch/memguard.h): true - датчик выключен, подъём руки не будит экран.
void imu_esp_pause(bool pause);
