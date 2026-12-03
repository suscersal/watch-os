#include "power.h"
#include "cJSON.h"
#include "clock.h"
#include "fs.h"
#include "plat.h"
#include "services.h"
#include "sys_ui.h"
#include "watch_fonts.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef ESP_PLATFORM
#include "sdkconfig.h"      // CONFIG_WATCH_BRIGHTNESS из menuconfig
#endif
#ifndef CONFIG_WATCH_BRIGHTNESS
#define CONFIG_WATCH_BRIGHTNESS 70
#endif

typedef enum { ST_ON, ST_DIM, ST_OFF, ST_AOD } state_t;   // ST_AOD: экран «спит», но показывает время

static int     g_dim_s = 15, g_off_s = 30, g_bright = CONFIG_WATCH_BRIGHTNESS;
static int     g_poweroff_s = 600;   // выключить часы целиком после стольких секунд без действий; 0 - никогда
static state_t g_state = ST_ON;
static lv_obj_t   *g_overlay;
static lv_timer_t *g_timer;
static lv_timer_t *g_freeze;   // отложенная заморозка отрисовки после выключения экрана
static bool      g_raise = true;    // будить экран при подъёме руки (если платформа это умеет)
static bool      g_aod;             // вместо выключения по бездействию показывать AOD
static lv_obj_t *g_aod_lbl;
static int       g_aod_min = -1;   // минута, для которой нарисовано время
static bool      g_keep_awake;      // идёт долгая операция: бездействие не гасит экран
static bool      g_forced_off;      // экран выключен кнопкой: таймер бездействия его не включает
static void      (*g_backend)(int);
static void      (*g_wake_cb)(void);
static char        g_path[96] = "data/power.json";

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static bool dark(state_t s) { return s == ST_OFF || s == ST_AOD; }   // накладка закрывает интерфейс

// off должен наступать позже затемнения
static void normalize(void)
{
    g_bright = clamp(g_bright, 5, 100);
    g_dim_s  = clamp(g_dim_s, 0, 3600);
    g_off_s  = clamp(g_off_s, 0, 3600);
    g_poweroff_s = clamp(g_poweroff_s, 0, 86400);
    if (g_dim_s && g_off_s && g_off_s <= g_dim_s) g_off_s = g_dim_s + 15;
}

static void apply_brightness(void)
{
    if (!g_backend) return;
    int pct = g_state == ST_ON ? g_bright : g_state == ST_DIM ? clamp(g_bright / 4, 3, 100)
                 : g_state == ST_AOD ? clamp(g_bright / 5, 3, 100) : 0;
    g_backend(pct);
}

// Экран выключен: после того как чёрная накладка отрисована, перестаём перерисовывать всё остальное (циферблат,
// строка состояния): иначе процессор и QSPI работают впустую. Касание/кнопка включают отрисовку обратно.
static void freeze_cb(lv_timer_t *t)
{
    LV_UNUSED(t);
    g_freeze = NULL;                                  // таймер одноразовый и удалится сам
    if (dark(g_state)) lv_display_enable_invalidation(NULL, false);
}

// Время в AOD: рисуем раз в минуту. Сдвиг блока по минутам: ±4 px по обеим осям.
static void aod_draw(void)
{
    if (!g_aod_lbl) return;
    struct tm t;
    char b[8] = "--:--";
    int m = 0;
    if (clock_local(&t)) { snprintf(b, sizeof b, "%02d:%02d", t.tm_hour, t.tm_min); m = t.tm_hour * 60 + t.tm_min; }
    g_aod_min = m;
    lv_label_set_text(g_aod_lbl, b);
    lv_obj_align(g_aod_lbl, LV_ALIGN_CENTER, (m % 9) - 4, ((m / 9) % 9) - 4);
}

