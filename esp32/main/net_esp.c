// net_esp.c - net_get() для ESP32 на esp_http_client (замена net_curl.c с ПК).
#include "watch/net.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "esp_crt_bundle.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_netif.h"
#include "wifi.h"
#include "watch/wifi_lease.h"

typedef struct { char *buf; size_t len, max; bool over, nomem; bool all; } sink_t;   // all: копировать тело при любом статусе

static esp_err_t on_http_event(esp_http_client_event_t *evt)
{
    wifi_lease_poke();   // идёт обмен: радио не гасим
    sink_t *s = evt->user_data;
    // Тело копируем только у успешного ответа: страницы редиректов и ошибок нам не нужны.
    bool ok_status = s->all || esp_http_client_get_status_code(evt->client) == 200;

    switch (evt->event_id) {
    case HTTP_EVENT_ON_HEADER:
        if (ok_status && evt->header_key && evt->header_value &&
            strcasecmp(evt->header_key, "Content-Length") == 0) {
            unsigned long long n = strtoull(evt->header_value, NULL, 10);
            if (n > s->max) s->over = true;
        }
        break;
    case HTTP_EVENT_ON_DATA:
        if (!ok_status || s->over || s->nomem || evt->data_len <= 0) break;
        if (s->len + (size_t)evt->data_len > s->max) { s->over = true; break; }
        char *nb = realloc(s->buf, s->len + (size_t)evt->data_len + 1);
        if (!nb) { s->nomem = true; break; }
        s->buf = nb;
        memcpy(s->buf + s->len, evt->data, (size_t)evt->data_len);
        s->len += (size_t)evt->data_len;
        s->buf[s->len] = '\0';
        break;
    default:
        break;
    }
    return ESP_OK;
}

char *net_get(const char *url, size_t max_size, char *err, size_t errn)
{
    if (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0) {
        snprintf(err, errn, "Link must start with http:// or https://");
        return NULL;
    }
    wifi_lease_touch();
    if (!wifi_is_connected() && !wifi_wait_connected(WIFI_WAIT_MS)) {
        snprintf(err, errn, "No Wi-Fi connection");
        return NULL;
    }

    sink_t s = { NULL, 0, max_size, false, false };
    esp_http_client_config_t cfg = {
        .url = url,
        .event_handler = on_http_event,
        .user_data = &s,
        .timeout_ms = 10000,
        .max_redirection_count = 3,
        .user_agent = "watch-os/0.1",
        .crt_bundle_attach = esp_crt_bundle_attach,   // проверка HTTPS по набору корневых сертификатов
        .buffer_size = 2048,                          // длинные адреса в Location при редиректах
        .buffer_size_tx = 1024,
    };

    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) { snprintf(err, errn, "Network init failed"); return NULL; }
    esp_err_t e = esp_http_client_perform(c);
    int status = esp_http_client_get_status_code(c);
    esp_http_client_cleanup(c);

    if (s.over)   { free(s.buf); snprintf(err, errn, "File is too large"); return NULL; }
    if (s.nomem)  { free(s.buf); snprintf(err, errn, "Out of memory");     return NULL; }
    if (e != ESP_OK) { free(s.buf); snprintf(err, errn, "%s", esp_err_to_name(e)); return NULL; }
    if (status != 200) { free(s.buf); snprintf(err, errn, "HTTP %d", status); return NULL; }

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
    wifi_lease_touch();
    if (!wifi_is_connected() && !wifi_wait_connected(WIFI_WAIT_MS)) {
        snprintf(err, errn, "No Wi-Fi connection");
        return NULL;
    }

    sink_t s = { NULL, 0, max_size, false, false, true };
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .event_handler = on_http_event,
        .user_data = &s,
        .timeout_ms = timeout_s * 1000,
        .user_agent = "watch-os/0.1",
        .buffer_size = 1024,
        .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) { snprintf(err, errn, "Network init failed"); return NULL; }
    esp_http_client_set_header(c, "Content-Type", "application/json");
    esp_http_client_set_post_field(c, json, (int)strlen(json));
    esp_err_t e = esp_http_client_perform(c);
    int code = esp_http_client_get_status_code(c);
    esp_http_client_cleanup(c);

    if (s.over)  { free(s.buf); snprintf(err, errn, "Answer is too large"); return NULL; }
    if (s.nomem) { free(s.buf); snprintf(err, errn, "Out of memory");       return NULL; }
    if (e != ESP_OK) { free(s.buf); snprintf(err, errn, "%s", esp_err_to_name(e)); return NULL; }
    if (status) *status = code;
    if (!s.buf) s.buf = calloc(1, 1);
    return s.buf;
}

