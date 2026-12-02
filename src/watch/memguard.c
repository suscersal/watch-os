#include "memguard.h"
#include <stddef.h>

static struct { const char *name; memguard_hook_fn fn; } g_hooks[MEMGUARD_MAX_HOOKS];
static unsigned g_nhooks;

static bool     g_active;
static bool     g_have_win, g_have_left;
static unsigned g_cnt;                          // отказов в текущем окне
static uint32_t g_win_start, g_last_fail, g_left_at;
static uint32_t g_calm = MEMGUARD_CALM_MS;

void memguard_register(const char *name, memguard_hook_fn fn)
{
    if (!fn || g_nhooks >= MEMGUARD_MAX_HOOKS) return;
    g_hooks[g_nhooks].name = name;
    g_hooks[g_nhooks].fn = fn;
    g_nhooks++;
    if (g_active) fn(true);                     // служба зарегистрировалась уже во время нехватки: сразу приглушаем
}

static void run_hooks(bool shed)
{
    for (unsigned i = 0; i < g_nhooks; i++) g_hooks[i].fn(shed);
}

memguard_event_t memguard_tick(uint32_t now_ms, unsigned fails)
{
    if (fails) {
        g_last_fail = now_ms;                   // отказы во время режима продлевают ожидание
        if (!g_have_win || (uint32_t)(now_ms - g_win_start) > MEMGUARD_WINDOW_MS) {
            g_win_start = now_ms; g_cnt = 0; g_have_win = true;
        }
        g_cnt += fails;
        if (!g_active && g_cnt >= MEMGUARD_ENTER_FAILS) {
            // Вернулись быстро после прошлого выхода - значит, дело не в разовой просадке: ждём тишины дольше.
            if (g_have_left && (uint32_t)(now_ms - g_left_at) < MEMGUARD_RELAPSE_MS) {
                g_calm = g_calm * 2 > MEMGUARD_CALM_MAX_MS ? MEMGUARD_CALM_MAX_MS : g_calm * 2;
            } else {
                g_calm = MEMGUARD_CALM_MS;
            }
            g_active = true;
            run_hooks(true);
            return MEMGUARD_ENTERED;
        }
        return MEMGUARD_NONE;
    }
    if (g_active && (uint32_t)(now_ms - g_last_fail) >= g_calm) {
        g_active = false;
        g_have_win = false; g_cnt = 0;
        g_have_left = true; g_left_at = now_ms;
        run_hooks(false);
        return MEMGUARD_LEFT;
    }
    return MEMGUARD_NONE;
}

bool     memguard_active(void)   { return g_active; }
uint32_t memguard_calm_ms(void)  { return g_calm; }
