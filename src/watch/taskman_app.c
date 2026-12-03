// taskman_app.c - «Диспетчер» в духе диспетчера задач Windows. Три вкладки:
//   Процессы         потоки FreeRTOS: состояние, остаток стека, доля ЦП (plat_tasks), сверху сводка ЦП/память/PSRAM;
//   Производительность  графики ЦП и свободной внутренней RAM за последнюю минуту, максимальный свободный блок и
//                    фрагментация (почему не выделяется 512 байт, когда «свободно» ещё есть), PSRAM, режим экономии памяти;
//   Службы           реестр services.h: состояние каждой службы, нажатие останавливает или запускает её вручную;
//                    ниже - кто сейчас держит датчики движения (sensors.h).
// Опрос идёт раз в секунду и только пока экран открыт. Потоки - только просмотр: останавливать системные задачи FreeRTOS
// на ходу нельзя (общая куча, нет изоляции), безопасно управляются именно службы реестра.
#include "taskman_app.h"
#include "memguard.h"
#include "plat.h"
#include "sensors.h"
#include "services.h"
#include "sys_ui.h"
#include "watch_fonts.h"
#include "ws_style.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NTABS     3
#define NROWS     14       // строк таблицы потоков
#define MAXT      24       // потоков за один опрос
#define HIST      60       // точек на графике (по секунде)
#define STACK_LOW 512      // меньше этого остатка стека - красным

typedef struct { lv_obj_t *row, *name, *state, *stack, *cpu; } trow_t;
typedef struct { lv_obj_t *row, *name, *status, *action; } srow_t;

static lv_obj_t *g_launcher, *scr;
static lv_obj_t *tab_btn[NTABS], *page[NTABS];
static int       cur_tab;
static lv_obj_t *sum_val[3];                               // ЦП, внутренняя RAM, PSRAM
static trow_t    trows[NROWS];
static lv_obj_t *proc_more;
static lv_obj_t *cpu_val, *cpu_chart, *ram_val, *ram_chart, *ram_largest, *ram_min, *ram_frag, *ram_guard, *ram_hint;
static lv_obj_t *psram_val, *psram_bar;
static lv_chart_series_t *cpu_ser, *ram_ser;
static srow_t    srows[SERVICES_MAX];
static unsigned  nsrows;
static lv_obj_t *sens_label;
static lv_timer_t *tick;
static size_t    ram_total, psram_total;

static void set_txt(lv_obj_t *l, const char *t)
{
    if (l && strcmp(lv_label_get_text(l), t) != 0) lv_label_set_text(l, t);
}

static void set_col(lv_obj_t *l, uint32_t c)
{
    if (l) lv_obj_set_style_text_color(l, lv_color_hex(c), 0);
}

static void fmt_size(char *b, size_t n, size_t bytes)
{
    if (bytes >= 1024u * 1024u) snprintf(b, n, "%.1f МБ", (double)bytes / (1024.0 * 1024.0));
    else                        snprintf(b, n, "%.1f КБ", (double)bytes / 1024.0);
}

static lv_obj_t *mk_label(lv_obj_t *p, const lv_font_t *f, uint32_t col, const char *t)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_label_set_text(l, t);
    return l;
}

