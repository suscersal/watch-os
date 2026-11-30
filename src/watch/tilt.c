#include "tilt.h"
#include "imu.h"
#include <math.h>

#define SMOOTH 0.30f          // доля нового значения в фильтре: меньше - плавнее, но с запаздыванием

// Датчик скорее всего стоит осями вдоль пикселей (x вправо, y вниз, z в экран), поэтому Y по умолчанию инвертирован.
static int    g_cfg = 6;                // Y и Z инвертированы (по фото: лицом вверх az около -1)
static tilt_t g_f;
static bool   g_have;

int  tilt_cfg(void) { return g_cfg; }
void tilt_set_cfg(int cfg) { g_cfg = cfg & 7; g_have = false; }

void tilt_start(void) { g_have = false; imu_acc_enable(true); }
void tilt_stop(void)  { imu_acc_enable(false); }

bool tilt_update(tilt_t *out)
{
    imu_sample_t s;
    if (!imu_read(&s)) return false;
    float sx = (g_cfg & 1) ? -1.0f : 1.0f, sy = (g_cfg & 2) ? -1.0f : 1.0f;
    s.ax *= sx; s.ay *= sy;
    if (g_cfg & 4) s.az = -s.az;
    if (!g_have) { g_f.x = s.ax; g_f.y = s.ay; g_f.z = s.az; g_have = true; }
    else {
        g_f.x += SMOOTH * (s.ax - g_f.x);
        g_f.y += SMOOTH * (s.ay - g_f.y);
        g_f.z += SMOOTH * (s.az - g_f.z);
    }
    if (out) *out = g_f;
    return true;
}
