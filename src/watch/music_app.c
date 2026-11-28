// Экраны: главный (плеер), громкость, очередь. Размеры и цвета сняты с макета 410x502.
#include "music_app.h"
#include "art.h"
#include "audio.h"
#include "fs.h"
#include "photos.h"
#include "plat.h"
#include "sys_ui.h"
#include "watch_fonts.h"
#include "ws_style.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>


// Декодер изображений LVGL: структуры лежат в приватном заголовке, в lvgl.h их нет, а путь к ним различается у ПК и ESP-IDF.
#if __has_include("src/draw/lv_image_decoder_private.h")
#include "src/draw/lv_image_decoder_private.h"
#elif __has_include("draw/lv_image_decoder_private.h")
#include "draw/lv_image_decoder_private.h"
#else
#include "lvgl/src/draw/lv_image_decoder_private.h"
#endif


#define MAX_TRACKS 48
#define MAX_PL     8          // подпапок-плейлистов в списке выбора
#define MAX_FAV    64
#define PL_FAV     "*fav"     // служебное имя плейлиста "Избранное"
typedef struct {
    char title[48], artist[40], album[40], path[112];
    char cover[112];      // <имя>.jpg рядом с треком, пусто - обложки нет
    char folder[32];      // подпапка внутри music (плейлист), пусто - трек лежит прямо в music
    uint32_t dur_ms;
} track_t;

static char    g_root[96] = "data";
static char    g_dir[96] = "data/music";      // внутренняя память
static char    g_sd_dir[96];                    // <корень карты>/music, пока карта вставлена
static track_t tr[MAX_TRACKS];
static int     ntr, cur = -1;
static bool    shuffle, demo_queue;
enum { REP_OFF, REP_ALL, REP_ONE };       // повтор: выкл (после последнего трека стоп) / весь список / один трек
static int     repeat_mode = REP_OFF;

static char    pls[MAX_PL][32];           // найденные подпапки
static int     npl;
static char    pl_sel[32];                // "" - все треки, PL_FAV - избранное, иначе имя подпапки
static char    fav[MAX_FAV][64];          // избранное: имена файлов (без пути), чтобы не зависеть от карты/памяти
static int     nfav;
enum { SORT_DISK, SORT_TITLE, SORT_ARTIST, SORT_DUR, SORT_N };
static int     sort_mode;
static char    q_filter[32];              // поиск по очереди
static int     ord[MAX_TRACKS], ord_n, ord_pos;   // перемешанный порядок: проигрываем весь круг, потом новый
static char    pend[4][112];              // "играть следующим": очередь путей
static int     pend_n;
static int     resume_idx = -1;           // откуда продолжать после треков из pend
static int     cover_for = -2;            // для какого трека показана обложка (-1 - заглушка)

static lv_obj_t *g_launcher;
static lv_obj_t *scr_player, *scr_volume, *scr_queue;

// ---------- вспомогательное: регистр, сортировка, избранное, порядок ----------
// Приведение к нижнему регистру для ASCII и кириллицы (UTF-8): для поиска и сортировки.
static void fold(const char *s, char *o, size_t n)
{
    size_t j = 0;
    for (size_t i = 0; s[i] && j + 2 < n;) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) { o[j++] = (char)((c >= 'A' && c <= 'Z') ? c + 32 : c); i++; }
        else if (c == 0xD0 && s[i + 1]) {
            unsigned char d = (unsigned char)s[i + 1];
            if (d >= 0x90 && d <= 0x9F) d = (unsigned char)(d + 0x20);
            else if (d >= 0xA0 && d <= 0xAF) { c = 0xD1; d = (unsigned char)(d - 0x20); }
            else if (d == 0x81) { c = 0xD1; d = 0x91; }
            o[j++] = (char)c; o[j++] = (char)d; i += 2;
        } else { o[j++] = (char)c; i++; }
    }
    o[j] = '\0';
}

static int track_cmp(const track_t *a, const track_t *b)
{
    char x[96], y[96];
    if (sort_mode == SORT_DUR) return (a->dur_ms > b->dur_ms) - (a->dur_ms < b->dur_ms);
    if (sort_mode == SORT_ARTIST) {
        fold(a->artist, x, sizeof x); fold(b->artist, y, sizeof y);
        int r = strcmp(x, y);
        if (r) return r;
    }
    fold(a->title, x, sizeof x); fold(b->title, y, sizeof y);
    return strcmp(x, y);
}

static void sort_tracks(void)          // устойчивая вставками: треков немного
{
    if (sort_mode == SORT_DISK) return;
    for (int i = 1; i < ntr; i++) {
        track_t t = tr[i];
        int j = i - 1;
        while (j >= 0 && track_cmp(&tr[j], &t) > 0) { tr[j + 1] = tr[j]; j--; }
        tr[j + 1] = t;
    }
}

