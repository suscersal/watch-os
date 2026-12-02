// time_http.c - время и пояс от сервера по HTTP(S). Как только есть IP, фоновая задача спрашивает сервер (по умолчанию
// worldtimeapi.org/api/ip: UTC и пояс по IP с учётом летнего времени). Зачем при уже имеющемся SNTP:
//  - SNTP знает только UTC, а пояс в режиме "auto" раньше приходил лишь от телефона;
//  - UDP 123 часто закрыт (сети с порталом, мобильная раздача), а HTTPS проходит.
// Время ставим, только если SNTP не ответил (ntp_esp_synced); пояс обновляем всегда, если в Settings стоит "auto".
// Запрос идёт из своей задачи: net_get блокирует, а замок LVGL держать на время запроса нельзя.
#include "time_http.h"
#include "sdkconfig.h"

#ifdef CONFIG_WATCH_TIME_HTTP
#include <stdint.h>
#include <stdio.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "bsp/esp-bsp.h"
#include "wifi.h"
#include "ntp_esp.h"
#include "watch/clock.h"
#include "watch/net.h"
#include "watch/settings.h"
#include "watch/timesync_parse.h"

static const char *TAG = "time_http";

static TaskHandle_t s_task;
static volatile bool s_paused;

static void on_got_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base; (void)id; (void)data;
    if (s_task) xTaskNotifyGive(s_task);     // новый IP: пояс мог измениться (другая сеть)
}

// true - ответ получен и разобран
static bool sync_once(void)
{
    char err[96] = "";
    int64_t t0 = esp_timer_get_time();
    char *body = net_get(CONFIG_WATCH_TIME_HTTP_URL, 2048, err, sizeof err);
    int64_t rtt_us = esp_timer_get_time() - t0;
    if (!body) { ESP_LOGW(TAG, "request failed: %s", err); return false; }

    int64_t unix_s = 0;
    int tz = 0;
    bool ok = timesync_parse(body, &unix_s, &tz);
    free(body);
    if (!ok) { ESP_LOGW(TAG, "bad reply (captive portal?)"); return false; }

    // Ответ сформирован примерно на полпути запроса: прибавляем половину задержки (точность ~1 с, для часов достаточно).
    int64_t now_s = unix_s + (rtt_us / 2 + 500000) / 1000000;

    if (!bsp_display_lock(15000)) return false;              // clock.c и settings живут под замком LVGL
    if (settings_tz_auto() && tz != clock_tz_min()) {
        clock_set_tz(true, tz);
        ESP_LOGI(TAG, "timezone set: %+d min", tz);
    }
    if (!ntp_esp_synced()) {
        int64_t cur = 0;
        long long d = clock_utc(&cur) ? (long long)(cur - now_s) : 1000000LL;
        if (d < 0) d = -d;
        if (d >= 2) {                                        // поправку меньше 2 с не применяем (как и для SNTP)
            clock_set_utc(now_s);
            ESP_LOGI(TAG, "time set from HTTP: %lld (was off by %lld s)", (long long)now_s, d);
        }
    }
    bsp_display_unlock();
    return true;
}

static void time_http_task(void *arg)
{
    (void)arg;
    uint32_t retry_s = 60;
    for (;;) {
        if (s_paused) {                                      // мало памяти: TLS-рукопожатие не затеваем
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(30000));
            continue;
        }
        if (!wifi_is_connected()) {                          // ждём IP; оповещение придёт из on_got_ip
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(30000));
            continue;
        }
        vTaskDelay(pdMS_TO_TICKS(8000));                     // даём SNTP шанс ответить первым: тогда время придёт от него
        if (sync_once()) {
            retry_s = 60;
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS((uint32_t)CONFIG_WATCH_TIME_HTTP_INTERVAL_MIN * 60u * 1000u));
        } else {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(retry_s * 1000u));
            if (retry_s < 300) retry_s *= 2;                 // 1, 2, 4, 5 минут
            if (retry_s > 300) retry_s = 300;
        }
    }
}

void time_http_pause(bool pause)
{
    s_paused = pause;
    if (!pause && s_task) xTaskNotifyGive(s_task);          // сразу проверить время после выхода из режима
}

void time_http_start(void)
{
    if (s_task) return;
    // Стек с запасом: внутри TLS-рукопожатие (esp_http_client) и cJSON. Стек в PSRAM: во внутренней RAM после старта
    // Wi-Fi не остаётся свободных 8 КБ подряд (ALLOC FAIL в журнале). Файлы из этой задачи не пишутся.
    if (xTaskCreateWithCaps(time_http_task, "time_http", 8192, NULL, 3, &s_task, MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGW(TAG, "task create failed");
        s_task = NULL;
        return;
    }
    if (esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_got_ip, NULL) != ESP_OK) {
        ESP_LOGW(TAG, "event register failed");
    }
}
#else
void time_http_pause(bool pause) { (void)pause; }
void time_http_start(void) {}
#endif
