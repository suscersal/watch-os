// ntp_esp.h - автоматическая сверка времени по SNTP (Wi-Fi). Вызывать после wifi_start() и clock_init().
#pragma once

void ntp_esp_start(void);

// true, если хотя бы один ответ SNTP уже поставил время с этого включения (HTTP-синхронизация тогда время не трогает).
#include <stdbool.h>
bool ntp_esp_synced(void);
