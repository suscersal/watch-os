// wifi_lease.h - Wi-Fi по требованию: радио (и вся память под него) поднимается, когда оно нужно, и выключается после простоя.
// ESP32: реализация в esp32/main/wifi.c. ПК (симулятор): пустые заглушки.
#pragma once
#include <stdbool.h>

typedef enum {
    WIFI_HOLD_SYNC,      // открыт экран Sync: телефон подключается к часам
    WIFI_HOLD_PHONE,     // фоновый приём уведомлений / автоподключение по токену (учитывается только при WATCH_WIFI_KEEP_FOR_PHONE)
    WIFI_HOLD_SESSION,   // телефон сейчас подключён и передаёт данные
    WIFI_HOLD_WAKE,      // телефон разбудил часы по BLE: ждём его TCP-подключения (снимается по таймеру)
    WIFI_HOLD_COUNT
} wifi_hold_t;

#ifdef ESP_PLATFORM
void wifi_lease_hold(wifi_hold_t who, bool on);   // держать Wi-Fi включённым / отпустить (после отпускания - ещё окно простоя)
void wifi_lease_touch(void);                      // нужен сейчас (сетевой запрос, поиск сетей): поднять радио и продлить окно простоя
void wifi_lease_poke(void);                       // запрос идёт: продлить окно простоя, радио не поднимать (дёшево, можно из обработчиков)
void wifi_lease_wake(int seconds);                // «разбудить»: поднять Wi-Fi и держать seconds секунд (вызывается из ble_wake.c)
bool wifi_lease_wait_ip(int timeout_ms);          // дождаться IP-адреса после подъёма радио (блокирует вызывающего)
#else
static inline void wifi_lease_hold(wifi_hold_t who, bool on) { (void)who; (void)on; }
static inline void wifi_lease_touch(void) {}
static inline void wifi_lease_poke(void) {}
static inline void wifi_lease_wake(int seconds) { (void)seconds; }
static inline bool wifi_lease_wait_ip(int timeout_ms) { (void)timeout_ms; return true; }
#endif
