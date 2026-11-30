// time_http.h - синхронизация времени и часового пояса запросом к серверу по HTTP(S) (без телефона и приложения).
// Вызывать после ntp_esp_start().
#pragma once

void time_http_start(void);