// ---------- net_http: один запрос без редиректов и без кук (для portal.c) ----------
typedef struct { net_http_t *r; size_t max; size_t cookies_len; bool nomem; } http_sink_t;

static esp_err_t on_portal_event(esp_http_client_event_t *evt)
{
    wifi_lease_poke();   // идёт обмен: радио не гасим
    http_sink_t *s = evt->user_data;
    net_http_t *r = s->r;
    switch (evt->event_id) {
    case HTTP_EVENT_ON_HEADER:
        if (!evt->header_key || !evt->header_value) break;
        if (strcasecmp(evt->header_key, "Location") == 0) {
            snprintf(r->location, sizeof r->location, "%s", evt->header_value);
        } else if (strcasecmp(evt->header_key, "Set-Cookie") == 0) {
            size_t vn = strlen(evt->header_value);
            if (s->cookies_len + vn + 2 <= sizeof r->cookies) {
                memcpy(r->cookies + s->cookies_len, evt->header_value, vn);
                s->cookies_len += vn;
                r->cookies[s->cookies_len++] = '\n';
                r->cookies[s->cookies_len] = '\0';
            }
        }
        break;
    case HTTP_EVENT_ON_DATA: {
        if (s->nomem || evt->data_len <= 0) break;
        size_t take = (size_t)evt->data_len;
        if (r->body_len + take > s->max) { take = s->max - r->body_len; r->truncated = true; }
        if (take == 0) break;
        char *nb = realloc(r->body, r->body_len + take + 1);
        if (!nb) { s->nomem = true; break; }
        r->body = nb;
        memcpy(r->body + r->body_len, evt->data, take);
        r->body_len += take;
        r->body[r->body_len] = '\0';
        break;
    }
    default:
        break;
    }
    return ESP_OK;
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
    wifi_lease_touch();
    if (!wifi_is_connected() && !wifi_wait_connected(WIFI_WAIT_MS)) {
        snprintf(err, errn, "No Wi-Fi connection");
        return false;
    }

    bool post = method && strcmp(method, "POST") == 0;
    http_sink_t s = { out, max_body, 0, false };
    esp_http_client_config_t cfg = {
        .url = url,
        .method = post ? HTTP_METHOD_POST : HTTP_METHOD_GET,
        .event_handler = on_portal_event,
        .user_data = &s,
        .timeout_ms = timeout_s * 1000,
        .disable_auto_redirect = true,                // редиректы и куки ведёт portal.c: каждое перенаправление видно и проверяется
        .user_agent = "watch-os/0.1",
        .crt_bundle_attach = esp_crt_bundle_attach,   // HTTPS проверяется по набору корневых сертификатов
        .buffer_size = 2048,                          // длинные Location и Set-Cookie порталов
        .buffer_size_tx = 2048,                       // Cookie и Referer
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) { snprintf(err, errn, "Network init failed"); return false; }

    if (headers) {
        char *copy = strdup(headers), *save = NULL;
        if (copy) {
            for (char *ln = strtok_r(copy, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
                char *colon = strchr(ln, ':');
                if (!colon) continue;
                *colon = '\0';
                char *v = colon + 1;
                while (*v == ' ') v++;
                esp_http_client_set_header(c, ln, v);   // копирует строки
            }
            free(copy);
        }
    }
    if (post) {
        const char *b = post_body ? post_body : "";
        esp_http_client_set_header(c, "Content-Type", "application/x-www-form-urlencoded");
        esp_http_client_set_post_field(c, b, (int)strlen(b));
    }
    esp_err_t e = esp_http_client_perform(c);
    int code = esp_http_client_get_status_code(c);
    esp_http_client_cleanup(c);

    if (s.nomem)     { net_http_free(out); snprintf(err, errn, "Out of memory"); return false; }
    if (e != ESP_OK) { net_http_free(out); snprintf(err, errn, "%s", esp_err_to_name(e)); return false; }
    out->status = code;
    return true;
}

// Телефон раздаёт Wi-Fi и сам является шлюзом сети: его адрес = шлюз станции.
bool net_phone_host(char *host, size_t n)
{
    esp_netif_t *nif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip;
    if (!nif || esp_netif_get_ip_info(nif, &ip) != ESP_OK || ip.gw.addr == 0) return false;
    snprintf(host, n, IPSTR, IP2STR(&ip.gw));
    return true;
}

// ---------- потоковая загрузка (обновление прошивки) ----------
typedef struct { net_chunk_cb cb; void *ud; size_t got, expect; bool cb_fail, over; } dl_t;

static esp_err_t on_dl_event(esp_http_client_event_t *evt)
{
    wifi_lease_poke();   // идёт обмен: радио не гасим
    dl_t *d = evt->user_data;
    if (evt->event_id != HTTP_EVENT_ON_DATA || evt->data_len <= 0 || d->cb_fail || d->over) return ESP_OK;
    if (esp_http_client_get_status_code(evt->client) != 200) return ESP_OK;       // тела редиректов и ошибок не нужны
    size_t n = (size_t)evt->data_len;
    if (d->expect && d->got + n > d->expect) { d->over = true; return ESP_OK; }
    if (!d->cb(evt->data, n, d->ud)) { d->cb_fail = true; return ESP_OK; }
    d->got += n;
    return ESP_OK;
}

bool net_download(const char *url, size_t expect, net_chunk_cb cb, void *ud, char *err, size_t errn)
{
    if (strncmp(url, "https://", 8) != 0) { snprintf(err, errn, "Link must start with https://"); return false; }
    wifi_lease_touch();
    if (!wifi_is_connected() && !wifi_wait_connected(WIFI_WAIT_MS)) { snprintf(err, errn, "No Wi-Fi connection"); return false; }

    dl_t d = { cb, ud, 0, expect, false, false };
    esp_http_client_config_t cfg = {
        .url = url,
        .event_handler = on_dl_event,
        .user_data = &d,
        .timeout_ms = 20000,
        .max_redirection_count = 5,
        .user_agent = "watch-os/0.1",
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 4096,                          // кусок чтения = кусок для записи во флеш
        .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) { snprintf(err, errn, "Network init failed"); return false; }
    esp_err_t e = esp_http_client_perform(c);
    int status = esp_http_client_get_status_code(c);
    esp_http_client_cleanup(c);

    if (d.cb_fail) { snprintf(err, errn, "write failed"); return false; }
    if (d.over)    { snprintf(err, errn, "File is larger than expected"); return false; }
    if (e != ESP_OK) {                                 // в хвосте - сколько памяти было: помогает отличить нехватку RAM от обрыва сети
        snprintf(err, errn, "%s (RAM %uK, PSRAM %uK)", esp_err_to_name(e),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024));
        return false;
    }
    if (status != 200) { snprintf(err, errn, "HTTP %d", status); return false; }
    if (expect && d.got != expect) { snprintf(err, errn, "Download interrupted"); return false; }
    return true;
}

// Для web.c (cJSON): мелкие выделения в PSRAM, чтобы не съедать внутреннюю RAM (malloc до 256 байт идёт именно в неё).
void *plat_alloc_psram(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(n);
}
