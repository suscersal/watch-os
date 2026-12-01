// update_app.c - экран «Обновление»: версия, «Проверить», «Установить», полоса прогресса.
// Сеть блокирующая (как в установщике приложений): перед каждым долгим шагом рисуем статус, а во время загрузки
// обновляем полосу из колбэка прогресса (lv_refr_now). Пока идёт загрузка, касания не обрабатываются.
#include "update_app.h"
#include <stdio.h>
#include <string.h>
#include "plat.h"
#include "power.h"
#include "sync_proto.h"
#include "sys_ui.h"
#include "update.h"
#include "update_note.h"
#include "update_res.h"
#include "watch_fonts.h"
#include "ws_style.h"

static lv_obj_t *g_launcher, *scr, *status_lbl, *bar, *btn_check, *btn_inst, *btn_res, *btn_res_inst;
static update_info_t g_info;
static bool          g_have;
static update_res_set_t g_res;       // найденные в релизе ресурсы (assets/blob)
static bool          g_res_have;

static void set_status(const char *t, uint32_t color)
{
    if (!status_lbl) return;
    lv_label_set_text(status_lbl, t);
    lv_obj_set_style_text_color(status_lbl, lv_color_hex(color), 0);
}

static void deleted_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    scr = status_lbl = bar = btn_check = btn_inst = btn_res = btn_res_inst = NULL;
    g_have = false;
    g_res_have = false;
    power_keep_awake(false);
}

static void back_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    sys_confirm_close();
    lv_screen_load_anim(g_launcher, sys_exit_anim(), 200, 0, true);   // экран удаляется
}

static void show(lv_obj_t *o, bool on)
{
    if (!o) return;
    if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static void err_text(int r, const char *net_err, char *b, size_t n)
{
    switch (r) {
    case UPD_E_NET:     snprintf(b, n, "Нет связи с GitHub: %s", net_err); break;
    case UPD_E_NOOTA:   snprintf(b, n, "Обновление по воздуху недоступно на этом устройстве (симулятор)"); break;
    case UPD_E_BATTERY: snprintf(b, n, "Заряд ниже %d%%: поставьте часы на зарядку", SYNC_FW_MIN_BATTERY); break;
    case UPD_E_SIZE:    snprintf(b, n, "В релизе некорректный размер файла"); break;
    case UPD_E_HASH:    snprintf(b, n, "Контрольная сумма не совпала, файл повреждён. Попробуйте ещё раз"); break;
    case UPD_E_WRITE:   snprintf(b, n, "Не удалось записать прошивку во флеш"); break;
    case UPD_E_FORMAT:  snprintf(b, n, "В релизе нет подходящего файла (%s)", net_err); break;
    case UPD_E_SPACE:   snprintf(b, n, "Не хватает места во флеше"); break;
    default:            snprintf(b, n, "Ошибка %d", r); break;
    }
}

static void check_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    show(btn_inst, false);
    show(btn_res_inst, false);
    set_status("Проверяю…", WS_TEXT2);
    lv_refr_now(NULL);                                    // update_check блокирующий: сначала рисуем статус

    char err[96] = "", msg[192];
    update_info_t u;
    int r = update_check(&u, err, sizeof err);
    if (r != UPD_OK) { err_text(r, err, msg, sizeof msg); set_status(msg, WS_RED); return; }

    plat_sysinfo_t si;
    plat_sysinfo(&si);
    g_info = u;
    g_have = true;
    bool inst = update_is_installed(&u, si.version);
    int  same = update_running_matches(&u);               // по хешу образа: надёжнее строки версии
    if (same >= 0) inst = (same == 1);
    if (inst) {
        snprintf(msg, sizeof msg, "Установлена последняя версия\n%s\nУ вас: %.24s", u.tag, si.version[0] ? si.version : "?");
        set_status(msg, WS_GREEN);
        return;
    }
    snprintf(msg, sizeof msg, "Доступна %s\n%.1f МБ%s\nУ вас: %.24s", u.tag, (double)u.size / (1024.0 * 1024.0), u.prerelease ? ", тестовая сборка" : "", si.version[0] ? si.version : "?");
    set_status(msg, WS_ORANGE);
    show(btn_inst, true);
}

static int g_last_pct;

static void progress_cb(uint32_t done, uint32_t total, void *ud)
{
    LV_UNUSED(ud);
    int pct = total ? (int)((uint64_t)done * 100 / total) : 0;
    if (pct == g_last_pct || !bar) return;                // перерисовываем только при смене процента
    g_last_pct = pct;
    lv_bar_set_value(bar, pct, LV_ANIM_OFF);
    char b[48];
    snprintf(b, sizeof b, "Загрузка %d%%", pct);
    set_status(b, WS_TEXT2);
    lv_refr_now(NULL);
}

static void do_install(void)
{
    show(btn_check, false);
    show(btn_inst, false);
    show(btn_res, false);
    show(btn_res_inst, false);
    g_last_pct = -1;
    lv_bar_set_value(bar, 0, LV_ANIM_OFF);
    show(bar, true);
    set_status("Подготовка…", WS_TEXT2);               // ota_begin стирает слот: это несколько секунд
    lv_refr_now(NULL);
    power_keep_awake(true);                            // экран не гаснет, пока идёт обновление

    char err[96] = "", msg[192];
    int r = update_install(&g_info, progress_cb, NULL, err, sizeof err);
    if (r == UPD_OK) {
        update_note_mark();                            // после перезагрузки покажем «Обновлено до …» (или об откате)
        lv_bar_set_value(bar, 100, LV_ANIM_OFF);
        set_status("Готово. Часы перезагрузятся", WS_GREEN);
        return;
    }
    power_keep_awake(false);
    err_text(r, err, msg, sizeof msg);
    set_status(msg, WS_RED);
    show(bar, false);
    show(btn_check, true);
}

