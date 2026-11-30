// update.c - см. update.h
#include "update.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "net.h"
#include "ota.h"
#include "plat.h"
#include "sha256.h"
#include "sync_proto.h"

#define ASSET_NAME   "watch_os.bin"
#define RELEASES_URL "https://api.github.com/repos/" WATCH_UPDATE_REPO "/releases/tags/latest"
#define JSON_MAX     (256 * 1024)   // в релизе теперь ~30 файлов: ответ API заметно больше 64 КБ
#define URL_PREFIX   "https://github.com/"

static const char *jstr(const cJSON *o, const char *k)
{
    const cJSON *i = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(i) ? i->valuestring : NULL;
}

static bool is_hex(const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) if (!isxdigit((unsigned char)s[i])) return false;
    return n > 0;
}

bool update_parse_release(const char *json, update_info_t *o)
{
    memset(o, 0, sizeof *o);
    cJSON *root = cJSON_Parse(json);
    if (!root) return false;
    const cJSON *rel = cJSON_IsArray(root) ? cJSON_GetArrayItem(root, 0) : root;
    bool ok = false;
    if (cJSON_IsObject(rel) && !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(rel, "draft"))) {
        const cJSON *a;
        cJSON_ArrayForEach(a, cJSON_GetObjectItemCaseSensitive(rel, "assets")) {
            const char *name = jstr(a, "name"), *url = jstr(a, "browser_download_url");
            const cJSON *sz = cJSON_GetObjectItemCaseSensitive(a, "size");
            if (!name || strcmp(name, ASSET_NAME) != 0 || !url || !cJSON_IsNumber(sz) || sz->valuedouble <= 0 || sz->valuedouble > 0xFFFFFFF0) continue;
            if (strncmp(url, URL_PREFIX, strlen(URL_PREFIX)) != 0 || strlen(url) >= sizeof o->url) continue;   // только github.com
            snprintf(o->url, sizeof o->url, "%s", url);
            o->size = (uint32_t)sz->valuedouble;
            const char *dg = jstr(a, "digest");
            if (dg && strncmp(dg, "sha256:", 7) == 0 && strlen(dg + 7) == 64 && is_hex(dg + 7, 64)) {
                for (int i = 0; i < 64; i++) o->digest[i] = (char)tolower((unsigned char)dg[7 + i]);
                o->digest[64] = '\0';
            }
            ok = true;
            break;
        }
        if (ok) {
            const char *t = jstr(rel, "tag_name"), *s = jstr(rel, "target_commitish");
            // Релиз с тегом "latest" ведёт CI (его название - тег сборки, например build-abc1234): показываем и сверяем название.
            const char *nm = jstr(rel, "name");
            if (t && strcmp(t, "latest") == 0 && nm && *nm) t = nm;
            snprintf(o->tag, sizeof o->tag, "%s", t ? t : "");
            snprintf(o->sha, sizeof o->sha, "%s", s ? s : "");
            o->prerelease = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(rel, "prerelease"));
            if (!o->tag[0]) ok = false;
        }
    }
    cJSON_Delete(root);
    if (!ok) memset(o, 0, sizeof *o);
    return ok;
}

// "build-abc1234" -> "abc1234"; "v0.2.0-3-gabc1234" -> "abc1234"; "-dirty" - пусто (локальная сборка не совпадает ни с чем).
static void norm_version(const char *v, char *out, size_t n)
{
    out[0] = '\0';
    if (!v || !*v) return;
    size_t l = strlen(v);
    if (l >= 6 && strcmp(v + l - 6, "-dirty") == 0) return;
    if (strncmp(v, "build-", 6) == 0) v += 6;
    const char *g = NULL;
    for (const char *p = v; (p = strstr(p, "-g")) != NULL; p += 2) g = p;
    if (g && strlen(g + 2) >= 7 && is_hex(g + 2, strlen(g + 2))) v = g + 2;
    snprintf(out, n, "%s", v);
}

static bool hexpre(const char *a, const char *b)   // оба хеши (от 7 знаков), один - начало другого
{
    size_t la = strlen(a), lb = strlen(b);
    if (la < 7 || lb < 7 || !is_hex(a, la) || !is_hex(b, lb)) return false;
    size_t m = la < lb ? la : lb;
    for (size_t i = 0; i < m; i++) if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
    return true;
}

