// memlog_test.c - журнал нехватки памяти (memlog.c): отказы выделения, просадка свободной RAM, ограничение размера файла.
// Платформа заменена заглушками, LVGL не линкуется. Запуск: cmake --build build --target memlog_test
#include "watch/memlog.h"
#include "watch/clock.h"
#include "watch/plat.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static size_t g_free = 100000;
void plat_heap_stats(plat_heap_t *o)
{
    memset(o, 0, sizeof *o);
    o->int_free = g_free; o->int_largest = g_free / 2; o->int_min = g_free / 3; o->psram_free = 4000000; o->uptime_s = 42;
}
bool clock_is_set(void) { return false; }
bool clock_local(struct tm *out) { (void)out; return false; }

static int fails;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s\n", msg); fails++; } else printf("ok:   %s\n", msg); } while (0)

static int count_str(const char *hay, const char *needle)
{
    int n = 0;
    for (const char *p = hay; (p = strstr(p, needle)); p += strlen(needle)) n++;
    return n;
}

int main(void)
{
    if (system("rm -rf mldir && mkdir mldir")) return 2;
    memlog_init("mldir");
    size_t n = 0;
    char *log = memlog_read(&n);
    CHECK(log && strstr(log, "boot") && strstr(log, "int free 100000"), "boot line with heap numbers");
    free(log);

    memlog_fail_t f;
    CHECK(!memlog_poll(&f), "no failures: poll returns false");

    memlog_app_open("sys_2048");
    memlog_alloc_failed(4096, 0x1800, "xTaskCreate", false);
    memlog_alloc_failed(512, 0x1800, "lv_malloc", false);
    memlog_alloc_failed(64, 0x1800, "lv_malloc", false);
    g_free = 9000;
    CHECK(memlog_poll(&f) && f.count == 3 && f.hard, "three failures reported together, hard");
    CHECK(f.first_size == 4096 && !strcmp(f.first_fn, "xTaskCreate") && f.last_size == 64 && !strcmp(f.last_fn, "lv_malloc"), "first and last failure kept");
    CHECK(!strcmp(f.app, "sys_2048") && f.int_free == 9000 && f.int_largest == 4500, "app and heap at the time of failure");
    log = memlog_read(&n);
    CHECK(log && strstr(log, "ALLOC FAIL x3") && strstr(log, "app=sys_2048") && strstr(log, "4096B") && strstr(log, "xTaskCreate"), "failure line is in the log");
    free(log);
    CHECK(!memlog_poll(&f), "failures are consumed by poll");
    log = memlog_read(&n);
    CHECK(count_str(log, "LOW app=sys_2048") == 1, "LOW line written once while memory stays low");
    free(log);
    CHECK(!memlog_poll(&f), "no repeated LOW");
    log = memlog_read(&n);
    CHECK(count_str(log, "LOW ") == 1, "still one LOW line");
    free(log);
    g_free = 100000;
    memlog_poll(&f);
    g_free = 5000;
    memlog_poll(&f);
    log = memlog_read(&n);
    CHECK(count_str(log, "LOW ") == 2, "memory recovered and dropped again: second LOW line");
    free(log);

    memlog_alloc_failed(100, 0x400, "heap_caps_malloc", true);
    CHECK(memlog_poll(&f) && f.count == 1 && !f.hard, "failure with a fallback is soft (logged, no dialog)");
    log = memlog_read(&n);
    CHECK(strstr(log, "(soft)") != NULL, "soft failure is marked in the log");
    free(log);

    g_free = 100000;
    for (int i = 0; i < 200; i++) { char b[64]; snprintf(b, sizeof b, "filler line number %d", i); memlog_note(b); }
    log = memlog_read(&n);
    CHECK(log && n <= MEMLOG_MAX_BYTES + 400, "file stays near the size limit");
    CHECK(log && strstr(log, "filler line number 199") != NULL, "newest line is kept");
    CHECK(log && log[0] == '[', "trimmed log starts at a whole line");
    CHECK(log && strstr(log, "filler line number 0 ") == NULL && strstr(log, "boot") == NULL, "oldest lines are dropped");
    free(log);

    memlog_clear();
    log = memlog_read(&n);
    CHECK(log == NULL, "clear removes the log");

    printf(fails ? "FAILED\n" : "ALL OK\n");
    return fails ? 1 : 0;
}