static lv_obj_t *mk_row(lv_obj_t *p, int h)
{
    lv_obj_t *r = lv_obj_create(p);
    lv_obj_remove_style_all(r);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(r, lv_pct(100), h > 0 ? h : LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return r;
}

static lv_obj_t *mk_page(lv_obj_t *body)
{
    lv_obj_t *p = lv_obj_create(body);
    lv_obj_remove_style_all(p);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(p, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(p, 10, 0);
    return p;
}

// Строка «название - значение» внутри карточки; возвращает метку значения.
static lv_obj_t *kv_row(lv_obj_t *card, const char *title)
{
    lv_obj_t *r = mk_row(card, 0);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    mk_label(r, WATCH_FONT_SMALL, WS_TEXT2, title);
    return mk_label(r, WATCH_FONT_SMALL, 0xFFFFFF, "-");
}

static lv_obj_t *mk_chart(lv_obj_t *card, int max_y, uint32_t col, lv_chart_series_t **ser)
{
    lv_obj_t *c = lv_chart_create(card);
    lv_obj_set_size(c, lv_pct(100), 84);
    lv_chart_set_type(c, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(c, HIST);
    lv_chart_set_range(c, LV_CHART_AXIS_PRIMARY_Y, 0, max_y);
    lv_chart_set_div_line_count(c, 3, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(c, 0, 0);
    lv_obj_set_style_pad_all(c, 0, 0);
    lv_obj_set_style_line_color(c, lv_color_hex(0x2A2A2E), LV_PART_MAIN);
    lv_obj_set_style_size(c, 0, 0, LV_PART_INDICATOR);
    lv_obj_set_style_line_width(c, 3, LV_PART_ITEMS);
    *ser = lv_chart_add_series(c, lv_color_hex(col), LV_CHART_AXIS_PRIMARY_Y);
    return c;
}

// ---------- вкладки ----------
static void select_tab(int i)
{
    cur_tab = i;
    for (int k = 0; k < NTABS; k++) {
        if (!tab_btn[k] || !page[k]) continue;
        bool on = k == i;
        lv_obj_set_style_bg_color(tab_btn[k], lv_color_hex(on ? WS_FILL2 : WS_CARD), 0);
        lv_obj_t *l = lv_obj_get_child(tab_btn[k], 0);
        if (l) set_col(l, on ? 0xFFFFFF : WS_TEXT2);
        if (on) lv_obj_remove_flag(page[k], LV_OBJ_FLAG_HIDDEN);
        else    lv_obj_add_flag(page[k], LV_OBJ_FLAG_HIDDEN);
    }
}

static void tab_cb(lv_event_t *e)
{
    select_tab((int)(intptr_t)lv_event_get_user_data(e));
}

static lv_obj_t *mk_tab(lv_obj_t *bar, const char *text, int idx)
{
    lv_obj_t *b = lv_button_create(bar);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_height(b, 40);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_style_radius(b, 20, 0);
    lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_add_event_cb(b, tab_cb, LV_EVENT_CLICKED, (void *)(intptr_t)idx);
    lv_obj_t *l = mk_label(b, WATCH_FONT_SMALL, WS_TEXT2, text);
    lv_obj_center(l);
    return b;
}

// ---------- «Процессы» ----------
static void build_stat(lv_obj_t *row, int idx, const char *caption)
{
    lv_obj_t *c = ws_card(row);
    lv_obj_set_width(c, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(c, 1);
    lv_obj_set_style_pad_all(c, 10, 0);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, 2, 0);
    sum_val[idx] = mk_label(c, WATCH_FONT_BOLD_S, 0xFFFFFF, "-");
    mk_label(c, WATCH_FONT_SMALL, WS_TEXT2, caption);
}

static void build_procs(lv_obj_t *p)
{
    lv_obj_t *card = ws_card(p);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 4, 0);
    lv_obj_set_style_pad_all(card, 10, 0);

    lv_obj_t *h = mk_row(card, 26);
    lv_obj_t *n = mk_label(h, WATCH_FONT_SMALL, WS_TEXT2, "Поток");
    lv_obj_set_flex_grow(n, 1);
    lv_obj_t *s1 = mk_label(h, WATCH_FONT_SMALL, WS_TEXT2, "Сост.");
    lv_obj_set_width(s1, 52);
    lv_obj_t *s2 = mk_label(h, WATCH_FONT_SMALL, WS_TEXT2, "Стек");
    lv_obj_set_width(s2, 76);
    lv_obj_set_style_text_align(s2, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_t *s3 = mk_label(h, WATCH_FONT_SMALL, WS_TEXT2, "ЦП");
    lv_obj_set_width(s3, 48);
    lv_obj_set_style_text_align(s3, LV_TEXT_ALIGN_RIGHT, 0);

    for (int i = 0; i < NROWS; i++) {
        trow_t *t = &trows[i];
        t->row = mk_row(card, 30);
        t->name = mk_label(t->row, WATCH_FONT_SMALL, 0xFFFFFF, "");
        lv_label_set_long_mode(t->name, LV_LABEL_LONG_DOT);
        lv_obj_set_flex_grow(t->name, 1);
        t->state = mk_label(t->row, WATCH_FONT_SMALL, WS_TEXT2, "");
        lv_obj_set_width(t->state, 52);
        t->stack = mk_label(t->row, WATCH_FONT_SMALL, 0xFFFFFF, "");
        lv_obj_set_width(t->stack, 76);
        lv_obj_set_style_text_align(t->stack, LV_TEXT_ALIGN_RIGHT, 0);
        t->cpu = mk_label(t->row, WATCH_FONT_SMALL, 0xFFFFFF, "");
        lv_obj_set_width(t->cpu, 48);
        lv_obj_set_style_text_align(t->cpu, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_add_flag(t->row, LV_OBJ_FLAG_HIDDEN);
    }
    proc_more = mk_label(card, WATCH_FONT_SMALL, WS_TEXT2, "");
    lv_label_set_long_mode(proc_more, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(proc_more, lv_pct(100));
}

static bool is_idle(const plat_task_t *t) { return strncmp(t->name, "IDLE", 4) == 0; }

static int cmp_task(const void *a, const void *b)
{
    const plat_task_t *x = a, *y = b;
    if (is_idle(x) != is_idle(y)) return is_idle(x) ? 1 : -1;          // простой ядра - в конец, как «Бездействие системы» в Windows
    if (x->cpu_pct != y->cpu_pct) return y->cpu_pct - x->cpu_pct;
    return strcmp(x->name, y->name);
}

static const char *state_text(char s)
{
    switch (s) {
    case 'R': return "раб.";
    case 'r': return "готов";
    case 'B': return "ждёт";
    case 'S': return "пауза";
    case 'D': return "удал.";
    default:  return "?";
    }
}

static void update_procs(const plat_task_t *ts, int n)
{
    char b[64];
    for (int i = 0; i < NROWS; i++) {
        trow_t *t = &trows[i];
        if (i >= n) { lv_obj_add_flag(t->row, LV_OBJ_FLAG_HIDDEN); continue; }
        lv_obj_remove_flag(t->row, LV_OBJ_FLAG_HIDDEN);
        if (is_idle(&ts[i])) {                                            // «IDLE0» -> «Простой · ядро 0»
            snprintf(b, sizeof b, "Простой · ядро %s", ts[i].name + 4);
            set_txt(t->name, b);
        } else set_txt(t->name, ts[i].name);
        set_txt(t->state, state_text(ts[i].state));
        fmt_size(b, sizeof b, ts[i].stack_min_free);
        set_txt(t->stack, b);
        set_col(t->stack, ts[i].stack_min_free < STACK_LOW ? WS_RED : 0xFFFFFF);
        if (ts[i].cpu_pct < 0) { set_txt(t->cpu, "-"); set_col(t->cpu, WS_TEXT2); }
        else {
            snprintf(b, sizeof b, "%d%%", ts[i].cpu_pct);
            set_txt(t->cpu, b);
            set_col(t->cpu, is_idle(&ts[i]) ? WS_TEXT2 : ts[i].cpu_pct >= 50 ? WS_RED : ts[i].cpu_pct >= 20 ? WS_ORANGE : 0xFFFFFF);
        }
    }
    if (n == 0) set_txt(proc_more, "Список потоков недоступен: в прошивке не включён CONFIG_FREERTOS_USE_TRACE_FACILITY.");
    else if (n > NROWS) { snprintf(b, sizeof b, "и ещё потоков: %d", n - NROWS); set_txt(proc_more, b); }
    else set_txt(proc_more, "Стек - наименьший остаток за всё время: красным помечен остаток меньше 0.5 КБ.");
}

// ---------- «Производительность» ----------
static void build_perf(lv_obj_t *p)
{
    lv_obj_t *c1 = ws_card(p);
    lv_obj_set_flex_flow(c1, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c1, 6, 0);
    lv_obj_t *h1 = mk_row(c1, 0);
    lv_obj_set_flex_align(h1, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    mk_label(h1, WATCH_FONT_BOLD_S, 0xFFFFFF, "ЦП");
    cpu_val = mk_label(h1, WATCH_FONT_BOLD_S, WS_GREEN, "-");
    cpu_chart = mk_chart(c1, 100, WS_GREEN, &cpu_ser);

    lv_obj_t *c2 = ws_card(p);
    lv_obj_set_flex_flow(c2, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c2, 6, 0);
    lv_obj_t *h2 = mk_row(c2, 0);
    lv_obj_set_flex_align(h2, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    mk_label(h2, WATCH_FONT_BOLD_S, 0xFFFFFF, "Память");
    ram_val = mk_label(h2, WATCH_FONT_BOLD_S, WS_BLUE, "-");
    int max_kb = (int)(ram_total / 1024);
    ram_chart = mk_chart(c2, max_kb > 0 ? max_kb : 64, WS_BLUE, &ram_ser);
    ram_largest = kv_row(c2, "Самый большой блок");
    ram_min     = kv_row(c2, "Минимум с запуска");
    ram_frag    = kv_row(c2, "Дробление");
    ram_guard   = kv_row(c2, "Экономия памяти");
    ram_hint = mk_label(c2, WATCH_FONT_SMALL, WS_TEXT2, "");
    lv_label_set_long_mode(ram_hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(ram_hint, lv_pct(100));

    lv_obj_t *c3 = ws_card(p);
    lv_obj_set_flex_flow(c3, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c3, 8, 0);
    lv_obj_t *h3 = mk_row(c3, 0);
    lv_obj_set_flex_align(h3, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    mk_label(h3, WATCH_FONT_BOLD_S, 0xFFFFFF, "PSRAM");
    psram_val = mk_label(h3, WATCH_FONT_SMALL, 0xFFFFFF, "-");
    psram_bar = lv_bar_create(c3);
    lv_obj_set_size(psram_bar, lv_pct(100), 8);
    lv_bar_set_range(psram_bar, 0, 100);
    lv_obj_set_style_bg_color(psram_bar, lv_color_hex(0x2A2A2E), 0);
    lv_obj_set_style_bg_color(psram_bar, lv_color_hex(WS_ORANGE), LV_PART_INDICATOR);
}

static void update_perf(const plat_heap_t *h, int cpu)
{
    char b[96];
    if (cpu >= 0) {
        snprintf(b, sizeof b, "%d%%", cpu);
        set_txt(cpu_val, b);
        lv_chart_set_next_value(cpu_chart, cpu_ser, cpu);
    } else set_txt(cpu_val, "н/д");

    if (h->int_free > 0) {
        fmt_size(b, sizeof b, h->int_free);
        strncat(b, " своб.", sizeof b - strlen(b) - 1);
        set_txt(ram_val, b);
        lv_chart_set_next_value(ram_chart, ram_ser, (int32_t)(h->int_free / 1024));
        fmt_size(b, sizeof b, h->int_largest);
        set_txt(ram_largest, b);
        set_col(ram_largest, h->int_largest < 8192 ? WS_RED : 0xFFFFFF);
        fmt_size(b, sizeof b, h->int_min);
        set_txt(ram_min, b);
        int frag = 100 - (int)(h->int_largest * 100 / h->int_free);
        if (frag < 0) frag = 0;
        snprintf(b, sizeof b, "%d%%", frag);
        set_txt(ram_frag, b);
        set_col(ram_frag, frag >= 70 ? WS_RED : frag >= 40 ? WS_ORANGE : WS_GREEN);
        set_txt(ram_hint, h->int_largest < 8192
                ? "Свободная память раздроблена: блок крупнее самого большого не выделить, хотя суммарно её ещё хватает."
                : "Дробление - доля свободной памяти, которую нельзя отдать одним куском.");
    } else {
        set_txt(ram_val, "н/д");
        set_txt(ram_largest, "н/д");
        set_txt(ram_min, "н/д");
        set_txt(ram_frag, "н/д");
        set_txt(ram_hint, "Куча не измеряется (симулятор). WATCH_SIM_HEAP=1 включает условные значения.");
    }
    set_txt(ram_guard, memguard_active() ? "включена" : "выключена");
    set_col(ram_guard, memguard_active() ? WS_ORANGE : 0xFFFFFF);

    if (psram_total > 0 || h->psram_free > 0) {
        char f[24], t[24];
        fmt_size(f, sizeof f, h->psram_free);
        if (psram_total > 0) {
            fmt_size(t, sizeof t, psram_total);
            snprintf(b, sizeof b, "%s из %s свободно", f, t);
            lv_bar_set_value(psram_bar, (int)(100 - h->psram_free * 100 / psram_total), LV_ANIM_OFF);
        } else snprintf(b, sizeof b, "%s свободно", f);
        set_txt(psram_val, b);
    } else {
        set_txt(psram_val, "н/д");
        lv_bar_set_value(psram_bar, 0, LV_ANIM_OFF);
    }
}

static void update_summary(const plat_heap_t *h, int cpu)
{
    char b[32];
    if (cpu >= 0) snprintf(b, sizeof b, "%d%%", cpu); else snprintf(b, sizeof b, "н/д");
    set_txt(sum_val[0], b);
    if (h->int_free > 0) fmt_size(b, sizeof b, h->int_free); else snprintf(b, sizeof b, "н/д");
    set_txt(sum_val[1], b);
    if (h->psram_free > 0) fmt_size(b, sizeof b, h->psram_free); else snprintf(b, sizeof b, "н/д");
    set_txt(sum_val[2], b);
}

// ---------- «Службы» ----------
static void svc_confirm_cb(bool ok, void *ud)
{
    if (!ok) return;
    unsigned i = (unsigned)(uintptr_t)ud;
    services_set_user_stopped(i, !services_user_stopped(i));
}

static void svc_click_cb(lv_event_t *e)
{
    unsigned i = (unsigned)(uintptr_t)lv_event_get_user_data(e);
    if (i >= services_count()) return;
    bool stopped = services_user_stopped(i);
    sys_confirm(stopped ? "Запустить службу?" : "Остановить службу?", services_name(i), svc_confirm_cb, (void *)(uintptr_t)i);
}

static void build_services(lv_obj_t *p)
{
    nsrows = services_count() < SERVICES_MAX ? services_count() : SERVICES_MAX;
    for (unsigned i = 0; i < nsrows; i++) {
        lv_obj_t *card = ws_card(p);
        lv_obj_set_style_pad_all(card, 12, 0);
        lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(card, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(card, svc_click_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        lv_obj_t *col = lv_obj_create(card);
        lv_obj_remove_style_all(col);
        lv_obj_remove_flag(col, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_height(col, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(col, 1);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(col, 2, 0);
        srows[i].row = card;
        srows[i].name = mk_label(col, WATCH_FONT_BOLD_S, 0xFFFFFF, services_name(i));
        srows[i].status = mk_label(col, WATCH_FONT_SMALL, WS_GREEN, "");
        srows[i].action = mk_label(card, WATCH_FONT_SMALL, WS_TEXT2, "");
    }
    lv_obj_t *c = ws_card(p);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, 4, 0);
    mk_label(c, WATCH_FONT_BOLD_S, 0xFFFFFF, "Датчики движения используют");
    sens_label = mk_label(c, WATCH_FONT_SMALL, WS_TEXT2, "-");
    lv_label_set_long_mode(sens_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(sens_label, lv_pct(100));
}

static void update_services(void)
{
    for (unsigned i = 0; i < nsrows; i++) {
        bool user = services_user_stopped(i);
        bool act = services_is_active(i);
        if (user)      { set_txt(srows[i].status, "Остановлена вами"); set_col(srows[i].status, WS_ORANGE); }
        else if (act)  { set_txt(srows[i].status, "Работает"); set_col(srows[i].status, WS_GREEN); }
        else           { set_txt(srows[i].status, services_shed_is_on() ? "Пауза: не хватает памяти" : "Приостановлена"); set_col(srows[i].status, WS_TEXT2); }
        set_txt(srows[i].action, user ? "Запустить" : "Остановить");
    }
    char b[96] = "";
    unsigned n = sensors_sub_count();
    for (unsigned i = 0; i < n; i++) {
        const char *o = sensors_owner(i);
        if (!o) continue;
        if (b[0]) strncat(b, ", ", sizeof b - strlen(b) - 1);
        strncat(b, o, sizeof b - strlen(b) - 1);
    }
    set_txt(sens_label, b[0] ? b : "никто (датчики выключены)");
}

// ---------- каркас ----------
static void tick_cb(lv_timer_t *t)
{
    LV_UNUSED(t);
    if (!scr) return;
    plat_heap_t h;
    plat_heap_stats(&h);
    plat_task_t ts[MAXT];
    int cpu = -1;
    int n = plat_tasks(ts, MAXT, &cpu);
    qsort(ts, (size_t)n, sizeof ts[0], cmp_task);
    update_summary(&h, cpu);
    update_perf(&h, cpu);
    update_procs(ts, n);
    update_services();
}

static void deleted_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (tick) { lv_timer_delete(tick); tick = NULL; }
    scr = NULL;
    memset(tab_btn, 0, sizeof tab_btn);
    memset(page, 0, sizeof page);
    memset(trows, 0, sizeof trows);
    memset(srows, 0, sizeof srows);
    memset(sum_val, 0, sizeof sum_val);
    nsrows = 0;
    cpu_val = cpu_chart = ram_val = ram_chart = ram_largest = ram_min = ram_frag = ram_guard = ram_hint = NULL;
    psram_val = psram_bar = proc_more = sens_label = NULL;
}

static void back_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    lv_screen_load_anim(g_launcher, sys_exit_anim(), 200, 0, true);
}

void taskman_open(lv_obj_t *launcher)
{
    g_launcher = launcher;
    plat_sysinfo_t si;
    plat_sysinfo(&si);
    ram_total = si.heap_total;
    psram_total = si.psram_total;

    lv_obj_t *body;
    scr = sys_screen_create_root("Диспетчер", back_cb, &body);
    lv_obj_add_event_cb(scr, deleted_cb, LV_EVENT_DELETE, NULL);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(body, 10, 0);

    lv_obj_t *sum = mk_row(body, 0);                 // сводка сверху: видна на любой вкладке
    lv_obj_set_style_pad_column(sum, 8, 0);
    lv_obj_set_flex_align(sum, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    build_stat(sum, 0, "ЦП");
    build_stat(sum, 1, "Память");
    build_stat(sum, 2, "PSRAM");

    lv_obj_t *bar = mk_row(body, 0);
    lv_obj_set_style_pad_column(bar, 6, 0);
    tab_btn[0] = mk_tab(bar, "Процессы", 0);
    tab_btn[1] = mk_tab(bar, "Нагрузка", 1);
    tab_btn[2] = mk_tab(bar, "Службы", 2);

    page[0] = mk_page(body);
    page[1] = mk_page(body);
    page[2] = mk_page(body);
    build_procs(page[0]);
    build_perf(page[1]);
    build_services(page[2]);
    select_tab(0);

    tick_cb(NULL);
    tick = lv_timer_create(tick_cb, 1000, NULL);
    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
}
