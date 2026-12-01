#include "memlog.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "clock.h"
#include "fs.h"
#include "plat.h"

static char g_path[96] = "data/memlog.txt";

// Отказы копятся без блокировок: счётчик и «первый/последний» отказ. Гонка между потоками допустима: это диагностика,
// худший случай - перепутанная пара полей в одной строке журнала.
static volatile uint32_t g_cnt, g_hard;
static size_t   g_first_size, g_last_size;
static uint32_t g_first_caps, g_last_caps;
static const char *g_first_fn, *g_last_fn;

static char   g_app[32];
static size_t g_app_free;          // внутренняя RAM до открытия приложения
static bool   g_low;               // уже записали LOW для текущей просадки

void memlog_init(const char *data_root)
{
    snprintf(g_path, sizeof g_path, "%s/memlog.txt", data_root);
    memlog_note("boot");
}

static void stamp(char *out, size_t n, const plat_heap_t *h)
{
    struct tm tm;
    if (clock_is_set() && clock_local(&tm))
        snprintf(out, n, "%02d-%02d %02d:%02d:%02d up%us", tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, (unsigned)h->uptime_s);
    else
        snprintf(out, n, "up%us", (unsigned)h->uptime_s);
}

// Не даём файлу расти: после превышения оставляем последнюю половину, начиная с целой строки.
static void trim_if_needed(void)
{
    long sz = fs_file_size(g_path);
    if (sz < 0 || sz <= MEMLOG_MAX_BYTES) return;
    size_t len = 0;
    char *all = fs_read_file_n(g_path, 4 * MEMLOG_MAX_BYTES, &len);
    if (!all) { fs_remove(g_path); return; }
    size_t from = len > MEMLOG_MAX_BYTES / 2 ? len - MEMLOG_MAX_BYTES / 2 : 0;
    while (from < len && all[from] != '\n') from++;
    if (from < len) from++;
    fs_write_file(g_path, all + from, len - from);
    free(all);
}

static void put_line(const char *body, const plat_heap_t *h)
{
    char ts[40], line[320];
    stamp(ts, sizeof ts, h);
    int n = snprintf(line, sizeof line, "[%s] %s | int free %u largest %u min %u psram %u\n", ts, body,
                     (unsigned)h->int_free, (unsigned)h->int_largest, (unsigned)h->int_min, (unsigned)h->psram_free);
    if (n < 0) return;
    if ((size_t)n >= sizeof line) { n = (int)sizeof line - 1; line[n - 1] = '\n'; }
    fs_append_file(g_path, line, (size_t)n);
    trim_if_needed();
}

void memlog_note(const char *what)
{
    plat_heap_t h;
    plat_heap_stats(&h);
    put_line(what, &h);
}

void memlog_app_open(const char *app_id)
{
    plat_heap_t h;
    plat_heap_stats(&h);
    snprintf(g_app, sizeof g_app, "%.31s", app_id ? app_id : "");
    g_app_free = h.int_free;
    g_low = false;
}

void memlog_alloc_failed(size_t size, uint32_t caps, const char *fn, bool soft)
{
    if (__atomic_fetch_add(&g_cnt, 1, __ATOMIC_ACQ_REL) == 0) {
        g_first_size = size; g_first_caps = caps; g_first_fn = fn;
    }
    g_last_size = size; g_last_caps = caps; g_last_fn = fn;
    if (!soft) __atomic_store_n(&g_hard, 1, __ATOMIC_RELEASE);
}

bool memlog_poll(memlog_fail_t *out)
{
    plat_heap_t h;
    uint32_t c = __atomic_exchange_n(&g_cnt, 0, __ATOMIC_ACQ_REL);
    if (!c) {
        // Отказов нет: следим только за просадкой свободной внутренней RAM (одна строка на просадку).
        plat_heap_stats(&h);
        if (h.int_free && h.int_free < MEMLOG_LOW_BYTES) {
            if (!g_low) {
                g_low = true;
                char b[96];
                snprintf(b, sizeof b, "LOW app=%s (free before open %u)", g_app[0] ? g_app : "-", (unsigned)g_app_free);
                put_line(b, &h);
            }
        } else if (h.int_free > MEMLOG_LOW_BYTES + 8192) {
            g_low = false;
        }
        return false;
    }
    plat_heap_stats(&h);
    memlog_fail_t f;
    memset(&f, 0, sizeof f);
    f.count = c;
    f.first_size = g_first_size; f.last_size = g_last_size;
    f.first_caps = g_first_caps; f.last_caps = g_last_caps;
    snprintf(f.first_fn, sizeof f.first_fn, "%s", g_first_fn ? g_first_fn : "?");
    snprintf(f.last_fn, sizeof f.last_fn, "%s", g_last_fn ? g_last_fn : "?");
    f.hard = __atomic_exchange_n(&g_hard, 0, __ATOMIC_ACQ_REL) != 0;
    f.int_free = h.int_free; f.int_largest = h.int_largest;
    snprintf(f.app, sizeof f.app, "%s", g_app);
    char b[220];
    snprintf(b, sizeof b, "ALLOC FAIL x%u%s app=%s (free before open %u): first %uB caps=0x%x in %s; last %uB caps=0x%x in %s",
             f.count, f.hard ? "" : " (soft)", f.app[0] ? f.app : "-", (unsigned)g_app_free,
             (unsigned)f.first_size, f.first_caps, f.first_fn, (unsigned)f.last_size, f.last_caps, f.last_fn);
    put_line(b, &h);
    if (out) *out = f;
    return true;
}

char *memlog_read(size_t *len)
{
    size_t n = 0;
    char *s = fs_read_file_n(g_path, 4 * MEMLOG_MAX_BYTES, &n);
    if (len) *len = n;
    if (s && n == 0) { free(s); return NULL; }
    return s;
}

void memlog_clear(void) { fs_remove(g_path); }