static void confirm_cb(bool ok, void *ud)
{
    LV_UNUSED(ud);
    if (ok && g_have && scr) do_install();
}

static void install_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (!g_have) return;
    char msg[200];
    snprintf(msg, sizeof msg, "%s\nЧасы перезагрузятся. Не выключайте их и держите Wi-Fi.", g_info.tag);
    sys_confirm("Обновить прошивку?", msg, confirm_cb, NULL);
}

// ---- обновление ресурсов (assets/blob): без перезагрузки, пользовательские данные не затрагиваются

static void res_check_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    show(btn_res_inst, false);
    g_res_have = false;
    set_status("Проверяю ресурсы…", WS_TEXT2);
    lv_refr_now(NULL);

    char err[96] = "", msg[192];
    int r = update_res_check(&g_res, err, sizeof err);
    if (r != UPD_OK) { err_text(r, err, msg, sizeof msg); set_status(msg, WS_RED); return; }
    if (g_res.need_count == 0) {
        snprintf(msg, sizeof msg, "Ресурсы актуальны\n%s", g_res.tag);
        set_status(msg, WS_GREEN);
        return;
    }
    g_res_have = true;
    snprintf(msg, sizeof msg, "Обновить ресурсы: %d шт., %.1f МБ\n%s", g_res.need_count, (double)g_res.need_bytes / (1024.0 * 1024.0), g_res.tag);
    set_status(msg, WS_ORANGE);
    show(btn_res_inst, true);
}

static void do_res_install(void)
{
    show(btn_check, false);
    show(btn_res, false);
    show(btn_res_inst, false);
    g_last_pct = -1;
    lv_bar_set_value(bar, 0, LV_ANIM_OFF);
    show(bar, true);
    set_status("Загрузка 0%", WS_TEXT2);
    lv_refr_now(NULL);

    char err[96] = "", msg[192];
    int done = 0;
    int r = update_res_install(&g_res, progress_cb, NULL, &done, err, sizeof err);
    show(btn_check, true);
    show(btn_res, true);
    if (r == UPD_OK) {
        lv_bar_set_value(bar, 100, LV_ANIM_OFF);
        snprintf(msg, sizeof msg, "Готово: обновлено файлов %d", done);
        set_status(msg, WS_GREEN);
        g_res_have = false;
        return;
    }
    err_text(r, err, msg, sizeof msg - 40);
    char full[240];
    snprintf(full, sizeof full, "%s\nОбновлено до ошибки: %d", msg, done);
    set_status(full, WS_RED);
    show(bar, false);
}

static void res_confirm_cb(bool ok, void *ud)
{
    LV_UNUSED(ud);
    if (ok && g_res_have && scr) do_res_install();
}

static void res_install_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (!g_res_have) return;
    char msg[200];
    snprintf(msg, sizeof msg, "%d файлов, %.1f МБ. Ваши данные не затрагиваются. Держите Wi-Fi.", g_res.need_count, (double)g_res.need_bytes / (1024.0 * 1024.0));
    sys_confirm("Обновить ресурсы?", msg, res_confirm_cb, NULL);
}

static lv_obj_t *mk_btn(lv_obj_t *parent, const char *text, uint32_t color, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, lv_pct(100), 52);
    lv_obj_set_style_radius(b, 14, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    return b;
}

void update_open(lv_obj_t *launcher)
{
    g_launcher = launcher;
    lv_obj_t *body;
    scr = sys_screen_create_root("Обновление", back_cb, &body);
    lv_obj_add_event_cb(scr, deleted_cb, LV_EVENT_DELETE, NULL);
    g_have = false;

    plat_sysinfo_t si;
    plat_sysinfo(&si);
    lv_obj_t *card = ws_card(body);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 4, 0);
    lv_obj_t *t = lv_label_create(card);
    lv_label_set_text(t, "Установлена версия");
    lv_obj_set_style_text_font(t, WATCH_FONT_SMALL, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(WS_TEXT2), 0);
    lv_obj_t *v = lv_label_create(card);
    lv_label_set_text(v, si.version[0] ? si.version : "неизвестно");
    lv_obj_set_style_text_color(v, lv_color_white(), 0);
    lv_obj_t *src = lv_label_create(card);
    lv_label_set_long_mode(src, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(src, lv_pct(100));
    lv_label_set_text(src, "Источник: GitHub, " UPDATE_REPO);
    lv_obj_set_style_text_font(src, WATCH_FONT_SMALL, 0);
    lv_obj_set_style_text_color(src, lv_color_hex(WS_TEXT2), 0);

    status_lbl = lv_label_create(body);
    lv_label_set_long_mode(status_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(status_lbl, lv_pct(100));
    lv_label_set_text(status_lbl, "");

    bar = lv_bar_create(body);
    lv_obj_set_size(bar, lv_pct(100), 12);
    lv_bar_set_range(bar, 0, 100);
    lv_obj_set_style_bg_color(bar, lv_color_hex(WS_FILL2), 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(WS_GREEN), LV_PART_INDICATOR);
    lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);

    btn_check = mk_btn(body, "Проверить обновления", WS_BLUE, check_cb);
    btn_inst  = mk_btn(body, "Установить", 0x22A447, install_cb);
    lv_obj_add_flag(btn_inst, LV_OBJ_FLAG_HIDDEN);
    btn_res      = mk_btn(body, "Обновить ресурсы", WS_FILL2, res_check_cb);
    btn_res_inst = mk_btn(body, "Скачать ресурсы", 0x22A447, res_install_cb);
    lv_obj_add_flag(btn_res_inst, LV_OBJ_FLAG_HIDDEN);

    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);   // лаунчер не удаляем
}
