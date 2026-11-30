#include "tilt.h"
#include "imu.h"
#include "storage.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define SMOOTH 0.30f          // доля нового значения в фильтре: меньше - плавнее, но с запаздыванием

// Датчик скорее всего стоит осями вдоль пикселей (x вправо, y вниз, z в экран), поэтому Y по умолчанию инвертирован.
static int    g_cfg = 6;                // Y и Z инвертированы (по фото: лицом вверх az около -1)
static tilt_t g_f;
static bool   g_have;

// Калибровка: смещение нуля X/Y (g) в системе осей после применения знаков g_cfg.
#define CAL_APP      "tilt"
#define CAL_KEY      "cal"
#define CAL_SAMPLES  20           // ~1 с при опросе 50 мс
#define CAL_STILL    0.06f        // допустимый разброс каждой оси за время набора, g
#define CAL_FLAT_Z   0.86f        // |z| не меньше (наклон не больше ~30°)
static float            g_ox, g_oy;
static bool             g_cal_applied, g_cal_loaded;
static tilt_cal_state_t g_cal_state = TILT_CAL_IDLE;
static int              g_cal_n;
static float            g_cal_sum[3], g_cal_min[3], g_cal_max[3];

static void cal_save(void)
{
    char b[64];
    snprintf(b, sizeof b, "%d %.5f %.5f", g_cfg, (double)g_ox, (double)g_oy);
    storage_set(CAL_APP, CAL_KEY, b);
}

static void cal_load(void)
{
    if (g_cal_loaded) return;
    g_cal_loaded = true;
    char b[64];
    int cfg;
    float ox, oy;
    if (storage_get(CAL_APP, CAL_KEY, b, sizeof b) && sscanf(b, "%d %f %f", &cfg, &ox, &oy) == 3 && cfg == g_cfg &&
        fabsf(ox) < 0.5f && fabsf(oy) < 0.5f) {
        g_ox = ox; g_oy = oy; g_cal_applied = true;
    }
}

int  tilt_cfg(void) { return g_cfg; }
void tilt_set_cfg(int cfg)
{
    cfg &= 7;
    if (cfg != g_cfg) tilt_calib_reset();                  // смещение снято при других знаках осей: не подходит
    g_cfg = cfg;
    g_have = false;
}

void tilt_start(void) { cal_load(); g_have = false; imu_acc_enable(true); }
void tilt_stop(void)  { if (g_cal_state == TILT_CAL_RUN) g_cal_state = TILT_CAL_IDLE; imu_acc_enable(false); }

void tilt_calib_start(void)
{
    g_cal_state = TILT_CAL_RUN;
    g_cal_n = 0;
    for (int i = 0; i < 3; i++) { g_cal_sum[i] = 0; g_cal_min[i] = 1e9f; g_cal_max[i] = -1e9f; }
}
tilt_cal_state_t tilt_calib_state(void) { return g_cal_state; }
int  tilt_calib_percent(void) { return g_cal_state == TILT_CAL_RUN ? g_cal_n * 100 / CAL_SAMPLES : 0; }
bool tilt_calibrated(void) { return g_cal_applied; }

void tilt_calib_reset(void)
{
    g_ox = g_oy = 0;
    g_cal_applied = false;
    g_cal_state = TILT_CAL_IDLE;
    g_have = false;
    storage_remove(CAL_APP, CAL_KEY);
}

// Очередной отсчёт (оси уже со знаками, смещение ещё не вычтено).
static void cal_feed(float x, float y, float z)
{
    const float v[3] = { x, y, z };
    for (int i = 0; i < 3; i++) {
        g_cal_sum[i] += v[i];
        if (v[i] < g_cal_min[i]) g_cal_min[i] = v[i];
        if (v[i] > g_cal_max[i]) g_cal_max[i] = v[i];
    }
    if (++g_cal_n < CAL_SAMPLES) return;

    for (int i = 0; i < 3; i++)
        if (g_cal_max[i] - g_cal_min[i] > CAL_STILL) { g_cal_state = TILT_CAL_MOVED; return; }
    float mx = g_cal_sum[0] / CAL_SAMPLES, my = g_cal_sum[1] / CAL_SAMPLES, mz = g_cal_sum[2] / CAL_SAMPLES;
    float m = sqrtf(mx * mx + my * my + mz * mz);
    if (m < 0.5f || fabsf(mz) / m < CAL_FLAT_Z) { g_cal_state = TILT_CAL_NOT_FLAT; return; }

    g_ox = mx; g_oy = my;                                  // плашмя X и Y должны быть 0: всё, что есть, - смещение
    g_cal_applied = true;
    g_cal_state = TILT_CAL_OK;
    g_have = false;                                        // фильтр стартует заново уже с поправкой
    cal_save();
}

bool tilt_update(tilt_t *out)
{
    imu_sample_t s;
    if (!imu_read(&s)) return false;
    float sx = (g_cfg & 1) ? -1.0f : 1.0f, sy = (g_cfg & 2) ? -1.0f : 1.0f;
    s.ax *= sx; s.ay *= sy;
    if (g_cfg & 4) s.az = -s.az;
    if (g_cal_state == TILT_CAL_RUN) cal_feed(s.ax, s.ay, s.az);
    s.ax -= g_ox; s.ay -= g_oy;
    if (!g_have) { g_f.x = s.ax; g_f.y = s.ay; g_f.z = s.az; g_have = true; }
    else {
        g_f.x += SMOOTH * (s.ax - g_f.x);
        g_f.y += SMOOTH * (s.ay - g_f.y);
        g_f.z += SMOOTH * (s.az - g_f.z);
    }
    if (out) *out = g_f;
    return true;
}
