// update_res.c - см. update_res.h
#include "update_res.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "fs.h"
#include "net.h"
#include "sha256.h"

#ifndef WATCH_ROOT
#define WATCH_ROOT ""
#endif
#define RELEASES_URL "https://api.github.com/repos/" WATCH_UPDATE_REPO "/releases/tags/latest"
#define JSON_MAX     (256 * 1024)
#define URL_PREFIX   "https://github.com/"
#define BLOB_DIR     WATCH_ROOT "assets/blob"

static const char *jstr(const cJSON *o, const char *k)
{
    const cJSON *i = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(i) ? i->valuestring : NULL;
}

static bool is_hex64(const char *s)
{
    for (int i = 0; i < 64; i++) if (!isxdigit((unsigned char)s[i])) return false;
    return s[64] == '\0';
}

static int res_id(const char *name)
{
    for (int i = 0; i < SYNC_RESOURCE_COUNT; i++) if (strcmp(name, sync_resource_name((uint8_t)i)) == 0) return i;
    return -1;
}

static void res_path(uint8_t id, char *out, size_t n, bool tmp)
{
    snprintf(out, n, "%s/%s%s", BLOB_DIR, sync_resource_name(id), tmp ? ".ota.tmp" : "");
}

bool update_res_parse(const char *json, update_res_set_t *o)
{
    memset(o, 0, sizeof *o);
    cJSON *root = cJSON_Parse(json);
    if (!root) return false;
    const cJSON *rel = cJSON_IsArray(root) ? cJSON_GetArrayItem(root, 0) : root;
    if (cJSON_IsObject(rel) && !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(rel, "draft"))) {
        const cJSON *a;
        cJSON_ArrayForEach(a, cJSON_GetObjectItemCaseSensitive(rel, "assets")) {
            const char *name = jstr(a, "name"), *url = jstr(a, "browser_download_url");
            const cJSON *sz = cJSON_GetObjectItemCaseSensitive(a, "size");
            if (!name || !url || !cJSON_IsNumber(sz)) continue;
            int id = res_id(name);
            if (id < 0 || sz->valuedouble <= 0 || sz->valuedouble > SYNC_RESOURCE_MAX_BYTES) continue;
            if (strncmp(url, URL_PREFIX, strlen(URL_PREFIX)) != 0) continue;
            update_res_item_t *it = &o->items[id];
            if (it->url[0] || strlen(url) >= sizeof it->url) continue;       // дубликат имени или слишком длинная ссылка
            it->id = (uint8_t)id;
            it->size = (uint32_t)sz->valuedouble;
            snprintf(it->url, sizeof it->url, "%s", url);
            const char *dg = jstr(a, "digest");
            if (dg && strncmp(dg, "sha256:", 7) == 0 && strlen(dg + 7) == 64 && is_hex64(dg + 7))
                for (int i = 0; i < 64; i++) it->digest[i] = (char)tolower((unsigned char)dg[7 + i]);
            o->count++;
        }
        const char *t = jstr(rel, "tag_name");
        const char *nm = jstr(rel, "name");   // релиз "latest" ведёт CI, его название - тег сборки
        if (t && strcmp(t, "latest") == 0 && nm && *nm) t = nm;
        snprintf(o->tag, sizeof o->tag, "%s", t ? t : "");
    }
    cJSON_Delete(root);
    if (o->count == 0 || !o->tag[0]) { memset(o, 0, sizeof *o); return false; }
    return true;
}

static void to_hex(const uint8_t h[32], char out[65])
{
    for (int i = 0; i < 32; i++) snprintf(out + i * 2, 3, "%02x", h[i]);
}

static bool file_sha256(const char *path, long size, char out[65])
{
    sha256_ctx c; uint8_t buf[1024], h[32];
    sha256_init(&c);
    for (long off = 0; off < size; ) {
        long want = size - off < (long)sizeof buf ? size - off : (long)sizeof buf;
        if (fs_read_range(path, (size_t)off, buf, (size_t)want) != want) return false;
        sha256_update(&c, buf, (size_t)want);
        off += want;
    }
    sha256_final(&c, h);
    to_hex(h, out);
    return true;
}