static const char *base_name(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static int fav_find(const char *name)
{
    for (int i = 0; i < nfav; i++) if (strcmp(fav[i], name) == 0) return i;
    return -1;
}

static bool is_fav(const track_t *t)
{
    return t && t->path[0] && fav_find(base_name(t->path)) >= 0;
}

static void fav_path(char *b, size_t n) { snprintf(b, n, "%s/music_fav.txt", g_root); }

static void fav_save(void)
{
    char path[128];
    fav_path(path, sizeof path);
    char *buf = malloc((size_t)(nfav + 1) * (sizeof fav[0] + 1));
    if (!buf) return;
    size_t len = 0;
    for (int i = 0; i < nfav; i++) len += (size_t)snprintf(buf + len, sizeof fav[0] + 2, "%s\n", fav[i]);
    fs_write_file(path, buf, len);
    free(buf);
}

static void fav_load(void)
{
    char path[128];
    fav_path(path, sizeof path);
    nfav = 0;
    char *d = fs_read_file(path, 8192);
    if (!d) return;
    for (char *l = strtok(d, "\r\n"); l && nfav < MAX_FAV; l = strtok(NULL, "\r\n"))
        if (l[0] && strlen(l) < sizeof fav[0]) snprintf(fav[nfav++], sizeof fav[0], "%s", l);
    free(d);
}

static void fav_toggle(const char *name)
{
    int k = fav_find(name);
    if (k >= 0) { memmove(fav[k], fav[k + 1], (size_t)(nfav - k - 1) * sizeof fav[0]); nfav--; }
    else if (nfav < MAX_FAV && strlen(name) < sizeof fav[0]) snprintf(fav[nfav++], sizeof fav[0], "%s", name);
    fav_save();
}

// Честное перемешивание: список тасуется целиком (Фишер-Йетс) и проигрывается до конца, повторов внутри круга нет.
// first - трек, который должен стоять первым (текущий); avoid - кого не ставить первым (только что доигранный).
static void order_rebuild(int first, int avoid)
{
    static bool seeded;
    if (!seeded) { srand((unsigned)lv_tick_get()); seeded = true; }
    ord_n = ntr; ord_pos = 0;
    for (int i = 0; i < ntr; i++) ord[i] = i;
    for (int i = ntr - 1; i > 0; i--) { int j = rand() % (i + 1); int t = ord[i]; ord[i] = ord[j]; ord[j] = t; }
    if (ntr < 2) return;
    if (first >= 0 && first < ntr) {
        for (int k = 0; k < ntr; k++) if (ord[k] == first) { ord[k] = ord[0]; ord[0] = first; break; }
    } else if (avoid >= 0 && ord[0] == avoid) {
        int j = 1 + rand() % (ntr - 1);
        int t = ord[0]; ord[0] = ord[j]; ord[j] = t;
    }
}

static void pend_push(const char *path)
{
    if (!path[0]) return;
    if (pend_n >= 4) { memmove(pend[0], pend[1], 3 * sizeof pend[0]); pend_n = 3; }
    snprintf(pend[pend_n++], sizeof pend[0], "%s", path);
}

static int find_path(const char *path)
{
    for (int i = 0; i < ntr; i++) if (strcmp(tr[i].path, path) == 0) return i;
    return -1;
}

// ---------- список треков ----------
typedef struct { const char *dir; const char *folder; } scan_t;

static bool want(const char *folder, const char *name)
{
    if (!pl_sel[0]) return true;
    if (strcmp(pl_sel, PL_FAV) == 0) return fav_find(name) >= 0;
    return strcmp(folder, pl_sel) == 0;
}

static void add_cb(const char *name, void *ud)
{
    const scan_t *sc = ud;
    size_t n = strlen(name);
    if (n < 5 || strcasecmp(name + n - 4, ".wav") != 0 || ntr >= MAX_TRACKS || !want(sc->folder, name)) return;
    track_t *t = &tr[ntr];
    memset(t, 0, sizeof *t);
    snprintf(t->path, sizeof t->path, "%s/%s", sc->dir, name);
    snprintf(t->folder, sizeof t->folder, "%s", sc->folder);
    wav_info_t w;
    if (!audio_wav_info(t->path, &w)) return;
    t->dur_ms = w.duration_ms;
    {   // <путь без .wav>.jpg; memcpy, а не snprintf: источник и приёмник в одной структуре (-Werror=restrict)
        size_t pl = strlen(t->path) - 4;
        if (pl + 5 <= sizeof t->cover) { memcpy(t->cover, t->path, pl); memcpy(t->cover + pl, ".jpg", 5); }
        else t->cover[0] = '\0';
    }
    if (fs_file_size(t->cover) <= 0) t->cover[0] = '\0';
    char base[96];
    snprintf(base, sizeof base, "%.*s", (int)(n - 4), name);
    char *sep = strstr(base, " - ");       // "Исполнитель - Название.wav"
    if (sep) {
        *sep = '\0';
        snprintf(t->artist, sizeof t->artist, "%s", base);
        snprintf(t->title, sizeof t->title, "%s", sep + 3);
    } else {
        snprintf(t->title, sizeof t->title, "%s", base);
    }
    ntr++;
}

static void pl_note(const char *name)
{
    if (npl >= MAX_PL || strlen(name) >= sizeof pls[0]) return;
    for (int i = 0; i < npl; i++) if (strcmp(pls[i], name) == 0) return;
    snprintf(pls[npl++], sizeof pls[0], "%s", name);
}

// Содержимое <dir>: .wav прямо в папке и подпапки (каждая подпапка - плейлист, на один уровень вглубь).
static void top_cb(const char *name, void *ud)
{
    const char *dir = ud;
    size_t n = strlen(name);
    if (n >= 5 && strcasecmp(name + n - 4, ".wav") == 0) {
        scan_t sc = { dir, "" };
        add_cb(name, &sc);
        return;
    }
    char sub[160];
    snprintf(sub, sizeof sub, "%s/%s", dir, name);
    if (!fs_is_dir(sub)) return;
    pl_note(name);
    if (!pl_sel[0] || strcmp(pl_sel, PL_FAV) == 0 || strcmp(pl_sel, name) == 0) {
        scan_t sc = { sub, name };
        fs_list_dir(sub, add_cb, &sc);
    }
}

static void load_tracks(void)
{
    char keep[112] = "";                          // текущий трек запоминаем по пути: порядок и состав списка могут измениться
    if (cur >= 0 && cur < ntr && !demo_queue) snprintf(keep, sizeof keep, "%s", tr[cur].path);
    const char *sd = music_dir();                // карта вставлена: сначала её треки, затем те, что уже лежат во внутренней памяти
    for (int pass = 0; pass < 2; pass++) {
        ntr = 0; npl = 0; demo_queue = false;
        if (strcmp(sd, g_dir) != 0) fs_list_dir(sd, top_cb, (void *)sd);
        fs_list_dir(g_dir, top_cb, g_dir);
        bool folder_sel = pl_sel[0] && strcmp(pl_sel, PL_FAV) != 0;
        bool found = !folder_sel;
        for (int i = 0; i < npl && !found; i++) found = strcmp(pls[i], pl_sel) == 0;
        if (found) break;
        pl_sel[0] = '\0';                        // выбранной папки больше нет (вынули карту): снова все треки
    }
    if (ntr == 0 && !pl_sel[0]) {                // файлов нет: демо-очередь из макета, звука нет
        demo_queue = true;
        const char *T[][3] = { { "Midnight City", "M83", "Hurry Up, We\xE2\x80\x99re Dreaming" }, { "Wait", "M83", "Hurry Up, We\xE2\x80\x99re Dreaming" } };
        uint32_t D[] = { 243000, 343000 };
        for (int i = 0; i < 2; i++) {
            memset(&tr[i], 0, sizeof tr[i]);
            snprintf(tr[i].title, sizeof tr[i].title, "%s", T[i][0]);
            snprintf(tr[i].artist, sizeof tr[i].artist, "%s", T[i][1]);
            snprintf(tr[i].album, sizeof tr[i].album, "%s", T[i][2]);
            tr[i].dur_ms = D[i];
        }
        ntr = 2;
    }
    sort_tracks();
    cur = keep[0] ? find_path(keep) : (cur < ntr ? cur : -1);
    resume_idx = -1;
    cover_for = -2;
    order_rebuild(cur, -1);
}

void music_init(const char *root)
{
    snprintf(g_root, sizeof g_root, "%s", root);
    snprintf(g_dir, sizeof g_dir, "%s/music", root);
    fs_mkdir(root);
    fs_mkdir(g_dir);
    plat_sd_present();                     // запускает наблюдение за microSD (ESP32) с самого старта
    fav_load();
}

// Куда принимать новую музыку: на карту, если она вставлена и папка создалась, иначе во внутреннюю память.
const char *music_dir(void)
{
    const char *root = plat_sd_root();
    if (root) {
        snprintf(g_sd_dir, sizeof g_sd_dir, "%s/music", root);
        if (fs_mkdir(g_sd_dir)) return g_sd_dir;
    }
    return g_dir;
}

static void fmt_time(char *b, size_t n, uint32_t ms, bool neg)
{
    uint32_t s = ms / 1000;
    snprintf(b, n, "%s%u:%02u", neg ? "\xE2\x88\x92" : "", (unsigned)(s / 60), (unsigned)(s % 60));
}

static void play_track(int i)
{
    if (i < 0 || i >= ntr) return;
    cur = i;
    audio_play(tr[i].path, tr[i].dur_ms);
}

// Трек выбран вручную (очередь, play после остановки): в режиме shuffle круг начинается с него.
static void play_pick(int i)
{
    resume_idx = -1;
    if (shuffle) order_rebuild(i, -1);
    play_track(i);
}

static void next_track(void)
{
    if (ntr == 0) return;
    while (pend_n > 0) {                         // "играть следующим": сначала они, потом возвращаемся к своему порядку
        int k = find_path(pend[0]);
        memmove(pend[0], pend[1], (size_t)(pend_n - 1) * sizeof pend[0]);
        pend_n--;
        if (k >= 0) { if (resume_idx < 0) resume_idx = cur; play_track(k); return; }
    }
    if (resume_idx >= 0 && !shuffle) cur = resume_idx;
    resume_idx = -1;
    int n;
    if (shuffle && ntr > 1) {
        if (ord_n != ntr) order_rebuild(cur, -1);
        if (++ord_pos >= ord_n) order_rebuild(-1, cur);     // круг закончился: новый, и первым не тот, что только что играл
        n = ord[ord_pos];
    } else {
        n = cur + 1 >= ntr ? 0 : cur + 1;
    }
    play_track(n);
}

// Трек доиграл сам: учитываем режим повтора (кнопка "Следующий" по-прежнему листает по кругу)
static void track_ended(void)
{
    if (ntr == 0) return;
    if (repeat_mode == REP_ONE) { play_track(cur >= 0 ? cur : 0); return; }
    bool last = (shuffle && ntr > 1) ? (ord_n == ntr && ord_pos >= ord_n - 1) : cur >= ntr - 1;
    if (repeat_mode == REP_OFF && last && pend_n == 0) return;   // конец списка (или круга shuffle): остановились, play начнёт заново
    next_track();
}

static void prev_track(void)
{
    if (ntr == 0) return;
    if (audio_pos_ms() > 3000) { audio_seek(0); return; }    // как в обычных плеерах: сначала в начало трека
    resume_idx = -1;
    if (shuffle && ntr > 1) {                                // назад по уже сыгранному порядку
        if (ord_n != ntr) order_rebuild(cur, -1);
        ord_pos = ord_pos > 0 ? ord_pos - 1 : ord_n - 1;
        play_track(ord[ord_pos]);
        return;
    }
    play_track(cur > 0 ? cur - 1 : ntr - 1);
}

// ---------- общее ----------
static void abs_body(lv_obj_t *body)
{
    lv_obj_remove_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_layout(body, LV_LAYOUT_NONE);
    lv_obj_set_style_pad_all(body, 0, 0);
}

static lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color, int x, int y, int w, lv_text_align_t al)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_width(l, w);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(l, al, 0);
    lv_obj_set_pos(l, x, y);
    return l;
}

