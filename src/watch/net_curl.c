#include "net.h"
#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct { char *buf; size_t len, max; bool over; } sink_t;

static size_t on_data(char *p, size_t sz, size_t nm, void *ud)
{
    sink_t *s = ud;
    size_t n = sz * nm;
    if (s->len + n > s->max) { s->over = true; return 0; }
    char *nb = realloc(s->buf, s->len + n + 1);
    if (!nb) return 0;
    s->buf = nb;
    memcpy(s->buf + s->len, p, n);
    s->len += n;
    s->buf[s->len] = '\0';
    return n;
}

char *net_get(const char *url, size_t max_size, char *err, size_t errn)
{
    if (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0) {
        snprintf(err, errn, "Link must start with http:// or https://");
        return NULL;
    }
    CURL *c = curl_easy_init();
    if (!c) { snprintf(err, errn, "Network init failed"); return NULL; }

    sink_t s = { NULL, 0, max_size, false };
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_data);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &s);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 3L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 6L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "watch-os/0.1");
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
#else
    curl_easy_setopt(c, CURLOPT_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
#endif
    CURLcode rc = curl_easy_perform(c);
    curl_easy_cleanup(c);

    if (rc != CURLE_OK) {
        snprintf(err, errn, "%s", s.over ? "File is too large" : curl_easy_strerror(rc));
        free(s.buf);
        return NULL;
    }
    if (!s.buf) s.buf = calloc(1, 1);
    return s.buf;
}

char *net_post_json(const char *url, const char *json, size_t max_size, int timeout_s, int *status, char *err, size_t errn)
{
    if (status) *status = 0;
    if (strncmp(url, "http://", 7) != 0) {
        snprintf(err, errn, "Link must start with http://");
        return NULL;
    }
    CURL *c = curl_easy_init();
    if (!c) { snprintf(err, errn, "Network init failed"); return NULL; }

    sink_t s = { NULL, 0, max_size, false };
    struct curl_slist *h = curl_slist_append(NULL, "Content-Type: application/json");
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    curl_easy_setopt(c, CURLOPT_POSTFIELDS, json);
    curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long)strlen(json));
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_data);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &s);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 6L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, (long)timeout_s);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "watch-os/0.1");
    CURLcode rc = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_slist_free_all(h);
    curl_easy_cleanup(c);

    if (rc != CURLE_OK) {
        snprintf(err, errn, "%s", s.over ? "Answer is too large" : curl_easy_strerror(rc));
        free(s.buf);
        return NULL;
    }
    if (status) *status = (int)code;
    if (!s.buf) s.buf = calloc(1, 1);
    return s.buf;
}

// ---------- net_http: один запрос без редиректов и без кук (для portal.c) ----------
typedef struct { net_http_t *r; size_t max; size_t cookies_len; } http_sink_t;

static size_t on_http_data(char *p, size_t sz, size_t nm, void *ud)
{
    http_sink_t *s = ud;
    net_http_t *r = s->r;
    size_t n = sz * nm;
    size_t take = n;
    if (r->body_len + take > s->max) { take = s->max - r->body_len; r->truncated = true; }
    if (take > 0) {
        char *nb = realloc(r->body, r->body_len + take + 1);
        if (!nb) return 0;
        r->body = nb;
        memcpy(r->body + r->body_len, p, take);
        r->body_len += take;
        r->body[r->body_len] = '\0';
    }
    return n;                      // лишнее отбрасываем, но приём не обрываем
}

// значение заголовка без пробелов по краям и без \r\n
static size_t hdr_value(const char *p, size_t n, const char *name, const char **v)
{
    size_t k = strlen(name);
    if (n <= k || strncasecmp(p, name, k) != 0 || p[k] != ':') return 0;
    const char *a = p + k + 1, *e = p + n;
    while (a < e && (*a == ' ' || *a == '\t')) a++;
    while (e > a && (e[-1] == '\r' || e[-1] == '\n' || e[-1] == ' ' || e[-1] == '\t')) e--;
    *v = a;
    return (size_t)(e - a);
}

