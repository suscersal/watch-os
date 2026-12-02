// memguard_test.c - режим экономии памяти (memguard.c): вход после нескольких отказов, выход после тишины,
// удвоение ожидания при быстром возвращении, хуки. Запуск: cmake --build build --target memguard_test
#include "watch/memguard.h"
#include <stdio.h>

static int fails, hook_on, hook_off, late_state;
static void hook(bool shed) { if (shed) hook_on++; else hook_off++; }
static void late_hook(bool shed) { late_state = shed ? 1 : 0; }
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s\n", msg); fails++; } else printf("ok:   %s\n", msg); } while (0)

int main(void)
{
    memguard_register("a", hook);
    uint32_t t = 1000;

    CHECK(memguard_tick(t, 0) == MEMGUARD_NONE && !memguard_active(), "без отказов режим выключен");
    CHECK(memguard_tick(t += 500, 1) == MEMGUARD_NONE, "один отказ - ещё нет");
    CHECK(memguard_tick(t += 500, 1) == MEMGUARD_NONE && !memguard_active(), "два отказа - ещё нет");
    CHECK(memguard_tick(t += 500, 1) == MEMGUARD_ENTERED && memguard_active() && hook_on == 1, "третий отказ включает режим и зовёт хук");
    memguard_register("late", late_hook);
    CHECK(late_state == 1, "служба, зарегистрированная во время режима, сразу приглушается");

    CHECK(memguard_tick(t += 30000, 0) == MEMGUARD_NONE && memguard_active(), "30 с тишины - режим держится");
    CHECK(memguard_tick(t += 500, 1) == MEMGUARD_NONE && memguard_active(), "новый отказ внутри режима режим не выключает");
    CHECK(memguard_tick(t += MEMGUARD_CALM_MS - 500, 0) == MEMGUARD_NONE && memguard_active(), "отказ продлил ожидание");
    CHECK(memguard_tick(t += 1000, 0) == MEMGUARD_LEFT && !memguard_active() && hook_off == 1 && late_state == 0, "после тишины режим выключается, хуки вызваны");

    // Отказы вернулись вскоре после выхода: ждать нужно дольше
    memguard_tick(t += 1000, 2);
    CHECK(memguard_tick(t += 500, 1) == MEMGUARD_ENTERED, "возврат отказов включает режим снова");
    CHECK(memguard_calm_ms() == 2 * MEMGUARD_CALM_MS, "ожидание удвоилось");
    CHECK(memguard_tick(t += MEMGUARD_CALM_MS, 0) == MEMGUARD_NONE && memguard_active(), "прежнего срока уже мало");
    CHECK(memguard_tick(t += MEMGUARD_CALM_MS, 0) == MEMGUARD_LEFT, "удвоенный срок прошёл - выход");

    // Редкие разовые отказы режим не включают
    t += 10 * MEMGUARD_RELAPSE_MS;
    for (int i = 0; i < 5; i++) CHECK(memguard_tick(t += MEMGUARD_WINDOW_MS + 1000, 1) == MEMGUARD_NONE, "редкий отказ не считается");
    CHECK(!memguard_active(), "режим остался выключенным");

    // Давний выход: ожидание снова стандартное
    memguard_tick(t += 1000, 3);
    CHECK(memguard_active() && memguard_calm_ms() == MEMGUARD_CALM_MS, "после долгого спокойствия ожидание вернулось к обычному");

    // Переполнение счётчика времени
    t = 0xFFFFFF00u;
    memguard_tick(t += 100000u, 0);
    printf(fails ? "\nПРОВАЛЕНО: %d\n" : "\nВсе проверки пройдены\n", fails);
    return fails ? 1 : 0;
}