static lv_obj_t *pill(lv_obj_t *parent, const char *text, int x, int y, int w, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, w, 56);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_style_radius(b, 28, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(WS_FILL), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(WS_FILL2), LV_STATE_PRESSED);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, WATCH_FONT_BOLD_S, 0);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    return b;
}

static lv_obj_t *art_view(lv_obj_t *parent, int size, int radius, int x, int y)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, size, size);
    lv_obj_set_pos(box, x, y);
    lv_obj_set_style_radius(box, radius, 0);
    lv_obj_set_style_clip_corner(box, true, 0);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *img = lv_image_create(box);
    lv_image_set_src(img, &art_demo);
    lv_image_set_pivot(img, 0, 0);
    lv_image_set_scale(img, (uint32_t)(256 * size / 144));
    lv_obj_set_pos(img, 0, 0);
    return box;
}

// ---------- обложка текущего трека ----------
// JPEG раскодируем один раз в RGB565 (так же, как в галерее): TJpgDec при каждой перерисовке читал бы файл заново.
void lv_image_cache_drop(const void *src);
static lv_image_dsc_t cover_dsc;
static uint8_t       *cover_pix;
static lv_obj_t      *p_art_img;

static void cover_free(void)
{
    lv_image_cache_drop(&cover_dsc);
    free(cover_pix);
    cover_pix = NULL;
    memset(&cover_dsc, 0, sizeof cover_dsc);
}

