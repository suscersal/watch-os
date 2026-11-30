// Несколько сохранённых Wi-Fi сетей: пароль старой сети не теряется при подключении к новой.
// Сборка: cmake --build build --target settings_wifi_test && ./bin/watch_settings_wifi_test
#include "watch/settings.h"
#include "watch/fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>

bool plat_random(uint8_t *buf, size_t n) { for (size_t i = 0; i < n; i++) buf[i] = (uint8_t)(i * 7 + 1); return true; }

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static bool pass_is(const char *ssid, const char *want)
{
    char p[SETTINGS_PASS_MAX];
    return settings_wifi_find(ssid, p, sizeof p) && strcmp(p, want) == 0;
}

int main(void)
{
    system("rm -rf /tmp/wifi_test_dir && mkdir -p /tmp/wifi_test_dir");
    settings_init("/tmp/wifi_test_dir");
    CHECK(settings_wifi_count() == 0);

    settings_wifi_set("Home", "homepass1");
    settings_wifi_set("Cafe", "cafepass2");            // новая сеть не стирает прежнюю
    CHECK(settings_wifi_count() == 2);
    CHECK(pass_is("Home", "homepass1") && pass_is("Cafe", "cafepass2"));
    char s[SETTINGS_SSID_MAX];
    CHECK(settings_wifi_get(s, sizeof s, NULL, 0) && strcmp(s, "Cafe") == 0);   // самая свежая первая

    settings_wifi_set("Home", "homepass1");            // возврат в Home: он снова первый, пароль цел
    CHECK(settings_wifi_get(s, sizeof s, NULL, 0) && strcmp(s, "Home") == 0);
    CHECK(settings_wifi_count() == 2);
    settings_wifi_set("Home", "newpass99");            // смена пароля обновляет, а не дублирует
    CHECK(settings_wifi_count() == 2 && pass_is("Home", "newpass99"));

    settings_init("/tmp/wifi_test_dir");               // переживает перезапуск
    CHECK(settings_wifi_count() == 2 && pass_is("Home", "newpass99") && pass_is("Cafe", "cafepass2"));

    settings_wifi_remove("Home");                      // забыть одну сеть: вторая остаётся
    CHECK(settings_wifi_count() == 1 && !settings_wifi_find("Home", NULL, 0) && pass_is("Cafe", "cafepass2"));

    for (int i = 0; i < SETTINGS_WIFI_MAX + 3; i++) { char n[16]; snprintf(n, sizeof n, "Net%d", i); settings_wifi_set(n, "pw123456"); }
    CHECK(settings_wifi_count() == SETTINGS_WIFI_MAX);  // предел: самая давняя уходит
    CHECK(!settings_wifi_find("Cafe", NULL, 0) && settings_wifi_find("Net10", NULL, 0));
    settings_wifi_clear();
    CHECK(settings_wifi_count() == 0);

    // старый формат файла (одна сеть) читается
    FILE *f = fopen("/tmp/wifi_test_dir/settings.json", "w");
    fputs("{\"tz_auto\":true,\"wifi_ssid\":\"Old\",\"wifi_pass\":\"oldpass1\"}", f);
    fclose(f);
    settings_init("/tmp/wifi_test_dir");
    CHECK(settings_wifi_count() == 1 && pass_is("Old", "oldpass1"));

    printf(fails ? "FAILED: %d\n" : "settings wifi: all ok\n", fails);
    return fails != 0;
}
