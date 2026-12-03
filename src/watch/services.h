// services.h - реестр фоновых служб: одно место, где решается, что работает при выключенном экране и в режиме
// экономии памяти (memguard). Служба даёт две функции: stop (освободить, выключить, приостановить) и start (вернуть).
// Ядро не зависит от платформы и не выделяет память. Вызывать из потока интерфейса; stop/start должны быть быстрыми:
// без сетевых вызовов и без выделений памяти.
//
// Служба активна, если не выполнено ни одно из условий остановки:
//   - её остановил пользователь вручную («Диспетчер», services_set_user_stopped);
//   - экран выключен (в том числе AOD), а у службы нет SVC_ALWAYS;
//   - включён режим экономии памяти, а у службы есть SVC_SHED.
// stop зовётся при переходе «активна -> нет», start при обратном; повторные вызовы подряд не делаются.
#pragma once
#include <stdbool.h>

#define SERVICES_MAX 16

#define SVC_ALWAYS 1u   // работает и при выключенном экране (будильник, звук, связь)
#define SVC_SHED   2u   // отключается в режиме экономии памяти

typedef void (*service_fn)(void);

// false - таблица полна или stop/start равны NULL. Служба регистрируется активной; если экран уже выключен или идёт
// режим экономии памяти, но служба под него подпадает, stop зовётся сразу.
bool services_register(const char *name, service_fn stop, service_fn start, unsigned flags);

void services_screen_off(bool off);      // из power.c при входе в выключенный экран/AOD и выходе из него
void services_shed(bool shed);           // хук memguard (подходит под memguard_hook_fn)

// Ручная остановка/запуск из «Диспетчера». Ручная остановка сильнее остальных условий: служба не просыпается сама,
// пока её не запустят (в том числе при включении экрана). Не сохраняется между перезагрузками.
void        services_set_user_stopped(unsigned i, bool stopped);
bool        services_user_stopped(unsigned i);
unsigned    services_flags(unsigned i);
bool        services_shed_is_on(void);

unsigned    services_count(void);
const char *services_name(unsigned i);
bool        services_is_active(unsigned i);
bool        services_screen_is_off(void);
