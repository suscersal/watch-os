#include "tilt.h"
#include "imu.h"
#include <math.h>

#define SMOOTH 0.30f          // доля нового значения в фильтре: меньше - плавнее, но с запаздыванием

static tilt_t g_f;
static bool   g_have;

void tilt_start(void) { g_have = false; imu_acc_enable(true); }
void tilt_stop(void)  { imu_acc_enable(false); }

bool tilt_update(tilt_t *out)
{
    imu_sample_t s;
    if (!imu_read(&s)) return false;
    if (!g_have) { g_f.x = s.ax; g_f.y = s.ay; g_f.z = s.az; g_have = true; }
    else {
        g_f.x += SMOOTH * (s.ax - g_f.x);
        g_f.y += SMOOTH * (s.ay - g_f.y);
        g_f.z += SMOOTH * (s.az - g_f.z);
    }
    if (out) *out = g_f;
    return true;
}
