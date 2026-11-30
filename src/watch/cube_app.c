// cube_app.c - «Куб»: плита (прямоугольный параллелепипед размером с часы) с освещением и перспективой.
// Ориентация берётся из акселерометра: плита всегда лежит горизонтально «в мире», поэтому на экране она наклоняется,
// когда наклоняешь руку. Палец крутит её вокруг своей оси (с инерцией), долгое нажатие сбрасывает поворот.
// Калибровка осей (подпись внизу): две позы (плашмя экраном вверх, затем стоймя верхом экрана вверх), см. tilt.h.
// Рисуем сами в LV_EVENT_DRAW_MAIN (треугольники + линии): буфера под картинку не нужно. Отсечение нелицевых граней
// по нормали, поэтому сортировка не нужна (тело выпуклое). Выход: свайп вправо мимо плиты или полоска «домой».
#include "cube_app.h"
#include "sys_ui.h"
#include "tilt.h"
#include "watch_fonts.h"
#include "ws_style.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define VIEW     300            // квадрат отрисовки, px
#define POLL_MS  50             // 20 кадров/с (плита рисуется быстро: маленькая область)
#define PERSP    620.0f         // расстояние до наблюдателя: меньше - сильнее перспектива
#define HX       70.0f          // половинные размеры плиты
#define HY       95.0f
#define HZ       22.0f
#define CAM_X    0.42f          // «камера» чуть сверху и сбоку: иначе плиту видно только с лица и толщины нет
#define CAM_Y   -0.38f
#define PI_F     3.14159265f

static lv_obj_t   *g_launcher, *scr, *view, *info, *axes, *calib;
static lv_timer_t *tick;
static tilt_t      g_tilt = { 0, 0, 1 };
static float       g_yaw, g_yaw_v;      // поворот пальцем и его скорость, радианы
static bool        g_drag;
static int         g_info_n;
static tilt_cal_state_t g_cal_shown;   // какое состояние калибровки уже отражено в подписи

typedef struct { float x, y, z; } v3;

// Поворот модели: Rx(a) * Ry(b) * Rz(yaw). Нормаль плиты получается равной направлению «вверх» из акселерометра.
static float ca, sa, cb, sb, cy_, sy_, kax, kay, kbx, kby;
static void set_rot(float a, float b, float yaw)
{
    ca = cosf(a); sa = sinf(a); cb = cosf(b); sb = sinf(b); cy_ = cosf(yaw); sy_ = sinf(yaw);
    kax = cosf(CAM_X); kay = sinf(CAM_X); kbx = cosf(CAM_Y); kby = sinf(CAM_Y);
}
static v3 rot(v3 p)
{
    float x1 = p.x * cy_ - p.y * sy_, y1 = p.x * sy_ + p.y * cy_, z1 = p.z;
    float x2 = x1 * cb + z1 * sb,     z2 = -x1 * sb + z1 * cb;
    float x3 = x2, y3 = y1 * ca - z2 * sa, z3 = y1 * sa + z2 * ca;
    float y4 = y3 * kax - z3 * kay, z4 = y3 * kay + z3 * kax;          // камера: Rx, затем Ry
    return (v3){ x3 * kbx + z4 * kby, y4, -x3 * kby + z4 * kbx };
}

typedef struct { int v[4]; v3 n; uint8_t r, g, b; } face_t;
// Вершина i: бит 0 - знак X, бит 1 - знак Y, бит 2 - знак Z (1 = плюс).
static const face_t FACES[6] = {
    { { 4, 5, 7, 6 }, {  0,  0,  1 },  28, 110, 225 },    // лицо (как стекло часов)
    { { 0, 2, 3, 1 }, {  0,  0, -1 },  88,  90, 104 },    // задняя крышка
    { { 1, 3, 7, 5 }, {  1,  0,  0 }, 150, 152, 166 },    // боковые грани: металл
    { { 0, 4, 6, 2 }, { -1,  0,  0 }, 150, 152, 166 },
    { { 2, 6, 7, 3 }, {  0,  1,  0 }, 150, 152, 166 },
    { { 0, 1, 5, 4 }, {  0, -1,  0 }, 150, 152, 166 },
};

