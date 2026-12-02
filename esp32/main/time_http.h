// time_http.h - синхронизация времени и часового пояса запросом к серверу по HTTP(S) (без телефона и приложения).
// Вызывать после ntp_esp_start().
#pragma once
#include <stdbool.h>

void time_http_start(void);
void time_http_pause(bool pause);   // режим экономии памяти (watch/memguard.h): запросы времени по HTTPS не делаются
