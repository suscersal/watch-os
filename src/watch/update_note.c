#include "update_note.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "fs.h"
#include "ota.h"
#include "plat.h"
#include "sys_ui.h"

static char g_path[96] = "data/update_note.json";
static char g_text[160];
static bool g_ok;

void update_note_init(const char *data_root) { snprintf(g_path, sizeof g_path, "%s/update_note.json", data_root); }

void update_note_text(const char *from, const char *to, const char *now, char *out, size_t n, bool *ok)
{
    bool good = true;
    if (to[0] && strcmp(now, to) == 0)
        snprintf(out, n, "Обновлено до %.24s", now);
    else if (to[0] && strcmp(now, from) == 0 && strcmp(from, to) != 0) {   // загрузчик вернул прежнюю прошивку
        snprintf(out, n, "Новая версия %.20s не запустилась. Работает прежняя %.20s", to, now);
        good = false;
    } else if (!to[0] && strcmp(now, from) != 0)
        snprintf(out, n, "Обновлено до %.24s", now);
    else if (!to[0])
        snprintf(out, n, "Часы перезапущены. Версия %.24s", now);
    else
        snprintf(out, n, "Версия %.24s (ожидалась %.20s)", now, to);
    if (ok) *ok = good;
}

void update_note_mark(void)
{
    plat_sysinfo_t si;
    plat_sysinfo(&si);
    char to[40] = "";
    ota_incoming_version(to, sizeof to);
    cJSON *j = cJSON_CreateObject();
    if (!j) return;
    cJSON_AddStringToObject(j, "from", si.version);
    cJSON_AddStringToObject(j, "to", to);
    char *txt = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (txt) { fs_write_file(g_path, txt, strlen(txt)); free(txt); }
}

static void show_cb(lv_timer_t *t)
{
    lv_timer_delete(t);
    sys_toast(g_text);
}

void update_note_check(void)
{
    char *txt = fs_read_file(g_path, 512);
    if (!txt) return;
    fs_remove(g_path);                                  // показываем один раз, даже если разбор не удался
    cJSON *j = cJSON_Parse(txt);
    free(txt);
    if (!j) return;
    const cJSON *f = cJSON_GetObjectItemCaseSensitive(j, "from"), *t = cJSON_GetObjectItemCaseSensitive(j, "to");
    plat_sysinfo_t si;
    plat_sysinfo(&si);
    update_note_text(cJSON_IsString(f) ? f->valuestring : "", cJSON_IsString(t) ? t->valuestring : "", si.version, g_text, sizeof g_text, &g_ok);
    cJSON_Delete(j);
    lv_timer_t *tm = lv_timer_create(show_cb, 2500, NULL);   // после появления циферблата
    if (tm) lv_timer_set_repeat_count(tm, 1);
}
