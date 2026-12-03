#include "tilt.h"
#include "sensors.h"
#include "storage.h"
#include <math.h>
#include <stdio.h>

#define SMOOTH 0.30f          // доля нового значения в фильтре: меньше - плавнее, но с запаздыванием

// Ручной режим (пока нет калибровки): датчик скорее всего стоит осями вдоль пикселей (x вправо, y вниз, z в экран).
static int    g_cfg = 6;                // Y и Z инвертированы (по фото: лицом вверх az около -1)
static tilt_t g_f;
static bool   g_have;

// ---- калибровка осей по двум позам ----
#define CAL_APP         "tilt"
#define CAL_KEY         "axes"
#define CAL_WAIT        60        // отсчётов на то, чтобы положить часы: ~3 с при опросе «Куба» 50 мс
#define CAL_WAIT_PER_S  20
#define CAL_SAMPLES     20        // замер ~1 с
#define CAL_STILL       0.08f     // допустимый разброс каждой оси за время замера, g (в руке тоже проходит)
#define CAL_FLAT_MIN    0.85f     // шаг 1: доля вектора на одной оси (плашмя вся гравитация на оси экрана)
#define CAL_UPRIGHT_MIN 0.80f     // шаг 2: доля вектора вдоль экрана (вертикально: не менее ~53° от плашмя)

static float            g_m[9];                       // строки: оси экрана X, Y, Z, выраженные в системе датчика
static bool             g_mat, g_cal_loaded;
static tilt_cal_state_t g_cal_state = TILT_CAL_IDLE;
static int              g_cal_n;
static float            g_sum[3], g_min[3], g_max[3];
static float            g_flat[3];                    // «вверх» в системе датчика, когда часы лежат экраном вверх

static float dot3(const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

static void cal_save(void)
{
    char b[160];
    snprintf(b, sizeof b, "%.5f %.5f %.5f %.5f %.5f %.5f %.5f %.5f %.5f",
             (double)g_m[0], (double)g_m[1], (double)g_m[2], (double)g_m[3], (double)g_m[4],
             (double)g_m[5], (double)g_m[6], (double)g_m[7], (double)g_m[8]);
    storage_set(CAL_APP, CAL_KEY, b);
}

static void cal_load(void)
{
    if (g_cal_loaded) return;
    g_cal_loaded = true;
    char b[160];
    float m[9];
    if (!storage_get(CAL_APP, CAL_KEY, b, sizeof b)) return;
    if (sscanf(b, "%f %f %f %f %f %f %f %f %f", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5], &m[6], &m[7], &m[8]) != 9) return;
    for (int r = 0; r < 3; r++) {                          // строки должны быть единичными (защита от битого файла)
        float n = sqrtf(dot3(&m[r * 3], &m[r * 3]));
        if (n < 0.9f || n > 1.1f) return;
    }
    for (int i = 0; i < 9; i++) g_m[i] = m[i];
    g_mat = true;
}

int  tilt_cfg(void) { return g_cfg; }

void tilt_set_cfg(int cfg)
{
    cfg &= 7;
    if (cfg != g_cfg) tilt_calib_reset();                  // знаки меняют вручную: возврат к ручному режиму
    g_cfg = cfg;
    g_have = false;
}

// Пользователей несколько (циферблат с параллаксом и «Куб»): подписка на акселерометр одна на всех, считаем их.
// Раньше stop циферблата мог выключить датчик под открытым «Кубом».
static sensor_sub_t g_sub;
static int          g_users;

void tilt_start(void)
{
    if (g_users++ > 0) return;
    cal_load();
    g_have = false;
    g_sub = sensors_subscribe("tilt", SENSOR_ACC);
}

void tilt_stop(void)
{
    if (g_users <= 0) return;
    if (--g_users > 0) return;
    tilt_calib_cancel();
    sensors_unsubscribe(g_sub);
    g_sub = 0;
}

static void acc_reset(void)
{
    g_cal_n = 0;
    for (int i = 0; i < 3; i++) { g_sum[i] = 0; g_min[i] = 1e9f; g_max[i] = -1e9f; }
}

void tilt_calib_start(void) { g_cal_state = TILT_CAL_WAIT_FLAT; g_cal_n = 0; }
void tilt_calib_cancel(void) { if (tilt_calib_busy()) g_cal_state = TILT_CAL_IDLE; }
tilt_cal_state_t tilt_calib_state(void) { return g_cal_state; }

bool tilt_calib_busy(void)
{
    return g_cal_state == TILT_CAL_WAIT_FLAT || g_cal_state == TILT_CAL_READ_FLAT ||
           g_cal_state == TILT_CAL_WAIT_UPRIGHT || g_cal_state == TILT_CAL_READ_UPRIGHT;
}

int tilt_calib_wait_s(void)
{
    if (g_cal_state != TILT_CAL_WAIT_FLAT && g_cal_state != TILT_CAL_WAIT_UPRIGHT) return 0;
    return (CAL_WAIT - g_cal_n + CAL_WAIT_PER_S - 1) / CAL_WAIT_PER_S;
}

