// memguard.h - режим экономии памяти. Если внутренней RAM не хватает несколько раз подряд (отказы выделения из memlog.c),
// неважные службы временно отключаются (хуки, которые они регистрируют), а когда отказы прекращаются на достаточно долгий срок -
// включаются обратно. Wi-Fi и связь с телефоном не трогаем: по ним выгружается журнал и приходят обновления.
// Ядро не зависит от платформы и не выделяет память. Вызывать из потока интерфейса (хуки тоже выполняются в нём).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define MEMGUARD_ENTER_FAILS   3u          // столько отказов...
#define MEMGUARD_WINDOW_MS     60000u      // ...за это время включают режим
#define MEMGUARD_CALM_MS       90000u      // без отказов столько - режим выключается
#define MEMGUARD_CALM_MAX_MS   600000u     // если отказы вернулись вскоре после выхода, срок ожидания удваивается до этого предела
#define MEMGUARD_RELAPSE_MS    300000u     // «вскоре» = в течение этого времени после выхода
#define MEMGUARD_MAX_HOOKS     8

// shed == true: отключить службу и освободить что можно; false: вернуть как было. Быстро, без выделений памяти и сетевых вызовов.
typedef void (*memguard_hook_fn)(bool shed);

void memguard_register(const char *name, memguard_hook_fn fn);

typedef enum { MEMGUARD_NONE = 0, MEMGUARD_ENTERED = 1, MEMGUARD_LEFT = -1 } memguard_event_t;

// Раз в ~500 мс. now_ms - время (с переполнением всё в порядке), fails - сколько отказов выделения пришло с прошлого вызова.
memguard_event_t memguard_tick(uint32_t now_ms, unsigned fails);

// Где человек сейчас: id приложения, открытого из лаунчера (его зовёт сам лаунчер, приложениям вызывать не нужно).
// Служба, зарегистрированная под этим же именем, в режиме экономии НЕ отключается (и сразу включается обратно, если уже была отключена).
// Лаунчер на экране (name == NULL) - все службы снова подчиняются режиму. Только из потока интерфейса.
void memguard_set_foreground(const char *name);

// Список служб для диспетчера задач (порядок регистрации).
unsigned    memguard_hook_count(void);
const char *memguard_hook_name(unsigned i);
bool        memguard_hook_shed(unsigned i);                 // сейчас отключена (режимом или вручную)
bool        memguard_hook_busy(unsigned i);                 // человек сейчас в ней (не отключается)
void        memguard_hook_set_manual(unsigned i, bool off); // отключить/включить вручную (из диспетчера); открытая службу не отключает
bool        memguard_hook_manual(unsigned i);

bool     memguard_active(void);
uint32_t memguard_calm_ms(void);   // сколько тишины сейчас нужно для выхода (для тестов и отладки)