static void set_state(state_t s)
{
    if (s == g_state) return;
    state_t prev = g_state;
    g_state = s;
    if (g_freeze) { lv_timer_delete(g_freeze); g_freeze = NULL; }
    if (dark(prev) != dark(s)) services_screen_off(dark(s));       // фоновые службы: стоп при выключенном экране, старт при включении
    if (dark(prev)) lv_display_enable_invalidation(NULL, true);   // до показа экрана, чтобы он отрисовался
    if (dark(s)) {
        g_freeze = lv_timer_create(freeze_cb, 400, NULL);
        if (g_freeze) lv_timer_set_repeat_count(g_freeze, 1);
    }
    if (g_overlay) {
        if (dark(s)) lv_obj_remove_flag(g_overlay, LV_OBJ_FLAG_HIDDEN);
        else         lv_obj_add_flag(g_overlay, LV_OBJ_FLAG_HIDDEN);
    }
    if (g_aod_lbl) {
        if (s == ST_AOD) { aod_draw(); lv_obj_remove_flag(g_aod_lbl, LV_OBJ_FLAG_HIDDEN); }
        else             lv_obj_add_flag(g_aod_lbl, LV_OBJ_FLAG_HIDDEN);
    }
    if (g_timer) lv_timer_set_period(g_timer, s == ST_AOD ? 2000 : 500);   // в AOD нужна только смена минуты
    apply_brightness();
    if (dark(prev) && !dark(s)) lv_obj_invalidate(lv_screen_active());
    if (dark(prev) && s == ST_ON && g_wake_cb) g_wake_cb();
}

// Предупреждение о низком заряде: один раз на 15% и один раз на 5%; сбрасывается зарядкой или подъёмом выше 20%.
static void battery_check(void)
{
    static uint32_t last;
    static int warned;                                  // 0 - нет, 1 - показали 15%, 2 - показали 5%
    uint32_t now = lv_tick_get();
    if (last && now - last < 30000) return;
    last = now;
    int pct; bool chg;
    if (!plat_battery(&pct, &chg)) return;
    if (chg || pct > 20) { warned = 0; return; }
    if (dark(g_state)) return;                          // экран выключен: покажем, когда включится
    char msg[96];
    if (pct <= 5 && warned < 2)       { warned = 2; snprintf(msg, sizeof msg, "Батарея %d%% - зарядите", pct); sys_toast(msg); }
    else if (pct <= 15 && warned < 1) { warned = 1; snprintf(msg, sizeof msg, "Низкий заряд: %d%%", pct); sys_toast(msg); }
}

static void tick_cb(lv_timer_t *t)
{
    LV_UNUSED(t);
    battery_check();
    if (g_state == ST_AOD) {                              // сменилась минута: перерисовать время (экран на 400 мс размораживаем)
        struct tm t;
        if (clock_local(&t) && t.tm_hour * 60 + t.tm_min != g_aod_min) {
            lv_display_enable_invalidation(NULL, true);
            aod_draw();
            if (g_freeze) lv_timer_delete(g_freeze);
            g_freeze = lv_timer_create(freeze_cb, 400, NULL);
            if (g_freeze) lv_timer_set_repeat_count(g_freeze, 1);
        }
    }
    uint32_t idle = lv_display_get_inactive_time(NULL) / 1000;
    state_t want = ST_ON;
    if (g_keep_awake && !g_forced_off) lv_display_trigger_activity(NULL);   // сбрасываем счётчик бездействия, пока идёт операция
    if (g_forced_off) want = ST_OFF;
    else if (g_off_s && idle >= (uint32_t)g_off_s)      want = g_aod ? ST_AOD : ST_OFF;
    else if (g_dim_s && idle >= (uint32_t)g_dim_s) want = ST_DIM;
    set_state(want);

    // Полное выключение: часы не трогали g_poweroff_s секунд. Не выключаем при зарядке, во время долгих операций и в AOD
    // (его включают, чтобы экран оставался с временем).
    if (g_poweroff_s && idle >= (uint32_t)g_poweroff_s && !g_keep_awake && g_state != ST_AOD) {
        int pct; bool chg;
        if (plat_battery(&pct, &chg) && chg) return;
        plat_power_off();
    }
}

static void overlay_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    power_wake();    // нажатие пришло на накладку: будим экран; под ней ничего не нажимается
}

static void save(void)
{
    cJSON *o = cJSON_CreateObject();
    if (!o) return;
    cJSON_AddNumberToObject(o, "dim", g_dim_s);
    cJSON_AddNumberToObject(o, "off", g_off_s);
    cJSON_AddNumberToObject(o, "brightness", g_bright);
    cJSON_AddNumberToObject(o, "poweroff", g_poweroff_s);
    cJSON_AddBoolToObject(o, "raise", g_raise);
    cJSON_AddBoolToObject(o, "aod", g_aod);
    char *txt = cJSON_PrintUnformatted(o);
    if (txt) { fs_write_file(g_path, txt, strlen(txt)); free(txt); }
    cJSON_Delete(o);
}

