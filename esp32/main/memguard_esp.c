// memguard_esp.c - какие службы платы отключаются в режиме экономии памяти (ядро и условия: watch/memguard.c).
// Хуки вызываются из потока интерфейса под замком LVGL, поэтому только выставляют флаги и останавливают SNTP.
// Wi-Fi и связь с телефоном не отключаем: по ним выгружается журнал и приходят обновления.
#include "memguard_esp.h"
#include "imu_esp.h"
#include "ntp_esp.h"
#include "time_http.h"
#include "watch/memguard.h"
#include "watch/services.h"

static void time_stop(void)  { ntp_esp_pause(true);  time_http_pause(true); }
static void time_start(void) { ntp_esp_pause(false); time_http_pause(false); }
static void imu_stop(void)   { imu_esp_pause(true); }
static void imu_start(void)  { imu_esp_pause(false); }

void memguard_esp_start(void)
{
    // Службы платы видны в «Диспетчере» (taskman_app.c). SVC_ALWAYS: время и подъём руки работают при выключенном экране
    // (подъём руки его и будит), а отключаются только в режиме экономии памяти - как раньше делали отдельные хуки.
    services_register("Время (NTP)", time_stop, time_start, SVC_ALWAYS | SVC_SHED);
    services_register("Подъём руки", imu_stop, imu_start, SVC_ALWAYS | SVC_SHED);
    memguard_register("services", services_shed);      // реестр служб ядра (watch/services.h): датчики и всё, что помечено SVC_SHED
}