static void draw_cb(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_current_target_obj(e), &a);
    float ox = (a.x1 + a.x2) / 2.0f, oy = (a.y1 + a.y2) / 2.0f;

    float nx = g_tilt.x, ny = g_tilt.y, nz = g_tilt.z;
    float m = sqrtf(nx * nx + ny * ny + nz * nz);
    if (m < 0.2f) { nx = 0; ny = 0; nz = 1; m = 1; }          // свободное падение или нет данных: плита лежит ровно
    nx /= m; ny /= m; nz /= m;
    set_rot(atan2f(-ny, nz), asinf(nx > 1 ? 1 : nx < -1 ? -1 : nx), g_yaw);

    lv_point_precise_t sp[8];
    for (int i = 0; i < 8; i++) {
        v3 p = rot((v3){ (i & 1) ? HX : -HX, (i & 2) ? HY : -HY, (i & 4) ? HZ : -HZ });
        float k = PERSP / (PERSP - p.z);
        sp[i].x = ox + p.x * k;
        sp[i].y = oy - p.y * k;                                // на экране Y растёт вниз
    }

    static const float LX = -0.35f, LY = 0.55f, LZ = 0.75f;     // свет сверху-слева-спереди
    float ll = sqrtf(LX * LX + LY * LY + LZ * LZ);

    for (int f = 0; f < 6; f++) {
        v3 n = rot(FACES[f].n);
        if (n.z <= 0.0f) continue;                              // грань смотрит от нас
        float lit = (n.x * LX + n.y * LY + n.z * LZ) / ll;
        float k = 0.30f + 0.70f * (lit > 0 ? lit : 0);
        lv_color_t col = lv_color_make((uint8_t)(FACES[f].r * k), (uint8_t)(FACES[f].g * k), (uint8_t)(FACES[f].b * k));

        lv_draw_triangle_dsc_t t;
        lv_draw_triangle_dsc_init(&t);
        t.color = col;
        t.opa = LV_OPA_COVER;
        const int *q = FACES[f].v;
        t.p[0] = sp[q[0]]; t.p[1] = sp[q[1]]; t.p[2] = sp[q[2]];
        lv_draw_triangle(layer, &t);
        t.p[0] = sp[q[0]]; t.p[1] = sp[q[2]]; t.p[2] = sp[q[3]];
        lv_draw_triangle(layer, &t);

        lv_draw_line_dsc_t d;                                   // диагональ того же цвета: закрывает светлый шов между двумя треугольниками
        lv_draw_line_dsc_init(&d);
        d.color = col;
        d.width = 3;
        d.p1 = sp[q[0]];
        d.p2 = sp[q[2]];
        lv_draw_line(layer, &d);

        lv_draw_line_dsc_t l;                                   // кромка: скрывает шов между треугольниками и делает рёбра чёткими
        lv_draw_line_dsc_init(&l);
        l.color = lv_color_make(235, 240, 255);
        l.opa = (f == 0) ? LV_OPA_80 : LV_OPA_50;
        l.width = 2;
        l.round_start = l.round_end = 1;
        for (int i = 0; i < 4; i++) {
            l.p1 = sp[q[i]];
            l.p2 = sp[q[(i + 1) & 3]];
            lv_draw_line(layer, &l);
        }
    }
}

static void touch_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) { g_drag = true; g_yaw_v = 0; }
    else if (c == LV_EVENT_PRESSING) {
        lv_point_t v;
        lv_indev_get_vect(lv_indev_active(), &v);
        g_yaw_v = v.x * 0.012f;
        g_yaw += g_yaw_v;
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) g_drag = false;
    else if (c == LV_EVENT_LONG_PRESSED) { g_yaw = 0; g_yaw_v = 0; }
}

static void calib_text(void)
{
    tilt_cal_state_t st = tilt_calib_state();
    g_cal_shown = st;
    char b[96];
    switch (st) {
    case TILT_CAL_WAIT_FLAT:    snprintf(b, sizeof b, "1/2: положите ровно экраном вверх (%d)", tilt_calib_wait_s()); break;
    case TILT_CAL_READ_FLAT:    snprintf(b, sizeof b, "1/2: замер %d%%, не двигайте", tilt_calib_percent()); break;
    case TILT_CAL_WAIT_UPRIGHT: snprintf(b, sizeof b, "2/2: поставьте стоймя, верх экрана вверх (%d)", tilt_calib_wait_s()); break;
    case TILT_CAL_READ_UPRIGHT: snprintf(b, sizeof b, "2/2: замер %d%%, не двигайте", tilt_calib_percent()); break;
    case TILT_CAL_MOVED:        snprintf(b, sizeof b, "Часы двигались. Нажмите, чтобы повторить"); break;
    case TILT_CAL_NOT_FLAT:     snprintf(b, sizeof b, "Шаг 1: нужно ровно экраном вверх. Повторить"); break;
    case TILT_CAL_NOT_UPRIGHT:  snprintf(b, sizeof b, "Шаг 2: нужно стоймя, верх вверх. Повторить"); break;
    default:                    snprintf(b, sizeof b, tilt_calibrated() ? "Оси откалиброваны (сброс - удержание)"
                                                                        : "Калибровка осей (нажмите)"); break;
    }
    lv_label_set_text(calib, b);
    bool bad = st == TILT_CAL_MOVED || st == TILT_CAL_NOT_FLAT || st == TILT_CAL_NOT_UPRIGHT;
    lv_obj_set_style_text_color(calib, lv_color_hex(bad ? 0xFF453A : 0x0A84FF), 0);
}