static size_t on_http_header(char *p, size_t sz, size_t nm, void *ud)
{
    http_sink_t *s = ud;
    net_http_t *r = s->r;
    size_t n = sz * nm;
    const char *v;
    size_t vn;
    if (n >= 5 && strncmp(p, "HTTP/", 5) == 0) { r->location[0] = '\0'; r->cookies[0] = '\0'; s->cookies_len = 0; return n; }   // новый ответ (например, после 100 Continue)
    if ((vn = hdr_value(p, n, "Location", &v)) > 0) {
        if (vn >= sizeof r->location) vn = sizeof r->location - 1;
        memcpy(r->location, v, vn);
        r->location[vn] = '\0';
    } else if ((vn = hdr_value(p, n, "Set-Cookie", &v)) > 0) {
        if (s->cookies_len + vn + 2 <= sizeof r->cookies) {
            memcpy(r->cookies + s->cookies_len, v, vn);
            s->cookies_len += vn;
            r->cookies[s->cookies_len++] = '\n';
            r->cookies[s->cookies_len] = '\0';
        }
    }
    return n;
}

void net_http_free(net_http_t *r)
{
    if (!r) return;
    free(r->body);
    r->body = NULL;
    r->body_len = 0;
}

bool net_http(const char *method, const char *url, const char *headers, const char *post_body,
              size_t max_body, int timeout_s, net_http_t *out, char *err, size_t errn)
{
    memset(out, 0, sizeof *out);
    if (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0) {
        snprintf(err, errn, "Link must start with http:// or https://");
        return false;
    }
    CURL *c = curl_easy_init();
    if (!c) { snprintf(err, errn, "Network init failed"); return false; }

    http_sink_t s = { out, max_body, 0 };
    struct curl_slist *hl = NULL;
    if (headers) {
        char *copy = strdup(headers), *save = NULL;
        if (copy) {
            for (char *ln = strtok_r(copy, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save))
                if (*ln) hl = curl_slist_append(hl, ln);
            free(copy);
        }
    }
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_http_data);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &s);
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, on_http_header);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, &s);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 6L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, (long)timeout_s);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "watch-os/0.1");
    if (hl) curl_easy_setopt(c, CURLOPT_HTTPHEADER, hl);
    if (method && strcmp(method, "POST") == 0) {
        const char *b = post_body ? post_body : "";
        curl_easy_setopt(c, CURLOPT_POST, 1L);
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, b);
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long)strlen(b));
    }
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "http,https");
#else
    curl_easy_setopt(c, CURLOPT_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
#endif
    CURLcode rc = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_slist_free_all(hl);
    curl_easy_cleanup(c);

    if (rc != CURLE_OK) {
        snprintf(err, errn, "%s", curl_easy_strerror(rc));
        net_http_free(out);
        return false;
    }
    out->status = (int)code;
    return true;
}

bool net_phone_host(char *host, size_t n)
{
    const char *e = getenv("WATCH_AI_HOST");
    snprintf(host, n, "%s", e && *e ? e : "127.0.0.1");
    return true;
}

typedef struct { net_chunk_cb cb; void *ud; size_t got, expect; bool cb_fail, over; } dl_t;

static size_t on_dl(char *p, size_t sz, size_t nm, void *ud)
{
    dl_t *d = ud;
    size_t n = sz * nm;
    if (d->expect && d->got + n > d->expect) { d->over = true; return 0; }
    if (!d->cb((const uint8_t *)p, n, d->ud)) { d->cb_fail = true; return 0; }
    d->got += n;
    return n;
}

bool net_download(const char *url, size_t expect, net_chunk_cb cb, void *ud, char *err, size_t errn)
{
    if (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0) {
        snprintf(err, errn, "Link must start with http:// or https://");
        return false;
    }
    CURL *c = curl_easy_init();
    if (!c) { snprintf(err, errn, "Network init failed"); return false; }
    dl_t d = { cb, ud, 0, expect, false, false };
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_dl);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &d);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 6L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 20L);
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "watch-os/0.1");
    CURLcode rc = curl_easy_perform(c);
    curl_easy_cleanup(c);
    if (d.cb_fail) { snprintf(err, errn, "write failed"); return false; }
    if (d.over)    { snprintf(err, errn, "File is larger than expected"); return false; }
    if (rc != CURLE_OK) { snprintf(err, errn, "%s", curl_easy_strerror(rc)); return false; }
    if (expect && d.got != expect) { snprintf(err, errn, "Download interrupted"); return false; }
    return true;
}
