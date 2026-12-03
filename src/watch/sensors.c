#include "sensors.h"
#include "services.h"
#include <stddef.h>

static struct {
    sensor_sub_t id;       // 0 - слот свободен
    const char  *owner;
    unsigned     kinds;
} g_sub[SENSORS_MAX_SUBS];
static sensor_sub_t g_next_id = 1;
static bool g_suspended, g_reg_done;
static bool g_hw_acc, g_hw_gyro;

static bool sub_live(unsigned i)
{
    return g_sub[i].id && (!g_suspended || (g_sub[i].kinds & SENSOR_KEEP));
}

// Привести железо к тому, что нужно живым подписчикам. Включаем акселерометр раньше гироскопа, выключаем позже.
static void apply_hw(void)
{
    bool acc = false, gyro = false;
    for (unsigned i = 0; i < SENSORS_MAX_SUBS; i++) {
        if (!sub_live(i)) continue;
        if (g_sub[i].kinds & SENSOR_ACC)  acc = true;
        if (g_sub[i].kinds & SENSOR_GYRO) gyro = true;
    }
    if (acc && !g_hw_acc)   { imu_acc_enable(true);   g_hw_acc = true; }
    if (gyro && !g_hw_gyro) { imu_gyro_enable(true);  g_hw_gyro = true; }
    if (!gyro && g_hw_gyro) { imu_gyro_enable(false); g_hw_gyro = false; }
    if (!acc && g_hw_acc)   { imu_acc_enable(false);  g_hw_acc = false; }
}

static void svc_stop(void)  { g_suspended = true;  apply_hw(); }
static void svc_start(void) { g_suspended = false; apply_hw(); }

void sensors_init(void)
{
    if (g_reg_done) return;
    g_reg_done = true;
    services_register("Датчики движения", svc_stop, svc_start, SVC_SHED);   // экран выключен или не хватает памяти - датчик не нужен
}

sensor_sub_t sensors_subscribe(const char *owner, unsigned kinds)
{
    if (!(kinds & (SENSOR_ACC | SENSOR_GYRO))) return 0;
    sensors_init();
    for (unsigned i = 0; i < SENSORS_MAX_SUBS; i++) {
        if (g_sub[i].id) continue;
        g_sub[i].id = g_next_id++;
        if (g_next_id <= 0) g_next_id = 1;
        g_sub[i].owner = owner;
        g_sub[i].kinds = kinds;
        apply_hw();
        return g_sub[i].id;
    }
    return 0;
}

void sensors_unsubscribe(sensor_sub_t sub)
{
    if (!sub) return;
    for (unsigned i = 0; i < SENSORS_MAX_SUBS; i++) {
        if (g_sub[i].id != sub) continue;
        g_sub[i].id = 0;
        g_sub[i].owner = NULL;
        g_sub[i].kinds = 0;
        apply_hw();
        return;
    }
}

bool sensors_read(sensor_sub_t sub, imu_sample_t *out)
{
    if (!sub || !out) return false;
    for (unsigned i = 0; i < SENSORS_MAX_SUBS; i++) {
        if (g_sub[i].id != sub) continue;
        return sub_live(i) && imu_read(out);
    }
    return false;
}

bool sensors_simulated(void) { return imu_is_simulated(); }
bool sensors_suspended(void) { return g_suspended; }

unsigned sensors_sub_count(void)
{
    unsigned n = 0;
    for (unsigned i = 0; i < SENSORS_MAX_SUBS; i++) if (g_sub[i].id) n++;
    return n;
}

const char *sensors_owner(unsigned k)
{
    for (unsigned i = 0; i < SENSORS_MAX_SUBS; i++) {
        if (!g_sub[i].id) continue;
        if (k-- == 0) return g_sub[i].owner;
    }
    return NULL;
}
