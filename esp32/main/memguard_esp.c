// memguard_esp.c - какие службы платы отключаются в режиме экономии памяти (ядро и условия: watch/memguard.c).
// Хуки вызываются из потока интерфейса под замком LVGL, поэтому только выставляют флаги и останавливают SNTP.
// Wi-Fi и связь с телефоном не отключаем: по ним выгружается журнал и приходят обновления.
#include "memguard_esp.h"
#include "imu_esp.h"
#include "ntp_esp.h"
#include "time_http.h"
#include "watch/memguard.h"

static void hook_time(bool shed) { ntp_esp_pause(shed); time_http_pause(shed); }
static void hook_imu(bool shed)  { imu_esp_pause(shed); }

void memguard_esp_start(void)
{
    memguard_register("time", hook_time);
    memguard_register("imu", hook_imu);
}