void update_res_mark(update_res_set_t *s)
{
    s->need_count = 0; s->need_bytes = 0;
    for (int i = 0; i < SYNC_RESOURCE_COUNT; i++) {
        update_res_item_t *it = &s->items[i];
        it->need = false;
        if (!it->url[0]) continue;
        char path[160], hex[65];
        res_path((uint8_t)i, path, sizeof path, false);
        long have = fs_file_size(path);
        bool same = have == (long)it->size;
        if (same && it->digest[0]) same = file_sha256(path, have, hex) && strcmp(hex, it->digest) == 0;
        if (same) continue;                      // без digest совпадение размера считаем достаточным
        it->need = true;
        s->need_count++; s->need_bytes += it->size;
    }
}

int update_res_check(update_res_set_t *out, char *err, size_t errn)
{
    char *js = net_get(RELEASES_URL, JSON_MAX, err, errn);
    if (!js) return UPD_E_NET;
    bool ok = update_res_parse(js, out);
    free(js);
    if (!ok) { snprintf(err, errn, "No resources in the latest release"); return UPD_E_FORMAT; }
    update_res_mark(out);
    return UPD_OK;
}

typedef struct {
    char               tmp[160];
    sha256_ctx         sha;
    uint32_t           got, base, total;
    bool               wfail;
    update_progress_cb cb;
    void              *ud;
} dl_t;

static bool on_chunk(const uint8_t *d, size_t n, void *ud)
{
    dl_t *s = ud;
    if (!fs_append_file(s->tmp, d, n)) { s->wfail = true; return false; }
    sha256_update(&s->sha, d, n);
    s->got += (uint32_t)n;
    if (s->cb) s->cb(s->base + s->got, s->total, s->ud);
    return true;
}

int update_res_install(const update_res_set_t *s, update_progress_cb cb, void *ud, int *done_files, char *err, size_t errn)
{
    int dummy; if (!done_files) done_files = &dummy;
    *done_files = 0;
    uint32_t biggest = 0;
    for (int i = 0; i < SYNC_RESOURCE_COUNT; i++) if (s->items[i].need && s->items[i].size > biggest) biggest = s->items[i].size;
    if (!s->need_count) return UPD_OK;
    fs_mkdir(WATCH_ROOT "assets");
    fs_mkdir(BLOB_DIR);
    long long fb = fs_free_bytes(BLOB_DIR);
    if (fb >= 0 && fb < (long long)biggest + 32768) { snprintf(err, errn, "Not enough free space"); return UPD_E_SPACE; }

    uint32_t base = 0;
    for (int i = 0; i < SYNC_RESOURCE_COUNT; i++) {
        const update_res_item_t *it = &s->items[i];
        if (!it->need) continue;
        dl_t d = { .base = base, .total = s->need_bytes, .cb = cb, .ud = ud };
        char path[160];
        res_path((uint8_t)i, path, sizeof path, false);
        res_path((uint8_t)i, d.tmp, sizeof d.tmp, true);
        fs_remove(d.tmp);
        sha256_init(&d.sha);
        if (!net_download(it->url, it->size, on_chunk, &d, err, errn)) {
            fs_remove(d.tmp);
            if (d.wfail) { snprintf(err, errn, "Flash write failed"); return UPD_E_WRITE; }
            return UPD_E_NET;
        }
        if (d.got != it->size || fs_file_size(d.tmp) != (long)it->size) { fs_remove(d.tmp); snprintf(err, errn, "Bad file size"); return UPD_E_SIZE; }
        if (it->digest[0]) {
            uint8_t h[32]; char hex[65];
            sha256_final(&d.sha, h); to_hex(h, hex);
            if (strcmp(hex, it->digest) != 0) { fs_remove(d.tmp); snprintf(err, errn, "Checksum mismatch"); return UPD_E_HASH; }
        }
        if (!fs_rename(d.tmp, path)) { fs_remove(d.tmp); snprintf(err, errn, "Flash write failed"); return UPD_E_WRITE; }
        base += it->size;
        (*done_files)++;
    }
    return UPD_OK;
}
