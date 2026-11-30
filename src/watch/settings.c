#include "settings.h"
#include "cJSON.h"
#include "fs.h"
#include "plat.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { char ssid[SETTINGS_SSID_MAX], pass[SETTINGS_PASS_MAX]; } wifi_entry_t;

static struct {
    bool  tz_auto;
    int   tz_min;
    char  api_key[SETTINGS_API_KEY_MAX];
    wifi_entry_t nets[SETTINGS_WIFI_MAX];   // сохранённые сети, самая свежая первая
    int   nnets;
    bool  notify_on;
    char  notify_code[7];
    int   face;
} S = { .tz_auto = true };

static char g_path[96] = "data/settings.json";

static void save(void)
{
    cJSON *o = cJSON_CreateObject();
    if (!o) return;
    cJSON_AddBoolToObject(o, "tz_auto", S.tz_auto);
    cJSON_AddNumberToObject(o, "tz_min", S.tz_min);
    cJSON_AddStringToObject(o, "api_key", S.api_key);
    // wifi_ssid/wifi_pass - самая свежая сеть (поля старого формата, чтобы откат на прежнюю прошивку не потерял сеть)
    cJSON_AddStringToObject(o, "wifi_ssid", S.nnets ? S.nets[0].ssid : "");
    cJSON_AddStringToObject(o, "wifi_pass", S.nnets ? S.nets[0].pass : "");
    cJSON *arr = cJSON_AddArrayToObject(o, "wifi_nets");
    for (int i = 0; arr && i < S.nnets; i++) {
        cJSON *n = cJSON_CreateObject();
        if (!n) break;
        cJSON_AddStringToObject(n, "s", S.nets[i].ssid);
        cJSON_AddStringToObject(n, "p", S.nets[i].pass);
        cJSON_AddItemToArray(arr, n);
    }
    cJSON_AddBoolToObject(o, "notify_on", S.notify_on);
    cJSON_AddStringToObject(o, "notify_code", S.notify_code);
    cJSON_AddNumberToObject(o, "face", S.face);
    char *txt = cJSON_PrintUnformatted(o);
    if (txt) { fs_write_file(g_path, txt, strlen(txt)); free(txt); }
    cJSON_Delete(o);
}

static void copy_str(char *dst, size_t n, const cJSON *v)
{
    if (cJSON_IsString(v) && strlen(v->valuestring) < n) snprintf(dst, n, "%s", v->valuestring);
}

static bool code_ok(const char *c)
{
    if (strlen(c) != 6) return false;
    for (int i = 0; i < 6; i++) if (c[i] < '0' || c[i] > '9') return false;
    return true;
}

static char g_root[64] = "data";
const char *settings_data_root(void) { return g_root; }

void settings_init(const char *data_root)
{
    snprintf(g_root, sizeof g_root, "%s", data_root);
    snprintf(g_path, sizeof g_path, "%s/settings.json", data_root);
    memset(&S, 0, sizeof S);
    S.tz_auto = true;
    char *txt = fs_read_file(g_path, 8192);
    if (!txt) return;
    cJSON *o = cJSON_ParseWithLength(txt, strlen(txt));
    free(txt);
    if (!cJSON_IsObject(o)) { cJSON_Delete(o); return; }
    const cJSON *v;
    if (cJSON_IsBool(v = cJSON_GetObjectItemCaseSensitive(o, "tz_auto"))) S.tz_auto = cJSON_IsTrue(v);
    if (cJSON_IsNumber(v = cJSON_GetObjectItemCaseSensitive(o, "tz_min"))) {
        int m = (int)v->valuedouble;
        if (m >= -14 * 60 && m <= 14 * 60) S.tz_min = m;
    }
    copy_str(S.api_key, sizeof S.api_key, cJSON_GetObjectItemCaseSensitive(o, "api_key"));
    const cJSON *arr = cJSON_GetObjectItemCaseSensitive(o, "wifi_nets");
    if (cJSON_IsArray(arr)) {
        const cJSON *n;
        cJSON_ArrayForEach(n, arr) {
            if (S.nnets >= SETTINGS_WIFI_MAX) break;
            wifi_entry_t *e = &S.nets[S.nnets];
            copy_str(e->ssid, sizeof e->ssid, cJSON_GetObjectItemCaseSensitive(n, "s"));
            copy_str(e->pass, sizeof e->pass, cJSON_GetObjectItemCaseSensitive(n, "p"));
            if (e->ssid[0]) S.nnets++; else memset(e, 0, sizeof *e);
        }
    } else {                                    // старый формат: одна сеть
        copy_str(S.nets[0].ssid, sizeof S.nets[0].ssid, cJSON_GetObjectItemCaseSensitive(o, "wifi_ssid"));
        copy_str(S.nets[0].pass, sizeof S.nets[0].pass, cJSON_GetObjectItemCaseSensitive(o, "wifi_pass"));
        if (S.nets[0].ssid[0]) S.nnets = 1;
    }
    if (cJSON_IsBool(v = cJSON_GetObjectItemCaseSensitive(o, "notify_on"))) S.notify_on = cJSON_IsTrue(v);
    copy_str(S.notify_code, sizeof S.notify_code, cJSON_GetObjectItemCaseSensitive(o, "notify_code"));
    if (cJSON_IsNumber(v = cJSON_GetObjectItemCaseSensitive(o, "face"))) {
        int f = (int)v->valuedouble;
        if (f >= 0 && f < SETTINGS_FACE_COUNT) S.face = f;
    }
    if (!code_ok(S.notify_code)) { S.notify_code[0] = '\0'; S.notify_on = false; }
    cJSON_Delete(o);
}

