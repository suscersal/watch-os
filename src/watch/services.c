#include "services.h"
#include <stddef.h>

static struct {
    const char *name;
    service_fn  stop, start;
    unsigned    flags;
    bool        active;
    bool        user_stopped;
} g_svc[SERVICES_MAX];
static unsigned g_n;
static bool     g_screen_off, g_shed;

static bool want_active(unsigned i)
{
    if (g_svc[i].user_stopped) return false;
    if (g_screen_off && !(g_svc[i].flags & SVC_ALWAYS)) return false;
    if (g_shed && (g_svc[i].flags & SVC_SHED)) return false;
    return true;
}

static void apply(unsigned i)
{
    bool w = want_active(i);
    if (w == g_svc[i].active) return;
    g_svc[i].active = w;
    if (w) g_svc[i].start(); else g_svc[i].stop();
}

bool services_register(const char *name, service_fn stop, service_fn start, unsigned flags)
{
    if (!stop || !start || g_n >= SERVICES_MAX) return false;
    unsigned i = g_n++;
    g_svc[i].name = name;
    g_svc[i].stop = stop;
    g_svc[i].start = start;
    g_svc[i].flags = flags;
    g_svc[i].active = true;
    apply(i);
    return true;
}

void services_screen_off(bool off)
{
    if (off == g_screen_off) return;
    g_screen_off = off;
    for (unsigned i = 0; i < g_n; i++) apply(i);
}

void services_shed(bool shed)
{
    if (shed == g_shed) return;
    g_shed = shed;
    for (unsigned i = 0; i < g_n; i++) apply(i);
}

void services_set_user_stopped(unsigned i, bool stopped)
{
    if (i >= g_n || g_svc[i].user_stopped == stopped) return;
    g_svc[i].user_stopped = stopped;
    apply(i);
}

bool     services_user_stopped(unsigned i) { return i < g_n && g_svc[i].user_stopped; }
unsigned services_flags(unsigned i)        { return i < g_n ? g_svc[i].flags : 0; }
bool     services_shed_is_on(void)         { return g_shed; }

unsigned    services_count(void)          { return g_n; }
const char *services_name(unsigned i)     { return i < g_n ? g_svc[i].name : NULL; }
bool        services_is_active(unsigned i){ return i < g_n && g_svc[i].active; }
bool        services_screen_is_off(void)  { return g_screen_off; }
