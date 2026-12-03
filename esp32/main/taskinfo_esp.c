// taskinfo_esp.c - plat_tasks() для ESP32: задачи FreeRTOS, остаток стека и доля ЦП (экран «Диспетчер», taskman_app.c).
// Нужны CONFIG_FREERTOS_USE_TRACE_FACILITY (список задач) и CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS (загрузка ЦП).
// Без первого опции возвращается 0 задач, без второй cpu_pct = -1.
// Таблица TaskStatus_t - в PSRAM и живёт только на время вызова, чтобы не занимать внутреннюю RAM.
#include "watch/plat.h"
#include <string.h>
#include "sdkconfig.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if CONFIG_FREERTOS_USE_TRACE_FACILITY

#ifdef configRUN_TIME_COUNTER_TYPE
typedef configRUN_TIME_COUNTER_TYPE rt_t;
#else
typedef uint32_t rt_t;
#endif

#define PREV_MAX 48                     // столько задач запоминаем с прошлого вызова для расчёта разности счётчиков

static struct { UBaseType_t num; rt_t cnt; } s_prev[PREV_MAX];
static int  s_prev_n;
static rt_t s_prev_total;

static char state_char(eTaskState s)
{
    switch (s) {
    case eRunning:   return 'R';
    case eReady:     return 'r';
    case eBlocked:   return 'B';
    case eSuspended: return 'S';
    case eDeleted:   return 'D';
    default:         return '?';
    }
}

int plat_tasks(plat_task_t *out, int max, int *cpu_total)
{
    if (cpu_total) *cpu_total = -1;
    UBaseType_t cap = uxTaskGetNumberOfTasks() + 4;                      // задачи могут появиться между двумя вызовами
    TaskStatus_t *st = heap_caps_malloc(cap * sizeof *st, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!st) return 0;

    rt_t total = 0;
    UBaseType_t got = uxTaskGetSystemState(st, cap, &total);

#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
    rt_t dtotal = (rt_t)(total - s_prev_total);                          // беззнаковая разность переживает переполнение счётчика
    bool have_prev = s_prev_n > 0 && dtotal > 0;
#else
    bool have_prev = false;
#endif
    int n = 0, idle_pct = 0, idle_known = 0;
    for (UBaseType_t i = 0; i < got && n < max; i++) {
        plat_task_t *o = &out[n++];
        memset(o, 0, sizeof *o);
        strncpy(o->name, st[i].pcTaskName, sizeof o->name - 1);
        o->state = state_char(st[i].eCurrentState);
        o->prio = (uint8_t)st[i].uxCurrentPriority;
        o->stack_min_free = (uint32_t)st[i].usStackHighWaterMark;       // в ESP-IDF - байты
#if configNUM_CORES > 1 && configTASKLIST_INCLUDE_COREID
        o->core = st[i].xCoreID == tskNO_AFFINITY ? -1 : (int8_t)st[i].xCoreID;
#else
        o->core = -1;
#endif
        o->cpu_pct = -1;
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
        if (have_prev) {
            for (int k = 0; k < s_prev_n; k++) {
                if (s_prev[k].num != st[i].xTaskNumber) continue;
                uint64_t d = (rt_t)(st[i].ulRunTimeCounter - s_prev[k].cnt);
                uint64_t p = d * 100u / ((uint64_t)dtotal * configNUM_CORES);   // счётчик общий, а время идёт на каждом ядре
                o->cpu_pct = (int8_t)(p > 100 ? 100 : p);
                if (strncmp(o->name, "IDLE", 4) == 0) { idle_pct += o->cpu_pct; idle_known = 1; }
                break;
            }
        }
#endif
    }
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
    s_prev_n = 0;
    for (UBaseType_t i = 0; i < got && s_prev_n < PREV_MAX; i++) {
        s_prev[s_prev_n].num = st[i].xTaskNumber;
        s_prev[s_prev_n].cnt = st[i].ulRunTimeCounter;
        s_prev_n++;
    }
    s_prev_total = total;
    if (cpu_total && have_prev && idle_known) *cpu_total = idle_pct > 100 ? 0 : 100 - idle_pct;
#else
    (void)idle_pct; (void)idle_known; (void)total;
#endif
    heap_caps_free(st);
    return n;
}

#else

int plat_tasks(plat_task_t *out, int max, int *cpu_total)
{
    (void)out; (void)max;
    if (cpu_total) *cpu_total = -1;
    return 0;
}

#endif