bool settings_tz_auto(void) { return S.tz_auto; }
int  settings_tz_min(void)  { return S.tz_min; }

void settings_set_tz(bool is_auto, int tz_min)
{
    if (tz_min < -14 * 60) tz_min = -14 * 60;
    if (tz_min > 14 * 60)  tz_min = 14 * 60;
    if (S.tz_auto == is_auto && S.tz_min == tz_min) return;   // не трогаем флеш без нужды
    S.tz_auto = is_auto;
    S.tz_min = tz_min;
    save();
}

const char *settings_api_key(void) { return S.api_key; }

bool settings_set_api_key(const char *key)
{
    if (!key) key = "";
    if (strlen(key) >= sizeof S.api_key) return false;
    snprintf(S.api_key, sizeof S.api_key, "%s", key);
    save();
    return true;
}

static int wifi_index(const char *ssid)
{
    for (int i = 0; i < S.nnets; i++) if (strcmp(S.nets[i].ssid, ssid) == 0) return i;
    return -1;
}

int settings_wifi_count(void) { return S.nnets; }

bool settings_wifi_entry(int i, char *ssid, size_t ssid_n, char *pass, size_t pass_n)
{
    if (i < 0 || i >= S.nnets) return false;
    if (ssid && ssid_n) snprintf(ssid, ssid_n, "%s", S.nets[i].ssid);
    if (pass && pass_n) snprintf(pass, pass_n, "%s", S.nets[i].pass);
    return true;
}

bool settings_wifi_get(char *ssid, size_t ssid_n, char *pass, size_t pass_n)
{
    return settings_wifi_entry(0, ssid, ssid_n, pass, pass_n);
}

bool settings_wifi_find(const char *ssid, char *pass, size_t pass_n)
{
    if (!ssid) return false;
    int i = wifi_index(ssid);
    if (i < 0) return false;
    if (pass && pass_n) snprintf(pass, pass_n, "%s", S.nets[i].pass);
    return true;
}

void settings_wifi_set(const char *ssid, const char *pass)
{
    if (!ssid || !ssid[0] || strlen(ssid) >= sizeof S.nets[0].ssid) return;
    if (!pass) pass = "";
    if (strlen(pass) >= sizeof S.nets[0].pass) return;
    int i = wifi_index(ssid);
    if (i == 0 && strcmp(S.nets[0].pass, pass) == 0) return;   // уже самая свежая с тем же паролем: флеш не трогаем
    if (i < 0) {                                               // новая сеть: старые остаются, при переполнении уходит самая давняя
        if (S.nnets < SETTINGS_WIFI_MAX) S.nnets++;
        i = S.nnets - 1;
    }
    memmove(&S.nets[1], &S.nets[0], sizeof S.nets[0] * (size_t)i);   // сдвинуть свежие вниз, эта встанет первой
    snprintf(S.nets[0].ssid, sizeof S.nets[0].ssid, "%s", ssid);
    snprintf(S.nets[0].pass, sizeof S.nets[0].pass, "%s", pass);
    save();
}

void settings_wifi_remove(const char *ssid)
{
    int i = ssid ? wifi_index(ssid) : -1;
    if (i < 0) return;
    memmove(&S.nets[i], &S.nets[i + 1], sizeof S.nets[0] * (size_t)(S.nnets - i - 1));
    S.nnets--;
    memset(&S.nets[S.nnets], 0, sizeof S.nets[0]);
    save();
}

void settings_wifi_clear(void)
{
    memset(S.nets, 0, sizeof S.nets);
    S.nnets = 0;
    save();
}

static void make_code(void)
{
    uint8_t r[6];
    if (!plat_random(r, sizeof r)) { for (int i = 0; i < 6; i++) r[i] = (uint8_t)(i * 37 + 11); }   // запасной вариант, не должен срабатывать
    for (int i = 0; i < 6; i++) S.notify_code[i] = (char)('0' + r[i] % 10);
    S.notify_code[6] = '\0';
}

bool        settings_notify_on(void)   { return S.notify_on; }
const char *settings_notify_code(void) { return S.notify_code; }

void settings_set_notify(bool on)
{
    if (on && !S.notify_code[0]) make_code();
    S.notify_on = on;
    save();
}

void settings_notify_regen(void)
{
    make_code();
    save();
}

int settings_face(void) { return S.face; }

void settings_set_face(int kind)
{
    if (kind < 0 || kind >= SETTINGS_FACE_COUNT) kind = 0;
    if (S.face == kind) return;             // не трогаем флеш без нужды
    S.face = kind;
    save();
}
