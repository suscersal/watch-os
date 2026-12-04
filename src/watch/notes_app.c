#include "notes_app.h"
#include "clock.h"
#include "notes.h"
#include "sys_ui.h"
#include "watch_fonts.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAGE_BYTES 1800      // текст читается страницами: длинный label на 64 КБ съел бы память и тормозил экран
#define PAGES_MAX  200

static lv_obj_t *g_launcher, *g_list_scr, *g_list_body;
static lv_obj_t *g_text_lbl, *g_pos_lbl, *g_view_body;
static char     *g_text;
static size_t    g_len;
static uint32_t  g_cur_id;
static uint32_t  g_page_off[PAGES_MAX + 1];
static int       g_page, g_pages;

static void list_deleted_cb(lv_event_t *e) { LV_UNUSED(e); g_list_scr = g_list_body = NULL; }
static void back_cb(lv_event_t *e) { LV_UNUSED(e); lv_screen_load_anim(g_launcher, sys_exit_anim(), 200, 0, true); }

static lv_obj_t *label(lv_obj_t *p, const char *t, uint32_t color, const lv_font_t *font)
{
    lv_obj_t *l = lv_label_create(p);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_text(l, t);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    if (font) lv_obj_set_style_text_font(l, font, 0);
    return l;
}

static lv_obj_t *button(lv_obj_t *p, const char *t, uint32_t color, lv_event_cb_t cb, int w)
{
    lv_obj_t *b = lv_button_create(p);
    lv_obj_set_size(b, w, 44);
    lv_obj_set_style_radius(b, 14, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, t);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    return b;
}

// ---------- чтение ----------
static void paginate(void)
{
    g_pages = 0;
    size_t off = 0;
    while (off < g_len && g_pages < PAGES_MAX) {
        g_page_off[g_pages++] = (uint32_t)off;
        size_t end = off + PAGE_BYTES;
        if (end >= g_len) { off = g_len; break; }
        size_t cut = end;                                         // режем по абзацу или пробелу, если они рядом
        while (cut > off + PAGE_BYTES / 2 && g_text[cut] != '\n' && g_text[cut] != ' ') cut--;
        if (cut == off + PAGE_BYTES / 2) { cut = end; while (cut > off && ((unsigned char)g_text[cut] & 0xC0) == 0x80) cut--; }
        off = cut;
        while (off < g_len && (g_text[off] == '\n' || g_text[off] == ' ')) off++;
    }
    if (g_pages == PAGES_MAX && off < g_len) g_page_off[g_pages] = (uint32_t)g_len;   // остаток сверх лимита страниц не показываем
    else g_page_off[g_pages] = (uint32_t)g_len;
    if (g_pages == 0) { g_page_off[0] = 0; g_pages = 1; g_page_off[1] = 0; }
}

static void show_page(void)
{
    size_t a = g_page_off[g_page], b = (g_page + 1 < g_pages) ? g_page_off[g_page + 1] : g_page_off[g_pages];
    char *chunk = malloc(b - a + 1);
    if (!chunk) return;
    memcpy(chunk, g_text + a, b - a);
    chunk[b - a] = '\0';
    lv_label_set_text(g_text_lbl, chunk);
    free(chunk);
    char pos[24];
    snprintf(pos, sizeof pos, "%d / %d", g_page + 1, g_pages);
    lv_label_set_text(g_pos_lbl, pos);
    lv_obj_scroll_to_y(g_view_body, 0, LV_ANIM_OFF);
}

static void prev_cb(lv_event_t *e) { LV_UNUSED(e); if (g_page > 0) { g_page--; show_page(); } }
static void next_cb(lv_event_t *e) { LV_UNUSED(e); if (g_page + 1 < g_pages) { g_page++; show_page(); } }

static void view_deleted_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    free(g_text); g_text = NULL; g_len = 0;
    g_text_lbl = g_pos_lbl = g_view_body = NULL;
}

static void build_list(void);
static void build_async(void *ud) { LV_UNUSED(ud); build_list(); }

static void view_back_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    lv_screen_load_anim(g_list_scr, LV_SCREEN_LOAD_ANIM_MOVE_RIGHT, 200, 0, true);
}