static bool cover_decode(const char *path)
{
    size_t len = 0;
    uint8_t *d = (uint8_t *)fs_read_file_n(path, 64 * 1024, &len);
    if (!d) return false;
    int w = 0, h = 0;
    if (!photos_check_jpeg(d, len, 160, 160, &w, &h)) { free(d); return false; }
    lv_image_dsc_t jpg;
    memset(&jpg, 0, sizeof jpg);
    jpg.header.magic = LV_IMAGE_HEADER_MAGIC;
    jpg.header.cf = LV_COLOR_FORMAT_RAW;
    jpg.header.w = (uint32_t)w;
    jpg.header.h = (uint32_t)h;
    jpg.data = d;
    jpg.data_size = (uint32_t)len;
    uint16_t *pix = malloc((size_t)w * h * 2);
    bool ok = false;
    lv_image_decoder_dsc_t dd;
    memset(&dd, 0, sizeof dd);
    lv_image_decoder_args_t args;
    memset(&args, 0, sizeof args);
    args.no_cache = true;
    if (pix && lv_image_decoder_open(&dd, &jpg, &args) == LV_RESULT_OK) {
        lv_area_t full = { 0, 0, w - 1, h - 1 };
        lv_area_t a = { LV_COORD_MIN, LV_COORD_MIN, LV_COORD_MIN, LV_COORD_MIN };
        while (lv_image_decoder_get_area(&dd, &full, &a) == LV_RESULT_OK) {
            const uint8_t *src = dd.decoded ? dd.decoded->data : NULL;
            if (!src || a.x1 < 0 || a.y1 < 0 || a.x1 >= w || a.y1 >= h) break;
            int aw = a.x2 - a.x1 + 1, ah = a.y2 - a.y1 + 1;
            for (int y = 0; y < ah; y++) {
                uint16_t *row = pix + (size_t)(a.y1 + y) * w + a.x1;
                for (int x = 0; x < aw; x++, src += 3)
                    row[x] = (uint16_t)(((src[2] & 0xF8) << 8) | ((src[1] & 0xFC) << 3) | (src[0] >> 3));
            }
            if (a.x2 >= w - 1 && a.y2 >= h - 1) { ok = true; break; }
        }
        lv_image_decoder_close(&dd);
    }
    lv_image_cache_drop(&jpg);
    free(d);
    if (!ok) { free(pix); return false; }
    cover_pix = (uint8_t *)pix;
    cover_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    cover_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    cover_dsc.header.w = (uint32_t)w;
    cover_dsc.header.h = (uint32_t)h;
    cover_dsc.header.stride = (uint32_t)w * 2;
    cover_dsc.data = cover_pix;
    cover_dsc.data_size = (uint32_t)((size_t)w * h * 2);
    return true;
}

static void cover_show(int i)
{
    if (!p_art_img || i == cover_for) return;
    cover_for = i;
    lv_image_set_src(p_art_img, &art_demo);          // пока кэш держит старый dsc, его нельзя освобождать
    cover_free();
    if (i >= 0 && i < ntr && tr[i].cover[0] && cover_decode(tr[i].cover)) {
        lv_image_set_src(p_art_img, &cover_dsc);
        lv_image_set_scale(p_art_img, (uint32_t)(256 * 144 / cover_dsc.header.w));
    } else {
        lv_image_set_scale(p_art_img, 256);
    }
}

static void load_to(lv_obj_t *scr, lv_screen_load_anim_t anim, bool del_old)
{
    lv_screen_load_anim(scr, anim, 200, 0, del_old);
}

// ---------- громкость ----------
static lv_obj_t *vol_label, *vol_bar;

static void vol_show(void)
{
    char b[8];
    snprintf(b, sizeof b, "%d%%", audio_get_volume());
    lv_label_set_text(vol_label, b);
    lv_bar_set_value(vol_bar, audio_get_volume(), LV_ANIM_OFF);
}
static void vol_minus_cb(lv_event_t *e) { LV_UNUSED(e); audio_set_volume(audio_get_volume() - 10); vol_show(); }
static void vol_plus_cb(lv_event_t *e)  { LV_UNUSED(e); audio_set_volume(audio_get_volume() + 10); vol_show(); }
static void to_player_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    scr_volume = scr_queue = NULL;
    load_to(scr_player, LV_SCREEN_LOAD_ANIM_MOVE_RIGHT, true);
}

static void open_volume_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    lv_obj_t *body;
    scr_volume = sys_screen_create("\xD0\x93\xD1\x80\xD0\xBE\xD0\xBC\xD0\xBA\xD0\xBE\xD1\x81\xD1\x82\xD1\x8C", to_player_cb, &body);   // Громкость
    abs_body(body);
    vol_label = label(body, "", WATCH_FONT_HUGE, 0xFFFFFF, 0, 28, 410, LV_TEXT_ALIGN_CENTER);
    label(body, "\xD0\xA3\xD1\x80\xD0\xBE\xD0\xB2\xD0\xB5\xD0\xBD\xD1\x8C \xD0\xB7\xD0\xB2\xD1\x83\xD0\xBA\xD0\xB0", WATCH_FONT_BODY, WS_TEXT2, 0, 121, 410, LV_TEXT_ALIGN_CENTER);   // Уровень звука
    vol_bar = lv_bar_create(body);
    lv_obj_set_size(vol_bar, 300, 12);
    lv_obj_set_pos(vol_bar, 55, 170);
    lv_bar_set_range(vol_bar, 0, 100);
    lv_obj_set_style_bg_color(vol_bar, lv_color_hex(WS_FILL2), 0);
    lv_obj_set_style_bg_color(vol_bar, lv_color_hex(0xFF4D6D), LV_PART_INDICATOR);
    lv_obj_t *m = ws_round_button(body, 72, LV_SYMBOL_MINUS, WS_FILL, 0xFFFFFF, WATCH_FONT_LARGE, vol_minus_cb, NULL);
    lv_obj_set_pos(m, 85, 217);
    lv_obj_t *p = ws_round_button(body, 72, LV_SYMBOL_PLUS, WS_FILL, 0xFFFFFF, WATCH_FONT_LARGE, vol_plus_cb, NULL);
    lv_obj_set_pos(p, 253, 217);
    pill(body, "\xD0\x93\xD0\xBE\xD1\x82\xD0\xBE\xD0\xB2\xD0\xBE", 99, 319, 212, to_player_cb);                   // Готово
    vol_show();
    load_to(scr_volume, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, false);
}