bool update_is_installed(const update_info_t *u, const char *running)
{
    char cur[64], tag[64];
    norm_version(running, cur, sizeof cur);
    if (!cur[0]) return false;
    norm_version(u->tag, tag, sizeof tag);
    if (tag[0] && strcmp(tag, cur) == 0) return true;      // "v0.2.0" == "v0.2.0"
    if (tag[0] && hexpre(tag, cur)) return true;           // build-<7 знаков> против версии git describe (7..12 знаков)
    return u->sha[0] && hexpre(u->sha, cur);               // полный хеш коммита релиза
}

int update_running_matches(const update_info_t *u)
{
    if (!u->digest[0] || u->size == 0) return -1;
    uint8_t h[32];
    if (!ota_running_sha256(u->size, h)) return -1;
    char hex[65];
    for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", h[i]);
    return strcmp(hex, u->digest) == 0 ? 1 : 0;
}

int update_check(update_info_t *out, char *err, size_t errn)
{
    char *js = net_get(RELEASES_URL, JSON_MAX, err, errn);
    if (!js) return UPD_E_NET;
    bool ok = update_parse_release(js, out);
    free(js);
    if (!ok) { snprintf(err, errn, "No firmware in the latest release"); return UPD_E_FORMAT; }
    return UPD_OK;
}

typedef struct {
    const update_info_t *u;
    sha256_ctx           sha;
    uint32_t             got;
    int                  ota_err;
    update_progress_cb   cb;
    void                *ud;
} inst_t;

static bool on_chunk(const uint8_t *d, size_t n, void *ud)
{
    inst_t *s = ud;
    int e = ota_write(d, n);                              // при ошибке ota_write сам бросает приём
    if (e != OTA_OK) { s->ota_err = e; return false; }
    sha256_update(&s->sha, d, n);
    s->got += (uint32_t)n;
    if (s->cb) s->cb(s->got, s->u->size, s->ud);
    return true;
}

int update_install(const update_info_t *u, update_progress_cb cb, void *ud, char *err, size_t errn)
{
    if (!ota_available()) { snprintf(err, errn, "Updates are not supported on this device"); return UPD_E_NOOTA; }
    if (u->size < SYNC_FW_MIN_BYTES || u->size > SYNC_FW_MAX_BYTES) { snprintf(err, errn, "Bad firmware size"); return UPD_E_SIZE; }
    int pct; bool chg;
    if (plat_battery(&pct, &chg) && !chg && pct < SYNC_FW_MIN_BATTERY) { snprintf(err, errn, "Battery too low"); return UPD_E_BATTERY; }
    if (!ota_begin(u->size)) { snprintf(err, errn, "No free OTA slot"); return UPD_E_WRITE; }

    inst_t s = { .u = u, .cb = cb, .ud = ud };
    sha256_init(&s.sha);
    if (!net_download(u->url, u->size, on_chunk, &s, err, errn)) {
        ota_abort();
        if (s.ota_err == OTA_E_FORMAT)  { snprintf(err, errn, "Not a watch-os image"); return UPD_E_FORMAT; }
        if (s.ota_err == OTA_E_STORAGE) { snprintf(err, errn, "Flash write failed"); return UPD_E_WRITE; }
        return UPD_E_NET;                                  // err уже заполнен сетевым слоем
    }
    if (u->digest[0]) {                                    // сверяем ДО ota_end: после него слот становится загрузочным
        uint8_t h[32];
        char hex[65];
        sha256_final(&s.sha, h);
        for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", h[i]);
        if (strcmp(hex, u->digest) != 0) { ota_abort(); snprintf(err, errn, "Checksum mismatch"); return UPD_E_HASH; }
    }
    int e = ota_end();
    if (e != OTA_OK) { snprintf(err, errn, e == OTA_E_FORMAT ? "Not a watch-os image" : "Flash write failed"); return e == OTA_E_FORMAT ? UPD_E_FORMAT : UPD_E_WRITE; }
    ota_restart_soon();
    return UPD_OK;
}
