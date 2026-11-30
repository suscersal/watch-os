#include "timesync_parse.h"
#include "cJSON.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define EPOCH_MIN 1500000000LL     // как в clock.c: всё раньше 2017 года считаем неверным

// "+03:00" / "-0430" / "+03" / "Z" -> минуты. Часовые пояса мира лежат в -12:00..+14:00.
static bool parse_offset(const char *s, int *out)
{
    if (!s || !*s) return false;
    if (strcmp(s, "Z") == 0) { *out = 0; return true; }
    int sign = (*s == '-') ? -1 : (*s == '+') ? 1 : 0;
    if (!sign) return false;
    s++;
    if (!isdigit((unsigned char)s[0]) || !isdigit((unsigned char)s[1])) return false;
    int h = (s[0] - '0') * 10 + (s[1] - '0'), m = 0;
    s += 2;
    if (*s == ':') s++;
    if (isdigit((unsigned char)s[0]) && isdigit((unsigned char)s[1])) m = (s[0] - '0') * 10 + (s[1] - '0');
    if (h > 14 || m > 59) return false;
    int v = sign * (h * 60 + m);
    if (v < -12 * 60 || v > 14 * 60) return false;
    *out = v;
    return true;
}

bool timesync_parse(const char *json, int64_t *unix_s, int *tz_min)
{
    if (!json) return false;
    cJSON *root = cJSON_Parse(json);
    if (!root) return false;
    bool ok = false;
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(root, "unixtime");
    const cJSON *o = cJSON_GetObjectItemCaseSensitive(root, "utc_offset");
    int off = 0;
    if (cJSON_IsNumber(t) && t->valuedouble >= (double)EPOCH_MIN &&
        cJSON_IsString(o) && parse_offset(o->valuestring, &off)) {
        *unix_s = (int64_t)t->valuedouble;
        *tz_min = off;
        ok = true;
    }
    cJSON_Delete(root);
    return ok;
}