// ---------- очередь ----------
static void queue_open_from(lv_screen_load_anim_t anim, bool del_old);

static const char *SORT_NAMES[SORT_N] = { "Порядок", "Имя", "Артист", "Длина" };
static int act_idx;                  // трек, для которого открыт экран действий
static lv_obj_t *s_ta;

static void sub_back_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    sys_keyboard_hide();
    queue_open_from(LV_SCREEN_LOAD_ANIM_MOVE_RIGHT, true);
}

static void queue_item_cb(lv_event_t *e)
{
    play_pick((int)(intptr_t)lv_event_get_user_data(e));
    to_player_cb(NULL);
}

static lv_obj_t *chip(lv_obj_t *parent, const char *text, int x, int w, bool on, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, w, 44);
    lv_obj_set_pos(b, x, 0);
    lv_obj_set_style_radius(b, 22, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(on ? 0xFF4D6D : WS_FILL), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(WS_FILL2), LV_STATE_PRESSED);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_width(l, w - 16);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, WATCH_FONT_BOLD_S, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(on ? 0x000000 : 0xFFFFFF), 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    return b;
}

static lv_obj_t *flex_list(lv_obj_t *body, int y, int h)
{
    lv_obj_t *list = lv_obj_create(body);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, 410, h);
    lv_obj_set_pos(list, 0, y);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_left(list, 32, 0);
    lv_obj_set_style_pad_right(list, 32, 0);
    lv_obj_set_style_pad_row(list, 12, 0);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
    return list;
}

static lv_obj_t *wide_btn(lv_obj_t *parent, const char *text, bool on, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, 345, 64);
    lv_obj_set_style_radius(b, 28, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(on ? 0xFF4D6D : WS_CARD), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(WS_FILL2), LV_STATE_PRESSED);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_width(l, 300);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, WATCH_FONT_BOLD_S, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(on ? 0x000000 : 0xFFFFFF), 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}

// --- плейлисты (подпапки music + избранное) ---
static void pl_pick_cb(lv_event_t *e)
{
    intptr_t k = (intptr_t)lv_event_get_user_data(e);      // 0 - все, 1 - избранное, 2+ - подпапка
    char nw[32] = "";
    if (k == 1) snprintf(nw, sizeof nw, "%s", PL_FAV);
    else if (k >= 2 && k - 2 < npl) snprintf(nw, sizeof nw, "%s", pls[k - 2]);
    if (strcmp(nw, pl_sel) != 0) {
        snprintf(pl_sel, sizeof pl_sel, "%s", nw);
        audio_stop();
        cur = -1;
        q_filter[0] = '\0';
        load_tracks();
        cur = ntr > 0 ? 0 : -1;
        order_rebuild(cur, -1);
    }
    queue_open_from(LV_SCREEN_LOAD_ANIM_MOVE_RIGHT, true);
}

static void open_playlists_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    lv_obj_t *body;
    lv_obj_t *scr = sys_screen_create("Плейлисты", sub_back_cb, &body);
    abs_body(body);
    lv_obj_t *list = flex_list(body, 0, 392);
    wide_btn(list, "Все треки", !pl_sel[0], pl_pick_cb, (void *)(intptr_t)0);
    char b[64];
    snprintf(b, sizeof b, "Избранное (%d)", nfav);
    wide_btn(list, b, strcmp(pl_sel, PL_FAV) == 0, pl_pick_cb, (void *)(intptr_t)1);
    for (int i = 0; i < npl; i++)
        wide_btn(list, pls[i], strcmp(pl_sel, pls[i]) == 0, pl_pick_cb, (void *)(intptr_t)(2 + i));
    if (npl == 0) {
        lv_obj_t *h = lv_label_create(list);
        lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(h, 345);
        lv_label_set_text(h, "Подпапки внутри music (на карте или в памяти) становятся плейлистами.");
        lv_obj_set_style_text_font(h, WATCH_FONT_SMALL, 0);
        lv_obj_set_style_text_color(h, lv_color_hex(WS_TEXT2), 0);
    }
    scr_queue = NULL;
    load_to(scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, true);
}

// --- поиск ---
static void ta_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_FOCUSED || c == LV_EVENT_CLICKED) sys_keyboard_attach(lv_event_get_target_obj(e));
}
static void ta_deleted_cb(lv_event_t *e) { LV_UNUSED(e); s_ta = NULL; }

static void search_apply_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (s_ta) snprintf(q_filter, sizeof q_filter, "%s", lv_textarea_get_text(s_ta));
    sub_back_cb(NULL);
}
static void search_clear_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    q_filter[0] = '\0';
    sub_back_cb(NULL);
}

static void open_search_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    lv_obj_t *body;
    lv_obj_t *scr = sys_screen_create("Поиск", sub_back_cb, &body);
    abs_body(body);
    lv_obj_add_event_cb(scr, ta_deleted_cb, LV_EVENT_DELETE, NULL);
    s_ta = lv_textarea_create(body);
    lv_obj_set_size(s_ta, 370, 56);
    lv_obj_set_pos(s_ta, 20, 6);
    lv_textarea_set_one_line(s_ta, true);
    lv_textarea_set_max_length(s_ta, sizeof q_filter - 1);
    lv_textarea_set_placeholder_text(s_ta, "Название или исполнитель");
    lv_textarea_set_text(s_ta, q_filter);
    lv_obj_add_event_cb(s_ta, ta_cb, LV_EVENT_ALL, NULL);
    lv_obj_t *ok = pill(body, "Найти", 20, 76, 180, search_apply_cb);
    lv_obj_set_style_bg_color(ok, lv_color_hex(0xFF4D6D), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(ok, 0), lv_color_hex(0x000000), 0);
    pill(body, "Сбросить", 210, 76, 180, search_clear_cb);
    scr_queue = NULL;
    load_to(scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, true);
}

