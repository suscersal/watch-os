#include "web.h"
#include "ai.h"
#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WEB_TIMEOUT_S 40

static void copy_str(char *dst, size_t n, const cJSON *v)
{
    if (!n) return;
    dst[0] = '\0';
    if (!cJSON_IsString(v) || !v->valuestring) return;
    const char *src = v->valuestring;
    size_t l = strlen(src);
    if (l >= n) {                                   // не влезло: режем по границе символа UTF-8
        l = n - 1;
        while (l > 0 && ((unsigned char)src[l] & 0xC0) == 0x80) l--;
    }
    memcpy(dst, src, l);
    dst[l] = '\0';
}

int web_parse_search(const char *json, web_result_t *out, int max)
{
    cJSON *j = cJSON_Parse(json);
    if (!j) return -1;
    const cJSON *arr = cJSON_GetObjectItemCaseSensitive(j, "results");
    if (!cJSON_IsArray(arr)) { cJSON_Delete(j); return -1; }
    int n = 0;
    const cJSON *it;
    cJSON_ArrayForEach(it, arr) {
        if (n >= max) break;
        web_result_t *r = &out[n];
        copy_str(r->title, sizeof r->title, cJSON_GetObjectItemCaseSensitive(it, "t"));
        copy_str(r->snippet, sizeof r->snippet, cJSON_GetObjectItemCaseSensitive(it, "s"));
        copy_str(r->url, sizeof r->url, cJSON_GetObjectItemCaseSensitive(it, "u"));
        if (r->url[0]) n++;
    }
    cJSON_Delete(j);
    return n;
}

bool web_parse_page(const char *json, web_page_t *out)
{
    memset(out, 0, sizeof *out);
    cJSON *j = cJSON_Parse(json);
    if (!j) return false;
    copy_str(out->title, sizeof out->title, cJSON_GetObjectItemCaseSensitive(j, "title"));
    copy_str(out->text, sizeof out->text, cJSON_GetObjectItemCaseSensitive(j, "text"));
    const cJSON *n = cJSON_GetObjectItemCaseSensitive(j, "n"), *p = cJSON_GetObjectItemCaseSensitive(j, "p");
    out->chunks = cJSON_IsNumber(n) ? n->valueint : 1;
    out->chunk  = cJSON_IsNumber(p) ? p->valueint : 0;
    if (out->chunks < 1) out->chunks = 1;
    const cJSON *arr = cJSON_GetObjectItemCaseSensitive(j, "links"), *it;
    if (cJSON_IsArray(arr)) cJSON_ArrayForEach(it, arr) {
        if (out->nlinks >= WEB_MAX_LINKS) break;
        web_link_t *l = &out->links[out->nlinks];
        const cJSON *i = cJSON_GetObjectItemCaseSensitive(it, "i");
        l->idx = cJSON_IsNumber(i) ? i->valueint : out->nlinks + 1;
        copy_str(l->text, sizeof l->text, cJSON_GetObjectItemCaseSensitive(it, "t"));
        copy_str(l->url, sizeof l->url, cJSON_GetObjectItemCaseSensitive(it, "u"));
        if (l->url[0]) out->nlinks++;
    }
    cJSON_Delete(j);
    return true;
}

static char *post_obj(const char *path, cJSON *obj, size_t max, char *err, size_t errn)
{
    char *body = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    if (!body) { snprintf(err, errn, "Out of memory"); return NULL; }
    char *ans = ai_phone_post(path, body, max, WEB_TIMEOUT_S, err, errn);
    cJSON_free(body);
    return ans;
}

int web_search(const char *query, web_result_t *out, int max, char *err, size_t errn)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "q", query);
    char *ans = post_obj("/search", o, 24 * 1024, err, errn);
    if (!ans) return -1;
    int n = web_parse_search(ans, out, max);
    free(ans);
    if (n < 0) snprintf(err, errn, "Bad answer from phone");
    return n;
}

bool web_page(const char *url, int p, web_page_t *out, char *err, size_t errn)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "url", url);
    cJSON_AddNumberToObject(o, "p", p);
    char *ans = post_obj("/page", o, 16 * 1024, err, errn);
    if (!ans) return false;
    bool ok = web_parse_page(ans, out);
    free(ans);
    if (!ok) snprintf(err, errn, "Bad answer from phone");
    return ok;
}

bool web_looks_like_url(const char *s)
{
    if (!strncmp(s, "http://", 7) || !strncmp(s, "https://", 8)) return true;
    if (strchr(s, ' ') || !strchr(s, '.')) return false;
    size_t l = strlen(s);
    return s[0] != '.' && s[l - 1] != '.';          // «слово.домен», но не «.», «a.» и не «3.5»
}

void web_normalize_url(const char *s, char *out, size_t n)
{
    if (!strncmp(s, "http://", 7) || !strncmp(s, "https://", 8)) snprintf(out, n, "%s", s);
    else snprintf(out, n, "https://%s", s);
}

void web_host_of(const char *url, char *out, size_t n)
{
    const char *p = strstr(url, "://");
    p = p ? p + 3 : url;
    size_t l = strcspn(p, "/?#");
    if (l >= n) l = n - 1;
    memcpy(out, p, l);
    out[l] = '\0';
}
