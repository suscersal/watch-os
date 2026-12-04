// seed_apps.c - см. seed_apps.h
#include "seed_apps.h"
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static bool same_file(const char *path, const unsigned char *d, unsigned n)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    unsigned char buf[128];
    unsigned off = 0;
    bool ok = true;
    while (ok && off < n) {
        unsigned want = n - off < sizeof buf ? n - off : (unsigned)sizeof buf;
        size_t k = fread(buf, 1, want, f);
        if (k != want || memcmp(buf, d + off, k) != 0) ok = false;
        off += (unsigned)k;
    }
    if (ok && fgetc(f) != EOF) ok = false;              // в файле на диске есть лишнее
    fclose(f);
    return ok;
}

static bool write_file(const char *path, const unsigned char *d, unsigned n)
{
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(d, 1, n, f) == n;
    if (fclose(f) != 0) ok = false;
    return ok;
}

// Убранные из прошивки встроенные приложения: их копии, уже лежащие на LittleFS, удаляются при старте.
static const char *const RETIRED[] = { "search",     // «Поиск» (искать можно в Браузере)
                                        "sdimage" };  // «Образ SD» (plat_sd_image остался в ядре)

static void remove_retired(const char *apps_root)
{
    char path[128];
    for (size_t i = 0; i < sizeof RETIRED / sizeof RETIRED[0]; i++) {
        static const char *const files[] = { "app.json", "manifest.json" };
        for (size_t k = 0; k < sizeof files / sizeof files[0]; k++) {
            int len = snprintf(path, sizeof path, "%s/%s/%s", apps_root, RETIRED[i], files[k]);
            if (len > 0 && len < (int)sizeof path) unlink(path);
        }
        int len = snprintf(path, sizeof path, "%s/%s", apps_root, RETIRED[i]);
        if (len > 0 && len < (int)sizeof path) rmdir(path);       // непустую (файлы пользователя) не трогаем
    }
}

int seed_apps(const char *apps_root)
{
    int written = 0;
    char path[128];
    remove_retired(apps_root);
    for (const seed_file_t *s = seed_files; s->path; s++) {
        int len = snprintf(path, sizeof path, "%s/%s", apps_root, s->path);
        if (len <= 0 || len >= (int)sizeof path) continue;
        if (same_file(path, s->data, s->len)) continue;

        char dir[128];                                      // папка приложения: apps/<id>
        snprintf(dir, sizeof dir, "%s", path);
        char *slash = strrchr(dir, '/');
        if (slash) { *slash = '\0'; if (mkdir(dir, 0777) != 0 && errno != EEXIST) continue; }

        if (write_file(path, s->data, s->len)) written++;
        else printf("seed_apps: cannot write %s\n", path);
    }
    if (written) printf("seed_apps: %d file(s) written\n", written);
    return written;
}