// --- убрать трек из очереди ---
static void queue_remove(int i)
{
    if (i < 0 || i >= ntr) return;
    bool was_cur = i == cur;
    memmove(&tr[i], &tr[i + 1], (size_t)(ntr - i - 1) * sizeof tr[0]);
    ntr--;
    if (i < cur) cur--;
    else if (was_cur) { audio_stop(); if (cur >= ntr) cur = ntr - 1; }
    resume_idx = -1;
    cover_for = -2;
    order_rebuild(cur, -1);
}

// --- действия над треком ---
static void act_play_cb(lv_event_t *e) { LV_UNUSED(e); play_pick(act_idx); to_player_cb(NULL); }

static void act_next_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (act_idx >= 0 && act_idx < ntr) { pend_push(tr[act_idx].path); sys_toast("Сыграет следующим"); }
    queue_open_from(LV_SCREEN_LOAD_ANIM_MOVE_RIGHT, true);
}

static void act_fav_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (act_idx >= 0 && act_idx < ntr && tr[act_idx].path[0]) {
        fav_toggle(base_name(tr[act_idx].path));
        sys_toast(is_fav(&tr[act_idx]) ? "Добавлено в избранное" : "Убрано из избранного");
    }
    queue_open_from(LV_SCREEN_LOAD_ANIM_MOVE_RIGHT, true);
}

static void act_rm_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    queue_remove(act_idx);
    sys_toast("Убрано из очереди до обновления списка");
    queue_open_from(LV_SCREEN_LOAD_ANIM_MOVE_RIGHT, true);
}

static void act_del_confirm(bool ok, void *ud)
{
    LV_UNUSED(ud);
    if (!ok || act_idx < 0 || act_idx >= ntr) return;
    char path[112], cover[112];
    snprintf(path, sizeof path, "%s", tr[act_idx].path);
    snprintf(cover, sizeof cover, "%s", tr[act_idx].cover);
    if (act_idx == cur) audio_stop();
    fs_remove(path);
    if (cover[0]) fs_remove(cover);
    int k = fav_find(base_name(path));
    if (k >= 0) fav_toggle(base_name(path));
    queue_remove(act_idx);
    sys_toast("Файл удалён");
    queue_open_from(LV_SCREEN_LOAD_ANIM_MOVE_RIGHT, true);
}

static void act_del_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (act_idx >= 0 && act_idx < ntr) sys_confirm("Удалить файл?", tr[act_idx].title, act_del_confirm, NULL);
}

static void open_actions(int i)
{
    if (i < 0 || i >= ntr) return;
    act_idx = i;
    lv_obj_t *body;
    lv_obj_t *scr = sys_screen_create("Трек", sub_back_cb, &body);
    abs_body(body);
    label(body, tr[i].title, WATCH_FONT_BOLD_S, is_fav(&tr[i]) ? 0xFF4D6D : 0xFFFFFF, 20, 0, 370, LV_TEXT_ALIGN_CENTER);
    pill(body, "Играть", 55, 36, 300, act_play_cb);
    pill(body, "Играть следующим", 55, 98, 300, act_next_cb);
    pill(body, is_fav(&tr[i]) ? "Убрать из избранного" : "В избранное", 55, 160, 300, act_fav_cb);
    pill(body, "Убрать из очереди", 55, 222, 300, act_rm_cb);
    lv_obj_t *d = pill(body, "Удалить файл", 55, 284, 300, act_del_cb);
    lv_obj_set_style_bg_color(d, lv_color_hex(0x7A1F2B), 0);
    scr_queue = NULL;
    load_to(scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, true);
}

static void more_cb(lv_event_t *e) { open_actions((int)(intptr_t)lv_event_get_user_data(e)); }

// --- сама очередь ---
static void sort_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    sort_mode = (sort_mode + 1) % SORT_N;
    load_tracks();
    queue_open_from(LV_SCREEN_LOAD_ANIM_FADE_IN, true);
}

static bool match_filter(const track_t *t)
{
    if (!q_filter[0]) return true;
    char q[64], h[160];
    fold(q_filter, q, sizeof q);
    fold(t->title, h, sizeof h);  if (strstr(h, q)) return true;
    fold(t->artist, h, sizeof h); if (strstr(h, q)) return true;
    fold(t->album, h, sizeof h);  return strstr(h, q) != NULL;
}