static void load(void)
{
    char *txt = fs_read_file(g_path, 512);
    if (!txt) return;
    cJSON *o = cJSON_ParseWithLength(txt, strlen(txt));
    free(txt);
    if (!cJSON_IsObject(o)) { cJSON_Delete(o); return; }
    const cJSON *v;
    if (cJSON_IsNumber(v = cJSON_GetObjectItemCaseSensitive(o, "dim")))        g_dim_s  = (int)v->valuedouble;
    if (cJSON_IsNumber(v = cJSON_GetObjectItemCaseSensitive(o, "off")))        g_off_s  = (int)v->valuedouble;
    if (cJSON_IsNumber(v = cJSON_GetObjectItemCaseSensitive(o, "brightness"))) g_bright = (int)v->valuedouble;
    if (cJSON_IsNumber(v = cJSON_GetObjectItemCaseSensitive(o, "poweroff"))) g_poweroff_s = (int)v->valuedouble;
    if (cJSON_IsBool(v = cJSON_GetObjectItemCaseSensitive(o, "aod")))        g_aod    = cJSON_IsTrue(v);
    cJSON_Delete(o);
}

void power_init(const char *data_root)
{
    snprintf(g_path, sizeof g_path, "%s/power.json", data_root);
    load();
    normalize();

    if (!g_overlay) {
        g_overlay = lv_obj_create(lv_layer_sys());    // выше всех слоёв, включая блокировку и клавиатуру
        lv_obj_set_size(g_overlay, lv_pct(100), lv_pct(100));
        lv_obj_set_pos(g_overlay, 0, 0);
        lv_obj_set_style_bg_color(g_overlay, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(g_overlay, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(g_overlay, 0, 0);
        lv_obj_set_style_radius(g_overlay, 0, 0);
        lv_obj_set_style_pad_all(g_overlay, 0, 0);
        lv_obj_remove_flag(g_overlay, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(g_overlay, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(g_overlay, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_event_cb(g_overlay, overlay_cb, LV_EVENT_PRESSED, NULL);
        g_aod_lbl = lv_label_create(g_overlay);                 // время для AOD; обычно скрыто
        lv_obj_set_style_text_font(g_aod_lbl, WATCH_FONT_HUGE, 0);
        lv_obj_set_style_text_color(g_aod_lbl, lv_color_hex(0xB0B0B0), 0);
        lv_label_set_text(g_aod_lbl, "--:--");
        lv_obj_add_flag(g_aod_lbl, LV_OBJ_FLAG_HIDDEN);
    }
    if (!g_timer) g_timer = lv_timer_create(tick_cb, 500, NULL);
    g_state = ST_ON;
    apply_brightness();
}

void power_set_backend(void (*set_brightness_pct)(int pct))
{
    g_backend = set_brightness_pct;
    apply_brightness();
}

int  power_get_poweroff_s(void) { return g_poweroff_s; }
void power_set_poweroff_s(int s) { g_poweroff_s = s; normalize(); save(); }

void power_get_settings(int *dim_s, int *off_s, int *brightness_pct)
{
    if (dim_s) *dim_s = g_dim_s;
    if (off_s) *off_s = g_off_s;
    if (brightness_pct) *brightness_pct = g_bright;
}

void power_set_settings(int dim_s, int off_s, int brightness_pct)
{
    g_dim_s = dim_s; g_off_s = off_s; g_bright = brightness_pct;
    normalize();
    save();
    apply_brightness();
}

void power_preview_brightness(int brightness_pct)
{
    g_bright = clamp(brightness_pct, 5, 100);
    apply_brightness();
}

bool power_dimmed(void)     { return g_state == ST_DIM; }
bool power_screen_off(void) { return dark(g_state); }

bool power_screen_forced_off(void) { return g_state == ST_OFF && g_forced_off; }
bool power_raise_enabled(void)     { return g_raise; }
void power_set_raise(bool on)      { g_raise = on; save(); }
bool power_aod_enabled(void)       { return g_aod; }
void power_set_aod(bool on)        { g_aod = on; save(); }

void power_raise_wake(void)
{
    if (!g_raise || g_forced_off) return;
    if (dark(g_state) || g_state == ST_DIM) power_wake();
}

void power_sleep_now(void)
{
    g_forced_off = true;
    set_state(ST_OFF);
}

void power_wake(void)
{
    g_forced_off = false;
    lv_display_trigger_activity(NULL);
    set_state(ST_ON);
}

void power_set_wake_cb(void (*cb)(void)) { g_wake_cb = cb; }

void power_keep_awake(bool on)
{
    if (on == g_keep_awake) return;
    g_keep_awake = on;
    if (on && !g_forced_off) { lv_display_trigger_activity(NULL); set_state(ST_ON); }   // не power_wake(): wake_cb (циферблат) тут не нужен
}
