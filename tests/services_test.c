// services_test.c - реестр служб (services.c) и системный API датчиков (sensors.c) с заглушкой датчика.
// Запуск: cmake --build build --target services_test
#include "watch/services.h"
#include "watch/sensors.h"
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s\n", msg); fails++; } else printf("ok:   %s\n", msg); } while (0)

// ---- заглушка датчика: считаем, что включено железо ----
static bool hw_acc, hw_gyro;
static int  acc_calls, gyro_calls, reads;
void imu_acc_enable(bool on)  { hw_acc = on;  acc_calls++; }
void imu_gyro_enable(bool on) { hw_gyro = on; gyro_calls++; }
bool imu_read(imu_sample_t *o) { memset(o, 0, sizeof *o); o->az = 1.0f; reads++; return true; }
bool imu_is_simulated(void) { return false; }

static int a_stop, a_start, b_stop, b_start, c_stop, c_start;
static void a_st(void) { a_stop++; }
static void a_go(void) { a_start++; }
static void b_st(void) { b_stop++; }
static void b_go(void) { b_start++; }
static void c_st(void) { c_stop++; }
static void c_go(void) { c_start++; }

int main(void)
{
    // ---- services ----
    CHECK(!services_register("x", NULL, a_go, 0), "без stop регистрация отклоняется");
    CHECK(services_register("a", a_st, a_go, 0), "служба a (останавливается с экраном)");
    CHECK(services_register("b", b_st, b_go, SVC_ALWAYS), "служба b (всегда работает)");
    services_screen_off(true);
    CHECK(a_stop == 1 && b_stop == 0, "экран выключен: a остановлена, b работает");
    services_screen_off(true);
    CHECK(a_stop == 1, "повторное выключение не зовёт stop второй раз");
    services_screen_off(false);
    CHECK(a_start == 1 && b_start == 0, "экран включён: a запущена, b не трогали");
    services_shed(true);
    CHECK(a_stop == 1 && b_stop == 0, "экономия памяти не касается служб без SVC_SHED");

        services_register("c", c_st, c_go, SVC_SHED | SVC_ALWAYS);
    CHECK(c_stop == 1, "служба зарегистрирована во время экономии: сразу остановлена");
    services_shed(false);
    CHECK(c_start == 1, "конец экономии: c запущена");
    services_screen_off(true);
    services_shed(true);
    CHECK(c_stop == 2, "SVC_ALWAYS не спасает от экономии памяти");
    services_shed(false);
    services_screen_off(false);
    CHECK(services_count() == 3 && services_is_active(0) && services_is_active(2), "после всего службы снова активны");

    // ручная остановка из «Диспетчера»
    int st0 = a_stop, go0 = a_start;
    services_set_user_stopped(0, true);
    CHECK(a_stop == st0 + 1 && !services_is_active(0) && services_user_stopped(0), "ручная остановка зовёт stop");
    services_screen_off(true);
    services_screen_off(false);
    CHECK(a_start == go0 && !services_is_active(0), "выключение и включение экрана не будят вручную остановленную службу");
    services_set_user_stopped(0, true);
    CHECK(a_stop == st0 + 1, "повторная ручная остановка не зовёт stop");
    services_set_user_stopped(0, false);
    CHECK(a_start == go0 + 1 && services_is_active(0), "ручной запуск возвращает службу");
    services_set_user_stopped(99, true);
    CHECK(!services_user_stopped(99) && services_flags(1) == SVC_ALWAYS, "индекс вне таблицы безвреден; флаги читаются");

    // ---- sensors ----
    CHECK(sensors_sub_count() == 0 && !hw_acc && !hw_gyro, "без подписчиков датчики выключены");
    sensor_sub_t t = sensors_subscribe("tilt", SENSOR_ACC);
    CHECK(t && hw_acc && !hw_gyro, "подписка на акселерометр включает только его");
    sensor_sub_t g = sensors_subscribe("gyro", SENSOR_ACC | SENSOR_GYRO);
    CHECK(g && hw_acc && hw_gyro, "подписка на гироскоп включает гироскоп");
    CHECK(acc_calls == 1, "акселерометр второй раз не включали");
    imu_sample_t s;
    CHECK(sensors_read(t, &s) && s.az == 1.0f, "чтение по подписке");
    CHECK(!sensors_read(0, &s) && !sensors_read(999, &s), "чтение без подписки - false");
    CHECK(!sensors_subscribe("none", 0), "пустой набор датчиков отклоняется");

    sensors_unsubscribe(g);
    CHECK(hw_acc && !hw_gyro, "отписка гироскопа выключает его, акселерометр держит tilt");
    sensors_unsubscribe(g);
    CHECK(hw_acc && !hw_gyro && sensors_sub_count() == 1, "повторная отписка безвредна");

    int r0 = reads;
    services_screen_off(true);
    CHECK(sensors_suspended() && !hw_acc, "экран выключен: акселерометр погашен");
    CHECK(!sensors_read(t, &s) && reads == r0, "при выключенном экране чтение даёт false и не трогает датчик");
    services_screen_off(false);
    CHECK(!sensors_suspended() && hw_acc && sensors_read(t, &s), "экран включён: датчик вернулся");

    sensor_sub_t k = sensors_subscribe("keep", SENSOR_ACC | SENSOR_KEEP);
    services_screen_off(true);
    CHECK(hw_acc && sensors_read(k, &s) && !sensors_read(t, &s), "SENSOR_KEEP работает при выключенном экране, остальные нет");
    sensors_unsubscribe(k);
    CHECK(!hw_acc, "после отписки KEEP при выключенном экране датчик гаснет");
    services_screen_off(false);
    CHECK(hw_acc, "экран включён: tilt снова получает датчик");

    services_shed(true);
    CHECK(!hw_acc && !sensors_read(t, &s), "экономия памяти гасит датчик");
    services_shed(false);
    CHECK(hw_acc && sensors_read(t, &s), "конец экономии возвращает датчик");

    sensor_sub_t many[SENSORS_MAX_SUBS + 2];
    int got = 0;
    for (int i = 0; i < SENSORS_MAX_SUBS + 2; i++) { many[i] = sensors_subscribe("many", SENSOR_ACC); if (many[i]) got++; }
    CHECK(got == SENSORS_MAX_SUBS - 1, "таблица подписок ограничена");
    for (int i = 0; i < SENSORS_MAX_SUBS + 2; i++) sensors_unsubscribe(many[i]);
    CHECK(sensors_sub_count() == 1 && !strcmp(sensors_owner(0), "tilt"), "owner виден для отладки");
    sensors_unsubscribe(t);
    CHECK(!hw_acc && sensors_sub_count() == 0, "без подписчиков всё выключено");

    printf(fails ? "FAILED: %d\n" : "ALL OK\n", fails);
    return fails ? 1 : 0;
}
