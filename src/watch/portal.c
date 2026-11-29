// portal.c - вход в сеть с captive portal: разбор HTML-формы, куки, редиректы, проверка интернета. Описание: portal.h.
#include "portal.h"
#include "net.h"
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define REDIR_MAX      8       // сколько переходов выполняем за один запрос страницы
#define FORMS_MAX      6       // сколько форм на странице разбираем
#define ATTR_MAX       24
#define COOKIES_MAX    16
#define PAGE_TIMEOUT_S 10
#define PROBE_TIMEOUT_S 6
#define LABELS_MAX     32

static const char *UA = "User-Agent: Mozilla/5.0 (Linux; Android 14) CaptivePortalLogin/1.0 watch-os";
static const char *DEFAULT_PROBE = "http://connectivitycheck.gstatic.com/generate_204";
static char g_probe[256];

void portal_set_probe_url(const char *url) { snprintf(g_probe, sizeof g_probe, "%s", url ? url : ""); }

static const char *probe_url(void)
{
    if (g_probe[0]) return g_probe;
#ifndef ESP_PLATFORM
    const char *e = getenv("WATCH_PORTAL_PROBE");     // симулятор на ПК: поддельный портал для проверки интерфейса
    if (e && *e) return e;
#endif
    return DEFAULT_PROBE;
}

// ---------- мелочи ----------
static char *xdup(const char *s)
{
    size_t n = s ? strlen(s) : 0;
    char *d = malloc(n + 1);
    if (d) { if (n) memcpy(d, s, n); d[n] = '\0'; }
    return d;
}

static char *xndup(const char *s, size_t n)
{
    char *d = malloc(n + 1);
    if (d) { memcpy(d, s, n); d[n] = '\0'; }
    return d;
}

static const char *S(const char *s) { return s ? s : ""; }

// растущая строка
typedef struct { char *s; size_t n, cap; } sb_t;

static bool sb_put(sb_t *b, const char *p, size_t n)
{
    if (b->n + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 64;
        while (nc < b->n + n + 1) nc *= 2;
        char *ns = realloc(b->s, nc);
        if (!ns) return false;
        b->s = ns;
        b->cap = nc;
    }
    if (n) memcpy(b->s + b->n, p, n);
    b->n += n;
    b->s[b->n] = '\0';
    return true;
}
static void sb_reset(sb_t *b) { b->n = 0; if (b->s) b->s[0] = '\0'; }
static void sb_free(sb_t *b) { free(b->s); b->s = NULL; b->n = b->cap = 0; }
static const char *sb_str(const sb_t *b) { return b->s ? b->s : ""; }
static char *sb_take(sb_t *b) { char *r = b->s ? b->s : xdup(""); b->s = NULL; b->n = b->cap = 0; return r; }

// Добавляет текст, сжимая пробелы и переводы строк в один пробел; не длиннее cap байт, UTF-8 не режет.
static void text_add(sb_t *b, const char *t, size_t n, size_t cap)
{
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)t[i];
        if (isspace(c)) {
            if (b->n > 0 && b->s[b->n - 1] != ' ') { if (b->n + 1 >= cap) return; sb_put(b, " ", 1); }
            continue;
        }
        if (b->n + 1 >= cap && (c & 0xC0) != 0x80) return;   // лимит; продолжение символа дописываем до конца
        sb_put(b, (const char *)&c, 1);
    }
}

static void trim_inplace(char *s)
{
    size_t n = strlen(s), a = 0;
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
    while (s[a] && isspace((unsigned char)s[a])) a++;
    if (a) memmove(s, s + a, strlen(s + a) + 1);
}

// ---------- адреса ----------
// "https://user@host:8080/p?q" -> схема, начало authority, начало пути; все указатели внутрь строки
static bool url_split(const char *u, size_t *scheme_len, const char **auth, const char **path)
{
    size_t sl;
    if (strncasecmp(u, "https://", 8) == 0) sl = 5;
    else if (strncasecmp(u, "http://", 7) == 0) sl = 4;
    else return false;
    *scheme_len = sl;
    *auth = u + sl + 3;
    const char *p = *auth;
    while (*p && *p != '/' && *p != '?' && *p != '#') p++;
    *path = p;
    return **auth != '\0' && *auth != *path;
}

bool portal_url_host(const char *url, char *host, size_t n)
{
    size_t sl;
    const char *a, *p;
    if (!url_split(url, &sl, &a, &p)) return false;
    const char *at = NULL;
    for (const char *q = a; q < p; q++) if (*q == '@') at = q;
    if (at) a = at + 1;
    size_t len = (size_t)(p - a);
    if (len == 0 || len >= n) return false;
    memcpy(host, a, len);
    host[len] = '\0';
    return true;
}

static void host_noport(const char *host, char *out, size_t n)
{
    snprintf(out, n, "%s", host);
    char *c = strrchr(out, ':');
    if (c && !strchr(c, ']')) *c = '\0';          // IPv6 в скобках не трогаем
    for (char *q = out; *q; q++) *q = (char)tolower((unsigned char)*q);
}

// убрать "." и ".." из пути (до '?')
static void normalize_path(char *path)
{
    char *q = strchr(path, '?');
    char tail[512] = "";
    if (q) { snprintf(tail, sizeof tail, "%s", q); *q = '\0'; }
    char *out = malloc(strlen(path) + 2);
    if (!out) { if (q) strcat(path, tail); return; }
    size_t o = 0;
    const char *s = path;
    while (*s) {
        if (strncmp(s, "/./", 3) == 0) { s += 2; continue; }
        if (strcmp(s, "/.") == 0) { out[o++] = '/'; break; }
        if (strncmp(s, "/../", 4) == 0 || strcmp(s, "/..") == 0) {
            while (o > 0 && out[o - 1] != '/') o--;
            if (o > 0) o--;                        // убрать и сам предыдущий '/'
            if (s[3] == '\0') { out[o++] = '/'; break; }
            s += 3;
            continue;
        }
        out[o++] = *s++;
    }
    out[o] = '\0';
    snprintf(path, strlen(path) + 1 + strlen(tail), "%s", out);   // результат не длиннее исходного пути
    free(out);
    if (q) strcat(path, tail);
}