static void queue_open_from(lv_screen_load_anim_t anim, bool del_old)
{
    lv_obj_t *body;
    scr_queue = sys_screen_create("Очередь", to_player_cb, &body);   // Очередь
    abs_body(body);

    char pn[64];
    if (!pl_sel[0]) snprintf(pn, sizeof pn, LV_SYMBOL_DIRECTORY " Все");
    else if (strcmp(pl_sel, PL_FAV) == 0) snprintf(pn, sizeof pn, LV_SYMBOL_DIRECTORY " Избранное");
    else snprintf(pn, sizeof pn, LV_SYMBOL_DIRECTORY " %s", pl_sel);
    chip(body, pn, 32, 140, pl_sel[0] != '\0', open_playlists_cb);
    chip(body, SORT_NAMES[sort_mode], 180, 110, sort_mode != SORT_DISK, sort_cb);
    chip(body, LV_SYMBOL_KEYBOARD, 298, 79, q_filter[0] != '\0', open_search_cb);

    lv_obj_t *list = flex_list(body, 52, 256);
    lv_obj_set_style_pad_row(list, 16, 0);
    int shown = 0;
    for (int i = 0; i < ntr; i++) {
        if (!match_filter(&tr[i])) continue;
        shown++;
        lv_obj_t *c = lv_button_create(list);
        lv_obj_set_size(c, 345, 96);
        lv_obj_set_style_radius(c, 28, 0);
        lv_obj_set_style_shadow_width(c, 0, 0);
        lv_obj_set_style_pad_all(c, 0, 0);
        lv_obj_set_style_bg_color(c, lv_color_hex(WS_CARD), 0);
        lv_obj_set_style_bg_color(c, lv_color_hex(WS_FILL2), LV_STATE_PRESSED);
        lv_obj_add_event_cb(c, queue_item_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        art_view(c, 56, 12, 16, 20);
        label(c, tr[i].title, WATCH_FONT_BOLD_S, is_fav(&tr[i]) ? 0xFF4D6D : 0xFFFFFF, 88, 22, 180, LV_TEXT_ALIGN_LEFT);   // избранное - розовым
        char sub[96], t[12];
        fmt_time(t, sizeof t, tr[i].dur_ms, false);
        snprintf(sub, sizeof sub, "%s%s%s", tr[i].artist, tr[i].artist[0] ? " \xC2\xB7 " : "", t);   // «исполнитель · 4:03»
        label(c, sub, WATCH_FONT_SMALL, WS_TEXT2, 88, 52, 180, LV_TEXT_ALIGN_LEFT);
        if (i == cur) {                                          // розовая точка у текущего трека
            lv_obj_t *dot = lv_obj_create(c);
            lv_obj_remove_style_all(dot);
            lv_obj_set_size(dot, 9, 9);
            lv_obj_set_pos(dot, 276, 43);
            lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(dot, lv_color_hex(0xFF4D6D), 0);
            lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        }
        if (!demo_queue) {                                       // "···": действия над треком
            lv_obj_t *mb = lv_button_create(c);
            lv_obj_set_size(mb, 48, 48);
            lv_obj_set_pos(mb, 292, 24);
            lv_obj_set_style_bg_opa(mb, LV_OPA_TRANSP, 0);
            lv_obj_set_style_bg_opa(mb, LV_OPA_COVER, LV_STATE_PRESSED);
            lv_obj_set_style_bg_color(mb, lv_color_hex(WS_FILL2), LV_STATE_PRESSED);
            lv_obj_set_style_radius(mb, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_shadow_width(mb, 0, 0);
            lv_obj_t *ml = lv_label_create(mb);
            lv_label_set_text(ml, "\xC2\xB7\xC2\xB7\xC2\xB7");
            lv_obj_set_style_text_font(ml, WATCH_FONT_BOLD, 0);
            lv_obj_set_style_text_color(ml, lv_color_hex(WS_TEXT2), 0);
            lv_obj_center(ml);
            lv_obj_add_event_cb(mb, more_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        }
    }
    if (shown == 0) {
        lv_obj_t *h = lv_label_create(list);
        lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(h, 345);
        lv_label_set_text(h, q_filter[0] ? "Ничего не найдено" : (strcmp(pl_sel, PL_FAV) == 0 ? "В избранном пока пусто" : "Нет треков"));
        lv_obj_set_style_text_font(h, WATCH_FONT_BODY, 0);
        lv_obj_set_style_text_color(h, lv_color_hex(WS_TEXT2), 0);
        lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_CENTER, 0);
    }
    pill(body, "\xD0\x93\xD0\xBE\xD1\x82\xD0\xBE\xD0\xB2\xD0\xBE", 99, 319, 212, to_player_cb);                   // Готово
    load_to(scr_queue, anim, del_old);
}

static void open_queue_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    queue_open_from(LV_SCREEN_LOAD_ANIM_MOVE_LEFT, false);
}

// ---------- плеер ----------
static lv_obj_t *p_title, *p_sub, *p_bar, *p_left, *p_right, *p_play_lbl, *p_shuffle_btn, *p_repeat_btn;
static lv_timer_t *p_timer;

static void player_refresh(void)
{
    if (!scr_player) return;
    if (audio_finished()) track_ended();
    const track_t *t = cur >= 0 ? &tr[cur] : NULL;
    cover_show(cur);
    lv_obj_set_style_text_color(p_title, lv_color_hex(is_fav(t) ? 0xFF4D6D : 0xFFFFFF), 0);   // избранное - розовым
    if (!t) {
        lv_label_set_text(p_title, ntr == 0 ? "Нет треков" : "");
        lv_label_set_text(p_sub, "");
    } else {
        lv_label_set_text(p_title, t->title);
        char sub[96];
        snprintf(sub, sizeof sub, "%s%s%s", t->artist, (t->artist[0] && t->album[0]) ? " \xC2\xB7 " : "", t->album);
        lv_label_set_text(p_sub, sub);
    }
    uint32_t dur = audio_is_loaded() ? audio_duration_ms() : (t ? t->dur_ms : 0), pos = audio_pos_ms();
    lv_bar_set_value(p_bar, dur ? (int32_t)((uint64_t)pos * 1000 / dur) : 0, LV_ANIM_OFF);
    char a[12], b[12];
    fmt_time(a, sizeof a, pos, false);
    fmt_time(b, sizeof b, dur > pos ? dur - pos : 0, true);
    lv_label_set_text(p_left, a);
    lv_label_set_text(p_right, b);
    lv_label_set_text(p_play_lbl, audio_is_playing() ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
    lv_obj_set_style_bg_color(p_shuffle_btn, lv_color_hex(shuffle ? 0xFF4D6D : WS_FILL), 0);
    lv_obj_t *sl = lv_obj_get_child(p_shuffle_btn, 0);
    if (sl) lv_obj_set_style_text_color(sl, lv_color_hex(shuffle ? 0x000000 : 0xFFFFFF), 0);

    bool rep = repeat_mode != REP_OFF;
    lv_obj_set_style_bg_color(p_repeat_btn, lv_color_hex(rep ? 0xFF4D6D : WS_FILL), 0);
    lv_obj_t *rl = lv_obj_get_child(p_repeat_btn, 0);
    if (rl) {
        lv_label_set_text(rl, repeat_mode == REP_ONE ? LV_SYMBOL_LOOP "1" : LV_SYMBOL_LOOP);
        lv_obj_set_style_text_color(rl, lv_color_hex(rep ? 0x000000 : 0xFFFFFF), 0);
    }
}

static void timer_cb(lv_timer_t *t) { LV_UNUSED(t); player_refresh(); }

static void play_pause_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (!audio_is_loaded() || audio_finished()) play_pick(cur >= 0 ? cur : 0);
    else if (audio_is_playing()) audio_pause();
    else audio_resume();
    player_refresh();
}
static void prev_cb(lv_event_t *e) { LV_UNUSED(e); prev_track(); player_refresh(); }
static void next_cb(lv_event_t *e) { LV_UNUSED(e); next_track(); player_refresh(); }
static void shuffle_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    shuffle = !shuffle;
    if (shuffle) order_rebuild(cur, -1);     // новый круг: текущий трек первый, остальные вперемешку без повторов
    player_refresh();
}
static void repeat_cb(lv_event_t *e) { LV_UNUSED(e); repeat_mode = (repeat_mode + 1) % 3; player_refresh(); }   // выкл -> список -> один трек