static void del_confirm_cb(bool ok, void *ud)
{
    LV_UNUSED(ud);
    if (!ok) return;
    notes_delete(g_cur_id);
    lv_screen_load_anim(g_list_scr, LV_SCREEN_LOAD_ANIM_MOVE_RIGHT, 200, 0, true);
    lv_async_call(build_async, NULL);
}

static void del_cb(lv_event_t *e) { LV_UNUSED(e); sys_confirm("Удалить заметку?", "Она пропадёт с часов.", del_confirm_cb, NULL); }

static void item_cb(lv_event_t *e)
{
    uint32_t id = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    size_t len = 0;
    char *t = notes_read(id, &len);
    if (!t) { sys_toast("Не удалось открыть"); return; }
    g_cur_id = id;
    char *nl = memchr(t, '\n', len);
    size_t head = nl ? (size_t)(nl - t) : len;
    char title[NOTE_TITLE_MAX + 1];
    size_t k = head < NOTE_TITLE_MAX ? head : NOTE_TITLE_MAX;
    while (k > 0 && k < head && ((unsigned char)t[k] & 0xC0) == 0x80) k--;
    memcpy(title, t, k); title[k] = '\0';
    size_t skip = nl ? head + 1 : len;                              // тело - всё после первой строки
    g_len = len - skip;
    g_text = malloc(g_len + 1);
    if (!g_text) { free(t); sys_toast("Не хватает памяти"); return; }
    memcpy(g_text, t + skip, g_len); g_text[g_len] = '\0';
    free(t);
    paginate();
    g_page = 0;

    lv_obj_t *scr = sys_screen_create(title[0] ? title : "Заметка", view_back_cb, &g_view_body);
    lv_obj_add_event_cb(scr, view_deleted_cb, LV_EVENT_DELETE, NULL);
    g_text_lbl = label(g_view_body, "", 0xE5E7EB, NULL);
    g_pos_lbl = label(g_view_body, "", 0x9CA3AF, WATCH_FONT_SMALL);
    lv_obj_set_style_text_align(g_pos_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *row = lv_obj_create(g_view_body);
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    button(row, LV_SYMBOL_LEFT, 0x374151, prev_cb, 90);
    button(row, LV_SYMBOL_RIGHT, 0x374151, next_cb, 90);
    button(g_view_body, "Удалить", 0xB91C1C, del_cb, lv_pct(100));
    show_page();
    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
}

// ---------- список ----------
static void build_list(void)
{
    if (!g_list_body) return;
    lv_obj_clean(g_list_body);
    note_info_t *l = malloc(sizeof *l * NOTES_MAX);
    int n = l ? notes_list(l, NOTES_MAX) : 0;
    if (n == 0) { label(g_list_body, "Нет заметок. Отправьте текст из приложения на телефоне.", 0x9CA3AF, NULL); free(l); return; }
    for (int i = 0; i < n; i++) {
        lv_obj_t *b = lv_button_create(g_list_body);
        lv_obj_set_size(b, lv_pct(100), LV_SIZE_CONTENT);
        lv_obj_set_style_radius(b, 14, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x1F2937), 0);
        lv_obj_set_style_pad_all(b, 10, 0);
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(b, 2, 0);
        char tb[32] = "";
        if (l[i].ts) clock_format_epoch(l[i].ts, tb, sizeof tb);
        label(b, tb, 0xFACC15, WATCH_FONT_SMALL);
        lv_obj_t *t = label(b, l[i].title[0] ? l[i].title : "(без названия)", 0xFFFFFF, NULL);
        lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
        lv_obj_set_height(t, 26);
        lv_obj_add_event_cb(b, item_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)l[i].id);
    }
    free(l);
}

void notes_open(lv_obj_t *launcher)
{
    g_launcher = launcher;
    g_list_scr = sys_screen_create_root("Заметки", back_cb, &g_list_body);
    lv_obj_add_event_cb(g_list_scr, list_deleted_cb, LV_EVENT_DELETE, NULL);
    build_list();
    lv_screen_load_anim(g_list_scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
}