bool portal_url_resolve(const char *base, const char *ref, char *out, size_t n)
{
    char r[1024];
    snprintf(r, sizeof r, "%s", ref ? ref : "");
    trim_inplace(r);
    char *frag = strchr(r, '#');
    if (frag) *frag = '\0';
    size_t bsl;
    const char *bauth, *bpath;
    if (!url_split(base, &bsl, &bauth, &bpath)) return false;

    char tmp[1536];
    if (r[0] == '\0') {
        snprintf(tmp, sizeof tmp, "%s", base);
        char *f2 = strchr(tmp, '#'); if (f2) *f2 = '\0';
    } else if (isalpha((unsigned char)r[0])) {
        // есть ли схема: буквы, цифры, + - . и ':' раньше первого '/'
        const char *c = r;
        while (isalnum((unsigned char)*c) || *c == '+' || *c == '-' || *c == '.') c++;
        if (*c == ':') {
            if (strncasecmp(r, "http://", 7) != 0 && strncasecmp(r, "https://", 8) != 0) return false;   // javascript:, mailto:, tel: ...
            snprintf(tmp, sizeof tmp, "%s", r);
        } else goto relative;
    } else if (r[0] == '/' && r[1] == '/') {
        snprintf(tmp, sizeof tmp, "%.*s:%s", (int)bsl, base, r);
    } else if (r[0] == '/') {
        snprintf(tmp, sizeof tmp, "%.*s%s", (int)(bpath - base), base, r);
        goto norm;
    } else if (r[0] == '?') {
        const char *q = bpath;
        while (*q && *q != '?' && *q != '#') q++;
        snprintf(tmp, sizeof tmp, "%.*s%s", (int)(q - base), base, r);
    } else {
relative:;
        const char *q = bpath;
        while (*q && *q != '?' && *q != '#') q++;
        const char *slash = q;
        while (slash > bpath && slash[-1] != '/') slash--;
        if (slash == bpath) snprintf(tmp, sizeof tmp, "%.*s/%s", (int)(bpath - base), base, r);   // у базы пути нет
        else snprintf(tmp, sizeof tmp, "%.*s%s", (int)(slash - base), base, r);
norm:;
        size_t sl2;
        const char *a2, *p2;
        if (url_split(tmp, &sl2, &a2, &p2)) normalize_path((char *)p2);
    }
    if (strlen(tmp) >= n) return false;
    snprintf(out, n, "%s", tmp);
    return true;
}

// ---------- кодирование формы ----------
static void urlenc(sb_t *b, const char *s)
{
    static const char hex[] = "0123456789ABCDEF";
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') sb_put(b, (const char *)&c, 1);
        else if (c == ' ') sb_put(b, "+", 1);
        else { char t[3] = { '%', hex[c >> 4], hex[c & 15] }; sb_put(b, t, 3); }
    }
}

char *portal_form_encode(const portal_form_t *f, int submit_idx)
{
    sb_t b = { 0 };
    bool first = true;
    for (int i = 0; i < f->n; i++) {
        const portal_field_t *x = &f->f[i];
        if (S(x->name)[0] == '\0') continue;
        bool send;
        switch (x->type) {
        case PF_TEXT: case PF_PASSWORD: send = true; break;
        case PF_CHECK: case PF_HIDDEN:  send = x->checked; break;
        case PF_SUBMIT:                 send = (i == submit_idx); break;
        default:                        send = false; break;
        }
        if (!send) continue;
        if (!first) sb_put(&b, "&", 1);
        first = false;
        urlenc(&b, x->name);
        sb_put(&b, "=", 1);
        urlenc(&b, S(x->value));
    }
    return sb_take(&b);
}

bool portal_field_set(portal_form_t *f, int idx, const char *value)
{
    if (idx < 0 || idx >= f->n) return false;
    char *d = xdup(value);
    if (!d) return false;
    free(f->f[idx].value);
    f->f[idx].value = d;
    return true;
}

// ---------- HTML ----------
typedef struct { char name[24]; char *val; } attr_t;

static const char *attr_get(const attr_t *a, int n, const char *name)
{
    for (int i = 0; i < n; i++) if (strcmp(a[i].name, name) == 0) return a[i].val ? a[i].val : "";
    return NULL;
}
static bool attr_has(const attr_t *a, int n, const char *name) { return attr_get(a, n, name) != NULL; }
static void attrs_free(attr_t *a, int n) { for (int i = 0; i < n; i++) free(a[i].val); }

