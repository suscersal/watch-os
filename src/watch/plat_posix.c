#include "plat.h"
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <time.h>

bool plat_random(void *buf, size_t n)
{
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f) return false;
    size_t rd = fread(buf, 1, n, f);
    fclose(f);
    return rd == n;
}

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <string.h>

bool plat_local_ip(char *buf, size_t n)
{
    struct ifaddrs *ifa = NULL, *p;
    if (getifaddrs(&ifa) != 0) return false;
    bool found = false;
    for (p = ifa; p; p = p->ifa_next) {
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET || (p->ifa_flags & IFF_LOOPBACK) || !(p->ifa_flags & IFF_UP)) continue;
        struct in_addr a = ((struct sockaddr_in *)p->ifa_addr)->sin_addr;
        if (inet_ntop(AF_INET, &a, buf, (socklen_t)n)) { found = true; break; }
    }
    freeifaddrs(ifa);
    return found;
}

bool plat_rtc_read(int64_t *epoch_utc)
{
    const char *off = getenv("WATCH_RTC");           // WATCH_RTC=off: имитация RTC без питания (проверка сохранённого времени)
    if (off && strcmp(off, "off") == 0) return false;
    time_t t = time(NULL);
    if (t < 1500000000) return false;
    *epoch_utc = (int64_t)t;
    return true;
}

void plat_rtc_write(int64_t epoch_utc) { (void)epoch_utc; }   // системное время на ПК не трогаем

void plat_haptic(const uint16_t *pattern_ms, int n)
{
    if (!pattern_ms || n <= 0) return;
    printf("[haptic]");
    for (int i = 0; i < n && i < 16; i++) printf(" %s %ums", i % 2 == 0 ? "on" : "off", (unsigned)pattern_ms[i]);
    printf("\n");
    fflush(stdout);
}

bool plat_battery(int *pct, bool *charging)
{
    const char *e = getenv("WATCH_BATTERY");
    if (!e) e = "87";                                   // по умолчанию в симуляторе показываем заряд, чтобы проверять интерфейс
    if (!*e || strcmp(e, "off") == 0) return false;     // WATCH_BATTERY=off - как устройство без батареи
    int v = atoi(e);
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    *pct = v;
    *charging = strchr(e, '+') != NULL;
    return true;
}

void plat_power_off(void) { printf("[plat] power off (симулятор: питание не отключается)\n"); }

bool plat_battery_info(plat_batt_info_t *o)
{
    int pct; bool chg;
    if (!plat_battery(&pct, &chg)) return false;
    o->pct = pct;
    o->charging = chg && pct < 100;
    o->vbus = chg;
    o->full = chg && pct >= 100;
    const char *mv = getenv("WATCH_BATTERY_MV"), *tc = getenv("WATCH_BATTERY_TEMP");
    o->mv = (mv && *mv) ? atoi(mv) : 3300 + pct * 9;                     // 0% ~ 3.3 В, 100% ~ 4.2 В
    o->temp_c10 = (tc && *tc) ? (int)(atof(tc) * 10) : (chg ? 330 : 280);
    return true;
}

const char *plat_sd_root(void)
{
    const char *e = getenv("WATCH_SD");
    if (!e || !*e) return "data/sd";
    if (strcmp(e, "off") == 0 || strcmp(e, "0") == 0) return NULL;
    return e;
}

bool plat_sd_present(void) { return plat_sd_root() != NULL; }
void plat_sd_shutdown(void) {}
bool plat_sd_format_start(void) { return false; }   // на ПК карту не форматируем
int  plat_sd_format_state(void) { return 0; }
const char *plat_sd_format_error(void) { return ""; }
const char *plat_sd_mount_error(void) { return ""; }

#include <sys/statvfs.h>

#ifndef WATCH_VERSION
#define WATCH_VERSION "dev"
#endif

void plat_sysinfo(plat_sysinfo_t *o)
{
    memset(o, 0, sizeof *o);
    snprintf(o->version, sizeof o->version, "%s", WATCH_VERSION);
    snprintf(o->built, sizeof o->built, "%s %s", __DATE__, __TIME__);
    o->platform = "ПК (симулятор)";
    struct statvfs sv;
    if (statvfs(".", &sv) == 0) {
        o->store_total = (size_t)sv.f_blocks * sv.f_frsize;
        o->store_free  = (size_t)sv.f_bavail * sv.f_frsize;
    }
}

void plat_heap_stats(plat_heap_t *o)
{
    memset(o, 0, sizeof *o);
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) o->uptime_s = (uint32_t)ts.tv_sec;
    // WATCH_SIM_HEAP=1: условная память «как на часах» (для проверки интерфейса «Диспетчера»; журнал памяти тогда тоже пишется)
    const char *e = getenv("WATCH_SIM_HEAP");
    if (e && *e && *e != '0') {
        double t = (double)o->uptime_s;
        o->int_free = (size_t)(44000 + 9000 * sin(t * 0.21));
        o->int_largest = o->int_free / 3 + (size_t)(2000 * sin(t * 0.5));
        o->int_min = 21000;
        o->psram_free = 4700u * 1024u;
    }
}

int plat_tasks(plat_task_t *o, int max, int *cpu_total)
{
    static const struct { const char *n; char st; uint8_t prio; int8_t core; uint32_t stk; double base, amp, f; } T[] = {
        { "lvgl",     'R', 5, 1, 2300, 9, 6, 0.9 },  { "wifi",   'B', 23, 0, 1900, 3, 2, 0.4 },
        { "sync_rx",  'B', 5, -1, 3100, 1, 1, 0.3 }, { "imu",    'B', 3, -1, 1400, 1, 0.5, 1.7 },
        { "sd_watch", 'B', 2, -1, 3600, 0, 0, 0 },   { "ntp",    'B', 2, -1, 2200, 0, 0, 0 },
        { "IDLE0",    'r', 0, 0, 540, 0, 0, 0 },     { "IDLE1",  'R', 0, 1, 560, 0, 0, 0 },
    };
    enum { N = (int)(sizeof T / sizeof T[0]) };
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    double t = (double)ts.tv_sec + ts.tv_nsec / 1e9, busy = 0;
    double pct[N];
    for (int i = 0; i < N - 2; i++) { pct[i] = T[i].base + T[i].amp * sin(t * T[i].f); if (pct[i] < 0) pct[i] = 0; busy += pct[i]; }
    pct[N - 2] = (100.0 - busy) / 2;                      // простой делится поровну между ядрами
    pct[N - 1] = (100.0 - busy) / 2;
    int n = N < max ? N : max;
    for (int i = 0; i < n; i++) {
        memset(&o[i], 0, sizeof o[i]);
        snprintf(o[i].name, sizeof o[i].name, "%s", T[i].n);
        o[i].state = T[i].st;
        o[i].prio = T[i].prio;
        o[i].core = T[i].core;
        o[i].stack_min_free = T[i].stk;
        o[i].cpu_pct = (int8_t)(pct[i] + 0.5);
    }
    if (cpu_total) *cpu_total = (int)(busy + 0.5);
    return n;
}

bool plat_sd_image(bool on, char *url, size_t url_n, char *err, size_t err_n)
{
    (void)on; (void)url; (void)url_n;
    snprintf(err, err_n, "Only on the watch");
    return false;
}
