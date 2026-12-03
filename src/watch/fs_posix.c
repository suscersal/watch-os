#include "fs.h"
#include <dirent.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>

bool fs_list_dir(const char *path, fs_dir_cb cb, void *ud)
{
    DIR *d = opendir(path);
    if (!d) return false;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        cb(e->d_name, ud);
    }
    closedir(d);
    return true;
}

// Буфер stdio для чтения файлов целиком (фото, обложки, JSON): во внутренней RAM, выровнен, кратен сектору SD.
// Без него буфер FILE выделяется размером с блок файловой системы, то есть (из-за SPIRAM_MALLOC_ALWAYSINTERNAL=256) в PSRAM,
// и драйвер SD на каждый сектор просит временный DMA-блок 512 Б во внутренней RAM. Когда её мало (плеер, галерея),
// он не выделяется: fread возвращает меньше, чем есть в файле, и фото остаётся миниатюрой. Один общий буфер на всех:
// если он занят другим потоком, файл читается по-старому.
#include <stdatomic.h>
#define FS_IOBUF_SZ 1024
static uint8_t     g_iobuf[FS_IOBUF_SZ] __attribute__((aligned(32)));
static atomic_flag g_iobuf_busy = ATOMIC_FLAG_INIT;

char *fs_read_file_n(const char *path, size_t max_size, size_t *len_out)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    bool own = !atomic_flag_test_and_set(&g_iobuf_busy);
    if (own && setvbuf(f, (char *)g_iobuf, _IOFBF, sizeof g_iobuf) != 0) {   // не вышло: буфер возвращаем, читаем как раньше
        atomic_flag_clear(&g_iobuf_busy);
        own = false;
    }
    char *buf = NULL;
    long sz;
    size_t rd = 0;
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz >= 0 && (size_t)sz <= max_size && (buf = malloc((size_t)sz + 1)) != NULL) {
        rd = fread(buf, 1, (size_t)sz, f);
        if (rd != (size_t)sz) { free(buf); buf = NULL; }   // обрыв чтения: лучше отказ, чем обрезанный файл
    }
    fclose(f);                                              // буфер нужен до fclose
    if (own) atomic_flag_clear(&g_iobuf_busy);
    if (!buf) return NULL;
    buf[rd] = '\0';
    if (len_out) *len_out = rd;
    return buf;
}

char *fs_read_file(const char *path, size_t max_size)
{
    return fs_read_file_n(path, max_size, NULL);
}

#include <errno.h>
#include <sys/stat.h>

bool fs_mkdir(const char *path)
{
    return mkdir(path, 0755) == 0 || errno == EEXIST;
}

bool fs_write_file(const char *path, const char *data, size_t n)
{
    char tmp[256];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, n, f) == n;
    ok = (fclose(f) == 0) && ok;
    if (!ok) { remove(tmp); return false; }
    return rename(tmp, path) == 0;
}

bool fs_remove(const char *path) { return remove(path) == 0; }
bool fs_rename(const char *from, const char *to) { return rename(from, to) == 0; }

bool fs_append_file(const char *path, const void *data, size_t n)
{
    FILE *f = fopen(path, "ab");
    if (!f) return false;
    bool ok = fwrite(data, 1, n, f) == n;
    return (fclose(f) == 0) && ok;
}

bool fs_write_at(const char *path, size_t offset, const void *data, size_t n)
{
    FILE *f = fopen(path, "r+b");
    if (!f) return false;
    bool ok = fseek(f, (long)offset, SEEK_SET) == 0 && fwrite(data, 1, n, f) == n;
    return (fclose(f) == 0) && ok;
}

long fs_file_size(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fclose(f);
    return sz;
}

long fs_read_range(const char *path, size_t offset, void *buf, size_t n)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    if (fseek(f, (long)offset, SEEK_SET) != 0) { fclose(f); return -1; }
    size_t rd = fread(buf, 1, n, f);
    fclose(f);
    return (long)rd;
}

bool fs_is_dir(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

// Свободное место. ESP32: esp_vfs_fat_info (карта) / esp_littlefs_info (внутренняя память) в esp32/main/plat_esp.c.
// ПК: statvfs; WATCH_FREE=<байт> для проверок притворяется, что свободно столько.
#ifdef ESP_PLATFORM
long long plat_free_bytes(const char *path);
long long fs_free_bytes(const char *path) { return plat_free_bytes(path); }
#else
#include <sys/statvfs.h>
long long fs_free_bytes(const char *path)
{
    const char *e = getenv("WATCH_FREE");
    if (e && *e) return atoll(e);
    struct statvfs sv;
    if (!path || statvfs(path, &sv) != 0) return -1;
    return (long long)sv.f_bavail * (long long)sv.f_frsize;
}
#endif
