#include "notes.h"
#include "fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_dir[96] = "data/notes";

void notes_init(const char *dir)
{
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    char tmp[96];
    snprintf(tmp, sizeof tmp, "%s", g_dir);
    for (char *p = tmp + 1; *p; p++) if (*p == '/') { *p = '\0'; fs_mkdir(tmp); *p = '/'; }
    fs_mkdir(g_dir);
}

void notes_tmp_path(char *out, size_t n) { snprintf(out, n, "%s/incoming.tmp", g_dir); }

typedef struct { char (*names)[24]; int n, max; } scan_t;

static void scan_cb(const char *name, void *ud)
{
    scan_t *s = ud;
    unsigned ts, id;
    if (strlen(name) != 8 + 1 + 8 + 4 || strcmp(name + 17, ".txt") != 0 || sscanf(name, "%8x_%8x", &ts, &id) != 2) return;
    if (s->n < s->max) snprintf(s->names[s->n++], 24, "%s", name);
}

static int cmp_desc(const void *a, const void *b) { return strcmp((const char *)b, (const char *)a); }

int notes_list(note_info_t *out, int max)
{
    if (max > NOTES_MAX) max = NOTES_MAX;
    char (*names)[24] = malloc((size_t)NOTES_MAX * 24);
    if (!names) return 0;
    scan_t s = { names, 0, NOTES_MAX };
    fs_list_dir(g_dir, scan_cb, &s);
    if (s.n > 1) qsort(names, (size_t)s.n, 24, cmp_desc);
    int n = s.n < max ? s.n : max;
    for (int i = 0; i < n; i++) {
        unsigned ts, id;
        sscanf(names[i], "%8x_%8x", &ts, &id);
        out[i].ts = ts; out[i].id = id; out[i].title[0] = '\0';
        char path[140], buf[NOTE_TITLE_MAX * 4 + 1];
        snprintf(path, sizeof path, "%s/%s", g_dir, names[i]);
        long r = fs_read_range(path, 0, buf, sizeof buf - 1);
        if (r > 0) {
            buf[r] = '\0';
            char *nl = strchr(buf, '\n');
            if (nl) *nl = '\0';
            size_t k = strlen(buf);
            if (k > NOTE_TITLE_MAX) {                    // режем по границе символа utf-8
                k = NOTE_TITLE_MAX;
                while (k > 0 && ((unsigned char)buf[k] & 0xC0) == 0x80) k--;
            }
            memcpy(out[i].title, buf, k); out[i].title[k] = '\0';
        }
    }
    free(names);
    return n;
}

int notes_count(void)
{
    note_info_t *l = malloc(sizeof *l * NOTES_MAX);
    if (!l) return 0;
    int n = notes_list(l, NOTES_MAX);
    free(l);
    return n;
}

static bool find_path(uint32_t id, char *path, size_t pn)
{
    note_info_t *l = malloc(sizeof *l * NOTES_MAX);
    if (!l) return false;
    int n = notes_list(l, NOTES_MAX);
    bool ok = false;
    for (int i = 0; i < n && !ok; i++)
        if (l[i].id == id) { snprintf(path, pn, "%s/%08x_%08x.txt", g_dir, (unsigned)l[i].ts, (unsigned)id); ok = true; }
    free(l);
    return ok;
}

bool notes_has(uint32_t id) { char p[140]; return find_path(id, p, sizeof p); }

bool notes_delete(uint32_t id) { char p[140]; return find_path(id, p, sizeof p) && fs_remove(p); }

char *notes_read(uint32_t id, size_t *len)
{
    char p[140];
    if (!find_path(id, p, sizeof p)) return NULL;
    return fs_read_file_n(p, NOTE_MAX_BYTES + 16, len);
}

bool notes_commit(uint32_t id, uint32_t ts)
{
    char tmp[140], dst[140];
    notes_tmp_path(tmp, sizeof tmp);
    snprintf(dst, sizeof dst, "%s/%08x_%08x.txt", g_dir, (unsigned)ts, (unsigned)id);
    return fs_rename(tmp, dst);
}