static void put_utf8(char **o, unsigned long cp)
{
    char *p = *o;
    if (cp < 0x80) *p++ = (char)cp;
    else if (cp < 0x800) { *p++ = (char)(0xC0 | (cp >> 6)); *p++ = (char)(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { *p++ = (char)(0xE0 | (cp >> 12)); *p++ = (char)(0x80 | ((cp >> 6) & 0x3F)); *p++ = (char)(0x80 | (cp & 0x3F)); }
    else { *p++ = (char)(0xF0 | (cp >> 18)); *p++ = (char)(0x80 | ((cp >> 12) & 0x3F)); *p++ = (char)(0x80 | ((cp >> 6) & 0x3F)); *p++ = (char)(0x80 | (cp & 0x3F)); }
    *o = p;
}

// &amp; &lt; &#39; &#x27; ... Результат не длиннее входа. malloc.
static char *decode_entities(const char *in, size_t n)
{
    static const struct { const char *name; const char *rep; } tab[] = {
        { "amp", "&" }, { "lt", "<" }, { "gt", ">" }, { "quot", "\"" }, { "apos", "'" }, { "nbsp", " " },
        { "laquo", "\xC2\xAB" }, { "raquo", "\xC2\xBB" }, { "mdash", "\xE2\x80\x94" }, { "ndash", "\xE2\x80\x93" },
        { "hellip", "\xE2\x80\xA6" }, { "copy", "\xC2\xA9" }, { "bull", "\xE2\x80\xA2" },
    };
    char *out = malloc(n + 1), *o = out;
    if (!out) return NULL;
    for (size_t i = 0; i < n;) {
        if (in[i] == '&') {
            size_t j = i + 1;
            while (j < n && j - i < 10 && in[j] != ';' && in[j] != '&' && !isspace((unsigned char)in[j])) j++;
            if (j < n && in[j] == ';' && j > i + 1) {
                if (in[i + 1] == '#') {
                    int hex = (in[i + 2] == 'x' || in[i + 2] == 'X');
                    char num[12];
                    size_t len = j - (i + 2 + hex);
                    if (len > 0 && len < sizeof num) {
                        memcpy(num, in + i + 2 + hex, len);
                        num[len] = '\0';
                        char *end;
                        unsigned long cp = strtoul(num, &end, hex ? 16 : 10);
                        if (*end == '\0' && cp > 0 && cp <= 0x10FFFF) { put_utf8(&o, cp == 0xA0 ? ' ' : cp); i = j + 1; continue; }
                    }
                } else {
                    bool hit = false;
                    for (size_t t = 0; t < sizeof tab / sizeof tab[0]; t++)
                        if (strlen(tab[t].name) == j - i - 1 && strncmp(in + i + 1, tab[t].name, j - i - 1) == 0) {
                            size_t rl = strlen(tab[t].rep);
                            memcpy(o, tab[t].rep, rl);
                            o += rl;
                            hit = true;
                            break;
                        }
                    if (hit) { i = j + 1; continue; }
                }
            }
        }
        *o++ = in[i++];
    }
    *o = '\0';
    return out;
}

// конец тега: '>' вне кавычек
static const char *tag_end(const char *p)
{
    char q = 0;
    for (; *p; p++) {
        if (q) { if (*p == q) q = 0; }
        else if (*p == '"' || *p == '\'') q = *p;
        else if (*p == '>') return p;
    }
    return NULL;
}

static int parse_attrs(const char *a, const char *end, attr_t *at)
{
    int n = 0;
    while (a < end) {
        while (a < end && (isspace((unsigned char)*a) || *a == '/')) a++;
        if (a >= end) break;
        char name[24];
        size_t k = 0;
        while (a < end && !isspace((unsigned char)*a) && *a != '=' && *a != '/') {   // '>' внутри кавычек тоже часть имени: так указатель всегда сдвигается
            if (k + 1 < sizeof name) name[k++] = (char)tolower((unsigned char)*a);
            a++;
        }
        name[k] = '\0';
        while (a < end && isspace((unsigned char)*a)) a++;
        char *val = NULL;
        if (a < end && *a == '=') {
            a++;
            while (a < end && isspace((unsigned char)*a)) a++;
            if (a < end && (*a == '"' || *a == '\'')) {
                char q = *a++;
                const char *s = a;
                while (a < end && *a != q) a++;
                val = decode_entities(s, (size_t)(a - s));
                if (a < end) a++;
            } else {
                const char *s = a;
                while (a < end && !isspace((unsigned char)*a)) a++;
                val = decode_entities(s, (size_t)(a - s));
            }
        }
        if (k > 0 && n < ATTR_MAX) { memcpy(at[n].name, name, k + 1); at[n].val = val ? val : xdup(""); n++; }
        else free(val);
    }
    return n;
}

// поиск без учёта регистра
static const char *ci_find(const char *h, const char *needle)
{
    size_t nl = strlen(needle);
    for (; *h; h++) if (strncasecmp(h, needle, nl) == 0) return h;
    return NULL;
}

static bool style_hides(const char *style)
{
    if (!style) return false;
    char b[96];
    size_t k = 0;
    for (const char *p = style; *p && k + 1 < sizeof b; p++) if (!isspace((unsigned char)*p)) b[k++] = (char)tolower((unsigned char)*p);
    b[k] = '\0';
    return strstr(b, "display:none") || strstr(b, "visibility:hidden");
}

// В скрипте ищем простое перенаправление: location.href = "...", location.replace("...") и т.п.
static void scan_js_redirect(const char *s, size_t n, char *out, size_t on)
{
    if (out[0]) return;
    char *buf = xndup(s, n);
    if (!buf) return;
    for (const char *p = buf; (p = strstr(p, "location")); p += 8) {
        const char *q = p + 8;
        if (strncmp(q, ".href", 5) == 0) q += 5;
        else if (strncmp(q, ".replace", 8) == 0) q += 8;
        else if (strncmp(q, ".assign", 7) == 0) q += 7;
        while (isspace((unsigned char)*q)) q++;
        if (*q == '=' && q[1] != '=') q++;
        else if (*q == '(') q++;
        else continue;
        while (isspace((unsigned char)*q)) q++;
        if (*q != '"' && *q != '\'') continue;
        char quote = *q++;
        const char *e = q;
        while (*e && *e != quote && *e != '\n' && *e != '\\') e++;
        if (*e != quote || e == q || (size_t)(e - q) >= on) continue;
        const char *after = e + 1;
        while (isspace((unsigned char)*after)) after++;
        if (*after == '+') continue;                  // склейка строки: адрес не целиком
        memcpy(out, q, (size_t)(e - q));
        out[e - q] = '\0';
        break;
    }
    free(buf);
}

typedef struct {
    portal_form_t f;
    char *ids[PORTAL_FIELDS_MAX];
    bool  radio[PORTAL_FIELDS_MAX];
    bool  strong[PORTAL_FIELDS_MAX];      // подпись взята из <label> (её не перебивает placeholder)
    sb_t  text;
} pform_t;

typedef struct {
    pform_t *forms[FORMS_MAX];
    int      nforms;
    pform_t *cur;
    char     base[512];
    sb_t     title, page_text;
    bool     in_title;
    // <label>
    bool     label_open;
    sb_t     label_txt;
    char    *label_for;
    int      label_field;
    struct { char *id; char *text; } lmap[LABELS_MAX];
    int      nlmap;
    // <select>/<option>
    int      sel_idx;
    bool     sel_first_done, opt_open, opt_sel;
    char    *opt_val;
    sb_t     opt_txt;
    // <button>
    bool     btn_open;
    int      btn_idx;
    char    *btn_val;
    sb_t     btn_txt;
    char     meta_next[512], js_next[512];
} ps_t;

static int add_field(pform_t *pf, portal_ftype_t t, const char *name, const char *value, const char *label, const char *id)
{
    if (pf->f.n >= PORTAL_FIELDS_MAX) return -1;
    int i = pf->f.n++;
    portal_field_t *x = &pf->f.f[i];
    x->type = t;
    x->name = xdup(name);
    x->value = xdup(value);
    x->label = xdup(label);
    x->checked = true;
    pf->ids[i] = (id && *id) ? xdup(id) : NULL;
    return i;
}

static void set_str(char **dst, const char *v) { char *d = xdup(v); if (d) { free(*dst); *dst = d; } }

static void on_input(ps_t *ps, const attr_t *a, int na)
{
    pform_t *pf = ps->cur;
    if (!pf || attr_has(a, na, "disabled")) return;
    char type[16];
    snprintf(type, sizeof type, "%s", attr_get(a, na, "type") ? attr_get(a, na, "type") : "text");
    for (char *q = type; *q; q++) *q = (char)tolower((unsigned char)*q);
    const char *name = S(attr_get(a, na, "name")), *value = attr_get(a, na, "value");
    const char *id = attr_get(a, na, "id");
    const char *lab = attr_get(a, na, "aria-label");
    if (!lab || !*lab) lab = attr_get(a, na, "placeholder");
    if (!lab || !*lab) lab = attr_get(a, na, "title");
    if (!lab || !*lab) lab = name;
    bool css_hidden = attr_has(a, na, "hidden") || style_hides(attr_get(a, na, "style"));
    int idx = -1;

    if (strcmp(type, "hidden") == 0) {
        idx = add_field(pf, PF_HIDDEN, name, S(value), "", id);
    } else if (strcmp(type, "submit") == 0 || strcmp(type, "image") == 0) {
        if (css_hidden) return;
        const char *shown = value && *value ? value : attr_get(a, na, "alt");
        idx = add_field(pf, PF_SUBMIT, name, S(value), shown && *shown ? shown : "Отправить", id);
    } else if (strcmp(type, "button") == 0 || strcmp(type, "reset") == 0 || strcmp(type, "file") == 0) {
        return;                                                     // кнопки со скриптом и выбор файла: не поддерживаем
    } else if (strcmp(type, "checkbox") == 0) {
        idx = add_field(pf, css_hidden ? PF_HIDDEN : PF_CHECK, name, value ? value : "on", lab, id);
        if (idx >= 0) pf->f.f[idx].checked = attr_has(a, na, "checked");
    } else if (strcmp(type, "radio") == 0) {
        int j = -1;
        for (int k = 0; k < pf->f.n; k++) if (pf->radio[k] && strcmp(S(pf->f.f[k].name), name) == 0) j = k;
        bool chk = attr_has(a, na, "checked");
        if (j < 0) {
            idx = add_field(pf, PF_HIDDEN, name, value ? value : "on", "", NULL);
            if (idx >= 0) { pf->radio[idx] = true; pf->f.f[idx].checked = chk; }
        } else if (chk) {
            set_str(&pf->f.f[j].value, value ? value : "on");
            pf->f.f[j].checked = true;
        }
        return;
    } else if (strcmp(type, "password") == 0) {
        idx = add_field(pf, css_hidden ? PF_HIDDEN : PF_PASSWORD, name, S(value), lab, id);
    } else {                                                        // text, tel, email, number, search, url, date...
        bool ro = attr_has(a, na, "readonly");
        idx = add_field(pf, (css_hidden || ro) ? PF_HIDDEN : PF_TEXT, name, S(value), lab, id);
    }
    if (idx >= 0 && ps->label_open && pf->f.f[idx].type != PF_HIDDEN && pf->f.f[idx].type != PF_SUBMIT) ps->label_field = idx;
}

static void finish_option(ps_t *ps)
{
    if (!ps->opt_open) return;
    ps->opt_open = false;
    if (ps->cur && ps->sel_idx >= 0 && ps->sel_idx < ps->cur->f.n && (!ps->sel_first_done || ps->opt_sel)) {
        const char *v = ps->opt_val;
        if (!v) { char *t = xdup(sb_str(&ps->opt_txt)); if (t) { trim_inplace(t); set_str(&ps->cur->f.f[ps->sel_idx].value, t); free(t); } }
        else set_str(&ps->cur->f.f[ps->sel_idx].value, v);
    }
    ps->sel_first_done = true;
    free(ps->opt_val);
    ps->opt_val = NULL;
    sb_reset(&ps->opt_txt);
}

static void finish_label(ps_t *ps)
{
    if (!ps->label_open) return;
    ps->label_open = false;
    char *t = xdup(sb_str(&ps->label_txt));
    if (t) {
        trim_inplace(t);
        if (*t) {
            if (ps->label_for && *ps->label_for && ps->nlmap < LABELS_MAX) {
                ps->lmap[ps->nlmap].id = xdup(ps->label_for);
                ps->lmap[ps->nlmap].text = xdup(t);
                ps->nlmap++;
            } else if (ps->cur && ps->label_field >= 0 && ps->label_field < ps->cur->f.n) {
                set_str(&ps->cur->f.f[ps->label_field].label, t);
                ps->cur->strong[ps->label_field] = true;
            }
        }
        free(t);
    }
    free(ps->label_for);
    ps->label_for = NULL;
    ps->label_field = -1;
    sb_reset(&ps->label_txt);
}

static void finish_button(ps_t *ps)
{
    if (!ps->btn_open) return;
    ps->btn_open = false;
    if (ps->cur && ps->btn_idx >= 0 && ps->btn_idx < ps->cur->f.n) {
        char *t = xdup(sb_str(&ps->btn_txt));
        if (t) {
            trim_inplace(t);
            set_str(&ps->cur->f.f[ps->btn_idx].label, *t ? t : (ps->btn_val && *ps->btn_val ? ps->btn_val : "Отправить"));
            free(t);
        }
    }
    free(ps->btn_val);
    ps->btn_val = NULL;
    ps->btn_idx = -1;
    sb_reset(&ps->btn_txt);
}

static void pform_free(pform_t *pf)
{
    if (!pf) return;
    for (int i = 0; i < pf->f.n; i++) { free(pf->f.f[i].name); free(pf->f.f[i].value); free(pf->f.f[i].label); free(pf->ids[i]); }
    free(pf->f.action);
    free(pf->f.text);
    sb_free(&pf->text);
    free(pf);
}

static int form_score(const pform_t *pf)
{
    int vis = 0, subs = 0, pw = 0;
    for (int i = 0; i < pf->f.n; i++) {
        portal_ftype_t t = pf->f.f[i].type;
        if (t == PF_TEXT || t == PF_CHECK) vis++;
        else if (t == PF_PASSWORD) { vis++; pw++; }
        else if (t == PF_SUBMIT) subs++;
    }
    if (vis == 0 && subs == 0) return 0;
    return pw * 10 + vis * 2 + (subs ? 1 : 0);
}

bool portal_parse(const char *html, const char *base_url, portal_page_t *out)
{
    memset(out, 0, sizeof *out);
    ps_t *ps = calloc(1, sizeof *ps);
    if (!ps) return false;
    snprintf(ps->base, sizeof ps->base, "%s", base_url ? base_url : "");
    ps->sel_idx = -1; ps->label_field = -1; ps->btn_idx = -1;

    const char *p = html ? html : "";
    while (*p) {
        if (*p != '<') {
            const char *e = strchr(p, '<');
            size_t n = e ? (size_t)(e - p) : strlen(p);
            char *t = decode_entities(p, n);
            if (t) {
                size_t tl = strlen(t);
                if (ps->in_title) text_add(&ps->title, t, tl, sizeof out->title - 4);
                else if (ps->opt_open) text_add(&ps->opt_txt, t, tl, 200);
                else if (ps->btn_open) text_add(&ps->btn_txt, t, tl, 100);
                else if (ps->label_open) text_add(&ps->label_txt, t, tl, 200);
                else {
                    text_add(&ps->page_text, t, tl, sizeof out->text - 4);
                    if (ps->cur) text_add(&ps->cur->text, t, tl, 400);
                }
                free(t);
            }
            p += n;
            continue;
        }
        if (strncmp(p, "<!--", 4) == 0) { const char *e = strstr(p + 4, "-->"); if (!e) break; p = e + 3; continue; }
        if (p[1] == '!' || p[1] == '?') { const char *e = strchr(p, '>'); if (!e) break; p = e + 1; continue; }
        bool closing = p[1] == '/';
        const char *nm = p + 1 + (closing ? 1 : 0);
        if (!isalpha((unsigned char)*nm)) {                              // одинокий '<' в тексте
            text_add(&ps->page_text, "<", 1, sizeof out->text - 4);
            p++;
            continue;
        }
        char tag[16];
        size_t k = 0;
        const char *q = nm;
        while (isalnum((unsigned char)*q) || *q == '-' || *q == ':') { if (k + 1 < sizeof tag) tag[k++] = (char)tolower((unsigned char)*q); q++; }
        tag[k] = '\0';
        const char *te = tag_end(q);
        if (!te) break;                                                  // оборванный тег в конце страницы

        if (closing) {
            if (!strcmp(tag, "form")) { finish_option(ps); finish_button(ps); finish_label(ps); ps->cur = NULL; ps->sel_idx = -1; }
            else if (!strcmp(tag, "title")) ps->in_title = false;
            else if (!strcmp(tag, "label")) finish_label(ps);
            else if (!strcmp(tag, "option")) finish_option(ps);
            else if (!strcmp(tag, "select")) { finish_option(ps); ps->sel_idx = -1; ps->sel_first_done = false; }
            else if (!strcmp(tag, "button")) finish_button(ps);
            else { text_add(&ps->page_text, " ", 1, sizeof out->text - 4); if (ps->cur) text_add(&ps->cur->text, " ", 1, 400); }
            p = te + 1;
            continue;
        }

        attr_t at[ATTR_MAX];
        int na = parse_attrs(q, te, at);
        p = te + 1;

        if (!strcmp(tag, "script") || !strcmp(tag, "style")) {
            const char *close = ci_find(p, !strcmp(tag, "script") ? "</script" : "</style");
            size_t clen = close ? (size_t)(close - p) : strlen(p);
            if (!strcmp(tag, "script")) scan_js_redirect(p, clen, ps->js_next, sizeof ps->js_next);
            p += clen;
            if (close) { const char *e = strchr(p, '>'); p = e ? e + 1 : p + strlen(p); }
        } else if (!strcmp(tag, "title")) {
            ps->in_title = true;
        } else if (!strcmp(tag, "meta")) {
            const char *he = attr_get(at, na, "http-equiv"), *ct = attr_get(at, na, "content");
            if (he && ct && strcasecmp(he, "refresh") == 0) {
                const char *u = ci_find(ct, "url=");
                if (u) {
                    char tmp[512];
                    snprintf(tmp, sizeof tmp, "%s", u + 4);
                    trim_inplace(tmp);
                    size_t tl = strlen(tmp);
                    if (tl >= 2 && (tmp[0] == '\'' || tmp[0] == '"') && tmp[tl - 1] == tmp[0]) { memmove(tmp, tmp + 1, tl - 2); tmp[tl - 2] = '\0'; }
                    portal_url_resolve(ps->base, tmp, ps->meta_next, sizeof ps->meta_next);
                }
            }
        } else if (!strcmp(tag, "form")) {
            finish_option(ps); finish_button(ps); finish_label(ps);
            ps->cur = NULL;
            ps->sel_idx = -1;
            if (ps->nforms < FORMS_MAX) {
                pform_t *pf = calloc(1, sizeof *pf);
                if (pf) {
                    char act[512];
                    if (!portal_url_resolve(ps->base, S(attr_get(at, na, "action")), act, sizeof act)) snprintf(act, sizeof act, "%s", ps->base);
                    pf->f.action = xdup(act);
                    const char *m = attr_get(at, na, "method");
                    pf->f.post = m && strcasecmp(m, "post") == 0;
                    ps->forms[ps->nforms++] = pf;
                    ps->cur = pf;
                }
            }
        } else if (!strcmp(tag, "label")) {
            finish_label(ps);
            ps->label_open = true;
            ps->label_for = xdup(S(attr_get(at, na, "for")));
            ps->label_field = -1;
            sb_reset(&ps->label_txt);
        } else if (!strcmp(tag, "input")) {
            on_input(ps, at, na);
        } else if (!strcmp(tag, "textarea")) {
            const char *close = ci_find(p, "</textarea");
            size_t clen = close ? (size_t)(close - p) : strlen(p);
            if (ps->cur && !attr_has(at, na, "disabled")) {
                char *v = decode_entities(p, clen);
                const char *name = S(attr_get(at, na, "name"));
                const char *lab = attr_get(at, na, "placeholder");
                bool hid = attr_has(at, na, "hidden") || style_hides(attr_get(at, na, "style")) || attr_has(at, na, "readonly");
                int idx = add_field(ps->cur, hid ? PF_HIDDEN : PF_TEXT, name, v ? v : "", lab && *lab ? lab : name, attr_get(at, na, "id"));
                if (idx >= 0 && ps->label_open && !hid) ps->label_field = idx;
                free(v);
            }
            p += clen;
            if (close) { const char *e = strchr(p, '>'); p = e ? e + 1 : p + strlen(p); }
        } else if (!strcmp(tag, "select")) {
            finish_option(ps);
            ps->sel_idx = -1;
            ps->sel_first_done = false;
            if (ps->cur && !attr_has(at, na, "disabled"))
                ps->sel_idx = add_field(ps->cur, PF_HIDDEN, S(attr_get(at, na, "name")), "", "", NULL);
        } else if (!strcmp(tag, "option")) {
            finish_option(ps);
            if (ps->sel_idx >= 0) {
                ps->opt_open = true;
                ps->opt_sel = attr_has(at, na, "selected");
                const char *v = attr_get(at, na, "value");
                ps->opt_val = v ? xdup(v) : NULL;
                sb_reset(&ps->opt_txt);
            }
        } else if (!strcmp(tag, "button")) {
            finish_button(ps);
            const char *t = attr_get(at, na, "type");
            bool submit = !t || !*t || strcasecmp(t, "submit") == 0;
            bool css_hidden = attr_has(at, na, "hidden") || style_hides(attr_get(at, na, "style"));
            ps->btn_open = true;                                           // собираем текст кнопки, даже если сама она не нужна
            sb_reset(&ps->btn_txt);
            ps->btn_val = xdup(S(attr_get(at, na, "value")));
            ps->btn_idx = -1;
            if (ps->cur && submit && !css_hidden && !attr_has(at, na, "disabled"))
                ps->btn_idx = add_field(ps->cur, PF_SUBMIT, S(attr_get(at, na, "name")), S(attr_get(at, na, "value")), "Отправить", attr_get(at, na, "id"));
        } else {
            text_add(&ps->page_text, " ", 1, sizeof out->text - 4);            // границы блоков = пробел между словами
            if (ps->cur) text_add(&ps->cur->text, " ", 1, 400);
        }
        attrs_free(at, na);
    }
    finish_option(ps); finish_button(ps); finish_label(ps);

    // подписи <label for=...> по id полей
    for (int fi = 0; fi < ps->nforms; fi++) {
        pform_t *pf = ps->forms[fi];
        for (int i = 0; i < pf->f.n; i++) {
            if (!pf->ids[i]) continue;
            for (int m = 0; m < ps->nlmap; m++)
                if (ps->lmap[m].id && ps->lmap[m].text && strcmp(ps->lmap[m].id, pf->ids[i]) == 0) {
                    set_str(&pf->f.f[i].label, ps->lmap[m].text);
                    pf->strong[i] = true;
                    break;
                }
        }
    }
    // подпись по умолчанию: имя поля
    for (int fi = 0; fi < ps->nforms; fi++) {
        pform_t *pf = ps->forms[fi];
        for (int i = 0; i < pf->f.n; i++)
            if (S(pf->f.f[i].label)[0] == '\0' && pf->f.f[i].type != PF_HIDDEN)
                set_str(&pf->f.f[i].label, S(pf->f.f[i].name)[0] ? pf->f.f[i].name : (pf->f.f[i].type == PF_SUBMIT ? "Отправить" : "Поле"));
    }

    // выбираем форму входа: с паролем, потом с большим числом видимых полей
    int best = -1, best_score = 0;
    for (int fi = 0; fi < ps->nforms; fi++) {
        int sc = form_score(ps->forms[fi]);
        if (sc > best_score) { best = fi; best_score = sc; }
    }
    if (best >= 0) {
        pform_t *pf = ps->forms[best];
        out->has_form = true;
        out->form = pf->f;
        out->form.text = sb_take(&pf->text);
        for (int i = 0; i < pf->f.n; i++) { free(pf->ids[i]); pf->ids[i] = NULL; }
        memset(&pf->f, 0, sizeof pf->f);                                   // поля переехали в out
    }
    snprintf(out->title, sizeof out->title, "%s", sb_str(&ps->title));
    trim_inplace(out->title);
    snprintf(out->text, sizeof out->text, "%s", sb_str(&ps->page_text));
    trim_inplace(out->text);
    snprintf(out->next_url, sizeof out->next_url, "%s", ps->meta_next[0] ? ps->meta_next : "");
    if (!out->next_url[0] && ps->js_next[0]) {
        char tmp[512];
        if (portal_url_resolve(ps->base, ps->js_next, tmp, sizeof tmp)) snprintf(out->next_url, sizeof out->next_url, "%s", tmp);
    }

    bool has = out->has_form;
    for (int fi = 0; fi < ps->nforms; fi++) pform_free(ps->forms[fi]);
    for (int m = 0; m < ps->nlmap; m++) { free(ps->lmap[m].id); free(ps->lmap[m].text); }
    sb_free(&ps->title); sb_free(&ps->page_text); sb_free(&ps->label_txt); sb_free(&ps->opt_txt); sb_free(&ps->btn_txt);
    free(ps->label_for); free(ps->opt_val); free(ps->btn_val);
    free(ps);
    return has;
}

void portal_page_free(portal_page_t *pg)
{
    if (!pg) return;
    for (int i = 0; i < pg->form.n; i++) { free(pg->form.f[i].name); free(pg->form.f[i].value); free(pg->form.f[i].label); }
    free(pg->form.action);
    free(pg->form.text);
    memset(pg, 0, sizeof *pg);
}

// ---------- куки ----------
typedef struct { char domain[128]; char name[64]; char value[512]; bool host_only, secure; } cookie_t;

struct portal {
    cookie_t jar[COOKIES_MAX];
    int      njar;
    char     url[512];                 // адрес последней загруженной страницы
    portal_page_t page;
};

static void jar_delete(portal_t *p, int i)
{
    memmove(&p->jar[i], &p->jar[i + 1], (size_t)(p->njar - i - 1) * sizeof p->jar[0]);
    p->njar--;
}

// Set-Cookie: имя=значение; Domain=...; Max-Age=...; Secure ... (по одному на строку)
static void jar_store(portal_t *p, const char *req_url, const char *lines)
{
    char host[128], hn[128];
    if (!portal_url_host(req_url, host, sizeof host)) return;
    host_noport(host, hn, sizeof hn);
    char *copy = xdup(lines), *save = NULL;
    if (!copy) return;
    for (char *ln = strtok_r(copy, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
        cookie_t c;
        memset(&c, 0, sizeof c);
        c.host_only = true;
        snprintf(c.domain, sizeof c.domain, "%s", hn);
        bool del = false;
        char *attrs = strchr(ln, ';');
        if (attrs) *attrs++ = '\0';
        char *eq = strchr(ln, '=');
        if (!eq) continue;
        *eq = '\0';
        char *nm = ln;
        trim_inplace(nm);
        trim_inplace(eq + 1);
        if (!*nm) continue;
        snprintf(c.name, sizeof c.name, "%s", nm);
        snprintf(c.value, sizeof c.value, "%s", eq + 1);
        bool bad = false;
        char *as = NULL;
        for (char *a = attrs ? strtok_r(attrs, ";", &as) : NULL; a; a = strtok_r(NULL, ";", &as)) {
            trim_inplace(a);
            if (strncasecmp(a, "domain=", 7) == 0) {
                const char *d = a + 7;
                if (*d == '.') d++;
                char dl[128];
                snprintf(dl, sizeof dl, "%s", d);
                for (char *q = dl; *q; q++) *q = (char)tolower((unsigned char)*q);
                size_t dn = strlen(dl), hl = strlen(hn);
                // домен куки должен быть самим хостом или его родителем, чужой домен не принимаем
                if (dn > 0 && (strcmp(dl, hn) == 0 || (hl > dn && hn[hl - dn - 1] == '.' && strcmp(hn + hl - dn, dl) == 0))) {
                    snprintf(c.domain, sizeof c.domain, "%s", dl);
                    c.host_only = false;
                } else bad = true;
            } else if (strncasecmp(a, "max-age=", 8) == 0) {
                if (atol(a + 8) <= 0) del = true;
            } else if (strncasecmp(a, "expires=", 8) == 0) {
                if (strstr(a + 8, "1970") || strstr(a + 8, "1969")) del = true;   // дата в прошлом: так сервер удаляет куку
            } else if (strcasecmp(a, "secure") == 0) c.secure = true;
        }
        if (bad) continue;
        int at = -1;
        for (int i = 0; i < p->njar; i++) if (!strcmp(p->jar[i].domain, c.domain) && !strcmp(p->jar[i].name, c.name)) at = i;
        if (del) { if (at >= 0) jar_delete(p, at); continue; }
        if (at < 0) {
            if (p->njar == COOKIES_MAX) jar_delete(p, 0);
            at = p->njar++;
        }
        p->jar[at] = c;
    }
    free(copy);
}

static void jar_header(const portal_t *p, const char *req_url, char *out, size_t n)
{
    out[0] = '\0';
    char host[128], hn[128];
    if (!portal_url_host(req_url, host, sizeof host)) return;
    host_noport(host, hn, sizeof hn);
    bool https = strncasecmp(req_url, "https://", 8) == 0;
    size_t o = 0;
    for (int i = 0; i < p->njar; i++) {
        const cookie_t *c = &p->jar[i];
        size_t dn = strlen(c->domain), hl = strlen(hn);
        bool match = strcmp(c->domain, hn) == 0 || (!c->host_only && hl > dn && hn[hl - dn - 1] == '.' && strcmp(hn + hl - dn, c->domain) == 0);
        if (!match || (c->secure && !https)) continue;
        int w = snprintf(out + o, n - o, "%s%s=%s", o ? "; " : "", c->name, c->value);
        if (w < 0 || (size_t)w >= n - o) { out[o] = '\0'; break; }
        o += (size_t)w;
    }
}

// ---------- загрузка страниц ----------
static bool is_redirect(int st) { return st == 301 || st == 302 || st == 303 || st == 307 || st == 308; }

#define URL_MAX 512            // длина адреса в fetch (cur, ref, next)
#define HDR_MAX 3072
#define COOKIE_HDR_MAX 1400

static void build_headers(const portal_t *p, const char *url, const char *referer, bool post, char *out, size_t n)
{
    size_t o = (size_t)snprintf(out, n, "%s\nAccept: text/html,application/xhtml+xml,*/*;q=0.8\nAccept-Language: ru,en;q=0.8\n", UA);
    if (o >= n) { out[n - 1] = '\0'; return; }
    if (referer && *referer) {
        o += (size_t)snprintf(out + o, n - o, "Referer: %s\n", referer);
        if (post) {
            size_t sl;
            const char *a, *pa;
            if (url_split(referer, &sl, &a, &pa) && o < n)
                o += (size_t)snprintf(out + o, n - o, "Origin: %.*s\n", (int)(pa - referer), referer);
        }
    }
    char *ck = malloc(COOKIE_HDR_MAX);                   // в куче: TLS и так занимает много места в стеке задачи LVGL
    if (!ck) return;
    jar_header(p, url, ck, COOKIE_HDR_MAX);
    if (ck[0] && o < n) snprintf(out + o, n - o, "Cookie: %s\n", ck);
    free(ck);
}

static portal_res_t fetch_loop(portal_t *p, char *cur, char *ref, char *next, char *hdr, bool post, char *pbody, bool probe, char *err, size_t errn);

// Загружает страницу с редиректами и разбирает её в p->page.
static portal_res_t fetch(portal_t *p, const char *method, const char *url, const char *body, const char *referer, bool probe, char *err, size_t errn)
{
    char cur[512], ref[512], next[512];
    snprintf(cur, sizeof cur, "%s", url);
    snprintf(ref, sizeof ref, "%s", referer ? referer : "");
    bool post = strcmp(method, "POST") == 0;
    char *pbody = (post && body) ? xdup(body) : NULL;
    char *hdr = malloc(HDR_MAX);
    if (!hdr) { free(pbody); snprintf(err, errn, "Не хватает памяти"); return PORTAL_ERROR; }
    portal_res_t res = fetch_loop(p, cur, ref, next, hdr, post, pbody, probe, err, errn);
    free(hdr);
    return res;
}

static portal_res_t fetch_loop(portal_t *p, char *cur, char *ref, char *next, char *hdr, bool post, char *pbody, bool probe, char *err, size_t errn)
{
    for (int hop = 0; hop <= REDIR_MAX; hop++) {
        build_headers(p, cur, ref, post, hdr, HDR_MAX);
        net_http_t r;
        if (!net_http(post ? "POST" : "GET", cur, hdr, pbody, PORTAL_PAGE_MAX, PAGE_TIMEOUT_S, &r, err, errn)) {
            free(pbody);
            return PORTAL_ERROR;
        }
        if (r.cookies[0]) jar_store(p, cur, r.cookies);

        if (probe && hop == 0 && r.status == 204) { net_http_free(&r); free(pbody); return PORTAL_ONLINE; }

        if (is_redirect(r.status) && r.location[0]) {
            bool ok = portal_url_resolve(cur, r.location, next, URL_MAX);
            int st = r.status;
            net_http_free(&r);
            if (!ok) { snprintf(err, errn, "Портал перенаправил на неподдерживаемый адрес"); free(pbody); return PORTAL_ERROR; }
            if (st == 301 || st == 302 || st == 303) { post = false; free(pbody); pbody = NULL; }   // как в браузере: после POST идём GET
            snprintf(ref, URL_MAX, "%s", cur);
            snprintf(cur, URL_MAX, "%s", next);
            continue;
        }
        // Разбираем ответ и при ошибочном статусе: порталы отдают форму входа и с 511, 401, 403
        portal_page_t np;
        portal_parse(r.body ? r.body : "", cur, &np);
        if (r.status >= 400 && !np.has_form) {
            snprintf(err, errn, "Портал ответил: HTTP %d", r.status);
            portal_page_free(&np);
            net_http_free(&r);
            free(pbody);
            return PORTAL_ERROR;
        }
        portal_page_free(&p->page);
        p->page = np;                                                            // владение полями переходит к сессии
        snprintf(p->url, sizeof p->url, "%s", cur);
        net_http_free(&r);

        if (!p->page.has_form && p->page.next_url[0] && hop < REDIR_MAX) {          // <meta refresh> или location в скрипте
            snprintf(ref, URL_MAX, "%s", cur);
            snprintf(cur, URL_MAX, "%s", p->page.next_url);
            post = false;
            free(pbody);
            pbody = NULL;
            continue;
        }
        free(pbody);
        return p->page.has_form ? PORTAL_FORM : PORTAL_NOFORM;
    }
    free(pbody);
    snprintf(err, errn, "Слишком много перенаправлений");
    return PORTAL_ERROR;
}

static bool check_online(void)
{
    net_http_t r;
    char e[96];
    char hdr[160];
    snprintf(hdr, sizeof hdr, "%s", UA);
    bool ok = net_http("GET", probe_url(), hdr, NULL, 4096, PROBE_TIMEOUT_S, &r, e, sizeof e);
    bool online = ok && r.status == 204;
    net_http_free(&r);
    return online;
}

portal_t *portal_new(void) { return calloc(1, sizeof(portal_t)); }

void portal_free(portal_t *p)
{
    if (!p) return;
    portal_page_free(&p->page);
    free(p);
}

portal_res_t portal_start(portal_t *p, char *err, size_t errn)
{
    err[0] = '\0';
    portal_page_free(&p->page);
    p->url[0] = '\0';
    p->njar = 0;
    return fetch(p, "GET", probe_url(), NULL, NULL, true, err, errn);
}

portal_res_t portal_submit(portal_t *p, int submit_idx, char *err, size_t errn)
{
    err[0] = '\0';
    if (!p->page.has_form) { snprintf(err, errn, "Нет формы для отправки"); return PORTAL_ERROR; }
    portal_form_t *f = &p->page.form;
    char *body = portal_form_encode(f, submit_idx);
    if (!body) { snprintf(err, errn, "Не хватает памяти"); return PORTAL_ERROR; }
    char action[512], referer[512];
    snprintf(action, sizeof action, "%s", S(f->action));
    snprintf(referer, sizeof referer, "%s", p->url);
    bool post = f->post;
    char *url = NULL;
    if (!post) {                                        // GET: поля идут в запрос, прежний запрос в адресе заменяется
        char *q = strchr(action, '?');
        if (q) *q = '\0';
        size_t un = strlen(action) + strlen(body) + 2;
        url = malloc(un);
        if (!url) { free(body); snprintf(err, errn, "Не хватает памяти"); return PORTAL_ERROR; }
        snprintf(url, un, "%s?%s", action, body);
        if (un > 511) { free(url); free(body); snprintf(err, errn, "Слишком длинный запрос"); return PORTAL_ERROR; }   // cur[] в fetch на 512 байт
    }
    // fetch разбирает ответ в p->page и освобождает прежнюю страницу: копии action/referer уже сделаны выше
    portal_res_t res = fetch(p, post ? "POST" : "GET", post ? action : url, post ? body : NULL, referer, false, err, errn);
    free(url);
    free(body);
    if (res == PORTAL_ERROR) return res;
    if (check_online()) return PORTAL_ONLINE;
    return res;
}

portal_form_t *portal_form(portal_t *p) { return p->page.has_form ? &p->page.form : NULL; }
const portal_page_t *portal_page(const portal_t *p) { return &p->page; }
const char *portal_url(const portal_t *p) { return p->url; }