static void bar_cb(lv_event_t *e)      // касание полосы - перемотка
{
    lv_obj_t *bar = lv_event_get_target_obj(e);
    lv_indev_t *in = lv_indev_active();
    if (!in) return;
    lv_point_t p;
    lv_indev_get_point(in, &p);
    lv_area_t a;
    lv_obj_get_coords(bar, &a);
    int32_t w = a.x2 - a.x1 + 1;
    int32_t x = p.x - a.x1;
    if (x < 0) x = 0;
    if (x > w) x = w;
    audio_seek((uint32_t)((uint64_t)audio_duration_ms() * (uint32_t)x / (uint32_t)w));
    player_refresh();
}

static void exit_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    audio_stop();
    if (p_timer) { lv_timer_delete(p_timer); p_timer = NULL; }
    scr_player = NULL;
    lv_screen_load_anim(g_launcher, sys_exit_anim(), 200, 0, true);
}

void music_open(lv_obj_t *launcher)
{
    g_launcher = launcher;
    load_tracks();
    if (cur < 0 && ntr > 0) { cur = 0; }
    if (cur >= 0 && !audio_is_loaded()) { /* трек выбран, но ещё не играет: ждём нажатия на play */ }

    lv_obj_t *body;
    scr_player = sys_screen_create_root("\xD0\x9C\xD1\x83\xD0\xB7\xD1\x8B\xD0\xBA\xD0\xB0", exit_cb, &body);   // Музыка
    abs_body(body);

    cover_free();
    cover_for = -2;
    p_art_img = lv_obj_get_child(art_view(body, 144, 24, 133, 7), 0);
    p_title = label(body, "", WATCH_FONT_BOLD, 0xFFFFFF, 20, 160, 370, LV_TEXT_ALIGN_CENTER);
    p_sub   = label(body, "", WATCH_FONT_SMALL, WS_TEXT2, 20, 196, 370, LV_TEXT_ALIGN_CENTER);

    p_bar = lv_bar_create(body);
    lv_obj_set_size(p_bar, 330, 6);
    lv_obj_set_pos(p_bar, 40, 224);
    lv_bar_set_range(p_bar, 0, 1000);
    lv_obj_set_style_bg_color(p_bar, lv_color_hex(WS_FILL2), 0);
    lv_obj_set_style_bg_color(p_bar, lv_color_hex(0xFF4D6D), LV_PART_INDICATOR);
    lv_obj_set_ext_click_area(p_bar, 14);
    lv_obj_add_flag(p_bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(p_bar, bar_cb, LV_EVENT_CLICKED, NULL);
    p_left  = label(body, "0:00", WATCH_FONT_SMALL, 0x606060, 40, 240, 100, LV_TEXT_ALIGN_LEFT);
    p_right = label(body, "", WATCH_FONT_SMALL, 0x606060, 270, 240, 100, LV_TEXT_ALIGN_RIGHT);

    lv_obj_t *prev = ws_round_button(body, 56, LV_SYMBOL_PREV, 0x000000, 0xFFFFFF, WATCH_FONT_LARGE, prev_cb, NULL);
    lv_obj_set_pos(prev, 64, 276);
    lv_obj_t *pp = ws_round_button(body, 80, LV_SYMBOL_PAUSE, 0xFF4D6D, 0x000000, WATCH_FONT_LARGE, play_pause_cb, NULL);
    lv_obj_set_pos(pp, 165, 264);
    p_play_lbl = lv_obj_get_child(pp, 0);
    lv_obj_t *next = ws_round_button(body, 56, LV_SYMBOL_NEXT, 0x000000, 0xFFFFFF, WATCH_FONT_LARGE, next_cb, NULL);
    lv_obj_set_pos(next, 290, 276);

    p_shuffle_btn = ws_round_button(body, 56, LV_SYMBOL_SHUFFLE, WS_FILL, 0xFFFFFF, WATCH_FONT_BODY, shuffle_cb, NULL);
    lv_obj_set_pos(p_shuffle_btn, 65, 362);
    p_repeat_btn = ws_round_button(body, 56, LV_SYMBOL_LOOP, WS_FILL, 0xFFFFFF, WATCH_FONT_BODY, repeat_cb, NULL);
    lv_obj_set_pos(p_repeat_btn, 140, 362);
    lv_obj_t *vb = ws_round_button(body, 56, LV_SYMBOL_VOLUME_MAX, WS_FILL, 0xFFFFFF, WATCH_FONT_BODY, open_volume_cb, NULL);
    lv_obj_set_pos(vb, 214, 362);
    lv_obj_t *qb = ws_round_button(body, 56, LV_SYMBOL_LIST, WS_FILL, 0xFFFFFF, WATCH_FONT_BODY, open_queue_cb, NULL);
    lv_obj_set_pos(qb, 289, 362);

    p_timer = lv_timer_create(timer_cb, 200, NULL);
    player_refresh();
    lv_screen_load_anim(scr_player, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
}