static void calib_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        if (tilt_calib_busy()) tilt_calib_cancel();            // повторное нажатие во время калибровки отменяет её
        else tilt_calib_start();
    } else if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED) {
        tilt_calib_reset();                                    // вернуться к ручному выбору знаков осей
    }
    calib_text();
}

static void tick_cb(lv_timer_t *t)
{
    LV_UNUSED(t);
    if (!scr) return;
    tilt_update(&g_tilt);
    if (tilt_calib_state() != g_cal_shown || (tilt_calib_busy() && g_info_n % 4 == 0)) calib_text();   // отсчёт и проценты: не на каждом кадре
    if (!g_drag && fabsf(g_yaw_v) > 0.0005f) { g_yaw += g_yaw_v; g_yaw_v *= 0.93f; }   // инерция
    else if (!g_drag) g_yaw_v = 0;
    if (g_yaw > PI_F) g_yaw -= 2 * PI_F; else if (g_yaw < -PI_F) g_yaw += 2 * PI_F;
    lv_obj_invalidate(view);
    lv_display_trigger_activity(NULL);                         // пока играем, экран не гасим

    if (++g_info_n % 5 == 0) {                                 // подпись обновляем реже: это отдельная перерисовка
        float nx = g_tilt.x, ny = g_tilt.y, nz = g_tilt.z;
        float roll = atan2f(nx, nz) * 180.0f / PI_F, pitch = atan2f(ny, sqrtf(nx * nx + nz * nz)) * 180.0f / PI_F;
        char b[48];
        snprintf(b, sizeof b, "Крен %+d°   Тангаж %+d°", (int)lroundf(roll), (int)lroundf(pitch));
        lv_label_set_text(info, b);
    }
}

static void axes_text(void)
{
    int c = tilt_cfg();
    char b[64];
    snprintf(b, sizeof b, "Оси X%c Y%c Z%c (нажмите)", (c & 1) ? '-' : '+', (c & 2) ? '-' : '+', (c & 4) ? '-' : '+');
    lv_label_set_text(axes, b);
}

static void axes_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    tilt_set_cfg((tilt_cfg() + 1) & 7);                        // перебор знаков осей датчика, пока плита не двигается как рука
    axes_text();
    calib_text();                                              // смена знаков сбросила калибровку
}

static void deleted_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (tick) { lv_timer_delete(tick); tick = NULL; }
    tilt_stop();
    scr = view = info = axes = calib = NULL;
}

static void back_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    lv_screen_load_anim(g_launcher, sys_exit_anim(), 200, 0, true);
}

void cube_open(lv_obj_t *launcher)
{
    g_launcher = launcher;
    lv_obj_t *body;
    scr = sys_screen_create_root("Куб", back_cb, &body);
    lv_obj_add_event_cb(scr, deleted_cb, LV_EVENT_DELETE, NULL);
    lv_obj_remove_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_align(body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    view = lv_obj_create(body);
    lv_obj_remove_style_all(view);
    lv_obj_set_size(view, VIEW, VIEW);
    lv_obj_remove_flag(view, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(view, LV_OBJ_FLAG_GESTURE_BUBBLE);      // свайп по плите крутит её, а не закрывает приложение
    lv_obj_add_event_cb(view, draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(view, touch_cb, LV_EVENT_ALL, NULL);

    info = lv_label_create(body);
    lv_obj_set_style_text_font(info, WATCH_FONT_SMALL, 0);
    lv_obj_set_style_text_color(info, lv_color_hex(WS_TEXT2), 0);
    lv_label_set_text(info, "Крен 0°   Тангаж 0°");

    axes = lv_label_create(body);
    lv_obj_set_style_text_font(axes, WATCH_FONT_SMALL, 0);
    lv_obj_set_style_text_color(axes, lv_color_hex(0x0A84FF), 0);
    lv_obj_add_flag(axes, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(axes, 10);
    lv_obj_add_event_cb(axes, axes_cb, LV_EVENT_CLICKED, NULL);
    axes_text();

    calib = lv_label_create(body);
    lv_obj_set_style_text_font(calib, WATCH_FONT_SMALL, 0);
    lv_obj_add_flag(calib, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(calib, 10);
    lv_obj_add_event_cb(calib, calib_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(calib, calib_cb, LV_EVENT_LONG_PRESSED, NULL);
    g_cal_shown = TILT_CAL_IDLE;

    g_yaw = g_yaw_v = 0;
    g_drag = false;
    g_info_n = 0;
    tilt_start();
    calib_text();
    tick = lv_timer_create(tick_cb, POLL_MS, NULL);
    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
}
