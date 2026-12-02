#include "memguard.h"
#include <stddef.h>
#include <string.h>

static struct { const char *name; memguard_hook_fn fn; bool shed, manual; } g_hooks[MEMGUARD_MAX_HOOKS];
static char     g_fg[24];                       // служба, в которой человек сейчас (пусто - никакой)
static unsigned g_nhooks;

static bool     g_active;
static bool     g_have_win, g_have_left;
static unsigned g_cnt;                          // отказов в текущем окне
static uint32_t g_win_start, g_last_fail, g_left_at;
static uint32_t g_calm = MEMGUARD_CALM_MS;

static bool busy(unsigned i) { return g_fg[0] && strcmp(g_fg, g_hooks[i].name) == 0; }

// Службу, в которой человек сейчас, не трогаем. Остальные отключены, если включён режим или их отключили вручную.
static void apply(unsigned i)
{
    bool want = !busy(i) && (g_active || g_hooks[i].manual);
    if (want == g_hooks[i].shed) return;
    g_hooks[i].shed = want;
    g_hooks[i].fn(want);
}

static void apply_all(void) { for (unsigned i = 0; i < g_nhooks; i++) apply(i); }

void memguard_register(const char *name, memguard_hook_fn fn)
{
    if (!fn || !name || g_nhooks >= MEMGUARD_MAX_HOOKS) return;
    g_hooks[g_nhooks].name = name;
    g_hooks[g_nhooks].fn = fn;
    g_nhooks++;
    apply(g_nhooks - 1);                        // служба зарегистрировалась уже во время нехватки: сразу приглушаем
}

void memguard_set_foreground(const char *name)
{
    if (name) { strncpy(g_fg, name, sizeof g_fg - 1); g_fg[sizeof g_fg - 1] = 0; } else g_fg[0] = 0;
    apply_all();
}

unsigned    memguard_hook_count(void)            { return g_nhooks; }
const char *memguard_hook_name(unsigned i)       { return i < g_nhooks ? g_hooks[i].name : ""; }
bool        memguard_hook_shed(unsigned i)       { return i < g_nhooks && g_hooks[i].shed; }
bool        memguard_hook_busy(unsigned i)       { return i < g_nhooks && busy(i); }
bool        memguard_hook_manual(unsigned i)     { return i < g_nhooks && g_hooks[i].manual; }
void        memguard_hook_set_manual(unsigned i, bool off) { if (i < g_nhooks) { g_hooks[i].manual = off; apply(i); } }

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
            apply_all();
            return MEMGUARD_ENTERED;
        }
        return MEMGUARD_NONE;
    }
    if (g_active && (uint32_t)(now_ms - g_last_fail) >= g_calm) {
        g_active = false;
        g_have_win = false; g_cnt = 0;
        g_have_left = true; g_left_at = now_ms;
        apply_all();
        return MEMGUARD_LEFT;
    }
    return MEMGUARD_NONE;
}

bool     memguard_active(void)   { return g_active; }
uint32_t memguard_calm_ms(void)  { return g_calm; }
