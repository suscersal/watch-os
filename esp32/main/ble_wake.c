// ble_wake.c - BLE-«будильник» для Wi-Fi по требованию. Часы рекламируют сервис с одной характеристикой (запись).
// Телефон записывает туда токен сопряжения (16 байт) или код уведомлений (6 цифр ASCII). Если значение верное,
// вызывается wifi_lease_wake(): Wi-Fi поднимается, и телефон подключается по TCP, как и раньше. Сами данные по BLE не идут.
#include "sdkconfig.h"
#include "ble_wake.h"
#ifdef CONFIG_WATCH_BLE_WAKE
#include <stdbool.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "watch/paired.h"
#include "watch/settings.h"
#include "watch/wifi_lease.h"

static const char *TAG = "ble_wake";

#define NOTIFY_CODE_LEN 6
#define MAX_BAD         5                      // столько неверных записей подряд, и запись блокируется...
#define LOCKOUT_US      (60ULL * 1000000ULL)   // ...на минуту (код уведомлений - всего 6 цифр)

// 7a1c0001-5f3b-4d7e-9a2b-6c0e5b8d1f01 (сервис) и ...0002 (характеристика); в BLE_UUID128_INIT байты идут от младшего.
static const ble_uuid128_t SVC_UUID = BLE_UUID128_INIT(0x01, 0x1f, 0x8d, 0x5b, 0x0e, 0x6c, 0x2b, 0x9a,
                                                       0x7e, 0x4d, 0x3b, 0x5f, 0x01, 0x00, 0x1c, 0x7a);
static const ble_uuid128_t CHR_UUID = BLE_UUID128_INIT(0x01, 0x1f, 0x8d, 0x5b, 0x0e, 0x6c, 0x2b, 0x9a,
                                                       0x7e, 0x4d, 0x3b, 0x5f, 0x02, 0x00, 0x1c, 0x7a);

static bool    s_inited, s_synced, s_enabled;
static uint8_t s_own_addr_type;
static int     s_bad;
static int64_t s_lock_until_us;

static bool ct_equal(const char *a, const uint8_t *b, size_t n)
{
    uint8_t d = 0;
    for (size_t i = 0; i < n; i++) d |= (uint8_t)a[i] ^ b[i];
    return d == 0;
}

static int wake_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn; (void)attr; (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
    if (esp_timer_get_time() < s_lock_until_us) return BLE_ATT_ERR_INSUFFICIENT_AUTHOR;

    uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
    if (len != PAIRED_TOKEN_LEN && len != NOTIFY_CODE_LEN) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    uint8_t buf[PAIRED_TOKEN_LEN];
    if (os_mbuf_copydata(ctxt->om, 0, len, buf) != 0) return BLE_ATT_ERR_UNLIKELY;

    bool ok;
    if (len == PAIRED_TOKEN_LEN) {
        ok = paired_verify(buf);               // чтение списка из задачи NimBLE: гонка с редактированием на экране маловероятна
    } else {
        const char *c = settings_notify_code();
        ok = settings_notify_on() && c && strlen(c) == NOTIFY_CODE_LEN && ct_equal(c, buf, NOTIFY_CODE_LEN);
    }
    if (!ok) {
        if (++s_bad >= MAX_BAD) { s_bad = 0; s_lock_until_us = esp_timer_get_time() + (int64_t)LOCKOUT_US; }
        ESP_LOGW(TAG, "wake rejected");
        return BLE_ATT_ERR_INSUFFICIENT_AUTHOR;
    }
    s_bad = 0;
    ESP_LOGI(TAG, "wake accepted");
    wifi_lease_wake(CONFIG_WATCH_WIFI_WAKE_S);
    return 0;
}

static const struct ble_gatt_svc_def GATT_SVCS[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &SVC_UUID.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            { .uuid = &CHR_UUID.u, .access_cb = wake_access, .flags = BLE_GATT_CHR_F_WRITE },
            { 0 },
        },
    },
    { 0 },
};

static int gap_event(struct ble_gap_event *ev, void *arg);

static void start_adv(void)
{
    if (!s_synced || !s_enabled || ble_gap_adv_active()) return;
    struct ble_hs_adv_fields f;
    memset(&f, 0, sizeof f);
    f.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    f.uuids128 = (ble_uuid128_t *)&SVC_UUID;
    f.num_uuids128 = 1;
    f.uuids128_is_complete = 1;
    if (ble_gap_adv_set_fields(&f) != 0) { ESP_LOGW(TAG, "adv fields failed"); return; }

    struct ble_gap_adv_params ap;
    memset(&ap, 0, sizeof ap);
    ap.conn_mode = BLE_GAP_CONN_MODE_UND;
    ap.disc_mode = BLE_GAP_DISC_MODE_GEN;
    ap.itvl_min = BLE_GAP_ADV_ITVL_MS(1000);      // редкая реклама: почти не тратит батарею
    ap.itvl_max = BLE_GAP_ADV_ITVL_MS(1500);
    int rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &ap, gap_event, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) ESP_LOGW(TAG, "adv start failed: %d", rc);
}

static int gap_event(struct ble_gap_event *ev, void *arg)
{
    (void)arg;
    switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (ev->connect.status != 0) start_adv();       // подключение не удалось: рекламируемся дальше
        break;
    case BLE_GAP_EVENT_DISCONNECT:
    case BLE_GAP_EVENT_ADV_COMPLETE:
        start_adv();
        break;
    default:
        break;
    }
    return 0;
}

static void on_sync(void)
{
    if (ble_hs_util_ensure_addr(0) != 0 || ble_hs_id_infer_auto(0, &s_own_addr_type) != 0) {
        ESP_LOGW(TAG, "no BLE address");
        return;
    }
    s_synced = true;
    start_adv();
}

static void host_task(void *arg)
{
    (void)arg;
    nimble_port_run();                                  // возвращается после nimble_port_stop()
    nimble_port_freertos_deinit();
}

static bool stack_init(void)
{
    if (nimble_port_init() != ESP_OK) { ESP_LOGW(TAG, "nimble_port_init failed"); return false; }
    ble_hs_cfg.sync_cb = on_sync;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    if (ble_gatts_count_cfg(GATT_SVCS) != 0 || ble_gatts_add_svcs(GATT_SVCS) != 0) { ESP_LOGW(TAG, "gatt init failed"); return false; }
    ble_svc_gap_device_name_set("watch-os");
    nimble_port_freertos_init(host_task);
    return true;
}

void ble_wake_enable(bool on)
{
    if (on == s_enabled) return;
    s_enabled = on;
    if (on) {
        if (!s_inited) { s_inited = stack_init(); if (!s_inited) s_enabled = false; return; }   // реклама стартует из on_sync
        start_adv();
    } else if (s_synced && ble_gap_adv_active()) {
        ble_gap_adv_stop();
    }
}
#else
void ble_wake_enable(bool on) { (void)on; }
#endif