int  tilt_calib_percent(void)
{
    if (g_cal_state != TILT_CAL_READ_FLAT && g_cal_state != TILT_CAL_READ_UPRIGHT) return 0;
    return g_cal_n * 100 / CAL_SAMPLES;
}

bool tilt_calibrated(void) { return g_mat; }

void tilt_calib_reset(void)
{
    g_mat = false;
    g_cal_state = TILT_CAL_IDLE;
    g_have = false;
    storage_remove(CAL_APP, CAL_KEY);
}

// Копит отсчёты замера; true, когда набрано CAL_SAMPLES. mean - среднее, still - не двигались ли часы.
static bool collect(const float v[3], float mean[3], bool *still)
{
    for (int i = 0; i < 3; i++) {
        g_sum[i] += v[i];
        if (v[i] < g_min[i]) g_min[i] = v[i];
        if (v[i] > g_max[i]) g_max[i] = v[i];
    }
    if (++g_cal_n < CAL_SAMPLES) return false;
    *still = true;
    for (int i = 0; i < 3; i++) {
        mean[i] = g_sum[i] / CAL_SAMPLES;
        if (g_max[i] - g_min[i] > CAL_STILL) *still = false;
    }
    return true;
}

// Очередной отсчёт датчика (оси платы как есть, без знаков).
static void cal_feed(float ax, float ay, float az)
{
    const float v[3] = { ax, ay, az };
    float mean[3];
    bool still;
    switch (g_cal_state) {
    case TILT_CAL_WAIT_FLAT:
    case TILT_CAL_WAIT_UPRIGHT:
        if (++g_cal_n >= CAL_WAIT) {
            g_cal_state = (g_cal_state == TILT_CAL_WAIT_FLAT) ? TILT_CAL_READ_FLAT : TILT_CAL_READ_UPRIGHT;
            acc_reset();
        }
        break;

    case TILT_CAL_READ_FLAT: {
        if (!collect(v, mean, &still)) break;
        if (!still) { g_cal_state = TILT_CAL_MOVED; break; }
        float m = sqrtf(dot3(mean, mean)), big = fmaxf(fabsf(mean[0]), fmaxf(fabsf(mean[1]), fabsf(mean[2])));
        if (m < 0.5f || big / m < CAL_FLAT_MIN) { g_cal_state = TILT_CAL_NOT_FLAT; break; }
        for (int i = 0; i < 3; i++) g_flat[i] = mean[i] / m;
        g_cal_state = TILT_CAL_WAIT_UPRIGHT;
        g_cal_n = 0;
        break;
    }

    case TILT_CAL_READ_UPRIGHT: {
        if (!collect(v, mean, &still)) break;
        if (!still) { g_cal_state = TILT_CAL_MOVED; break; }
        float m = sqrtf(dot3(mean, mean));
        float d = dot3(mean, g_flat);
        float y[3] = { mean[0] - d * g_flat[0], mean[1] - d * g_flat[1], mean[2] - d * g_flat[2] };   // вдоль экрана
        float ny = sqrtf(dot3(y, y));
        if (m < 0.5f || ny / m < CAL_UPRIGHT_MIN) { g_cal_state = TILT_CAL_NOT_UPRIGHT; break; }
        for (int i = 0; i < 3; i++) y[i] /= ny;
        const float *z = g_flat;                           // ось Z экрана: на зрителя, «вверх» при лежащих часах
        float x[3] = { y[1] * z[2] - y[2] * z[1], y[2] * z[0] - y[0] * z[2], y[0] * z[1] - y[1] * z[0] };   // X = Y x Z
        for (int i = 0; i < 3; i++) { g_m[i] = x[i]; g_m[3 + i] = y[i]; g_m[6 + i] = z[i]; }
        g_mat = true;
        g_cal_state = TILT_CAL_OK;
        g_have = false;                                    // фильтр стартует заново уже с матрицей
        cal_save();
        break;
    }
    default: break;
    }
}

bool tilt_update(tilt_t *out)
{
    imu_sample_t s;
    if (!sensors_read(g_sub, &s)) return false;
    if (tilt_calib_busy()) cal_feed(s.ax, s.ay, s.az);

    float x, y, z;
    if (g_mat) {                                           // откалибровано: поворот датчик -> экран
        const float raw[3] = { s.ax, s.ay, s.az };
        x = dot3(&g_m[0], raw); y = dot3(&g_m[3], raw); z = dot3(&g_m[6], raw);
    } else {                                               // ручной режим: только знаки осей
        x = (g_cfg & 1) ? -s.ax : s.ax;
        y = (g_cfg & 2) ? -s.ay : s.ay;
        z = (g_cfg & 4) ? -s.az : s.az;
    }
    if (!g_have) { g_f.x = x; g_f.y = y; g_f.z = z; g_have = true; }
    else {
        g_f.x += SMOOTH * (x - g_f.x);
        g_f.y += SMOOTH * (y - g_f.y);
        g_f.z += SMOOTH * (z - g_f.z);
    }
    if (out) *out = g_f;
    return true;
}
