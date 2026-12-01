// progress_rx_test.c - процент приёма (SYNC_EV_PROGRESS) и текст сообщения после обновления (update_note_text).
// Как pairing_rx_test.c: остальное ядро заменено заглушками, LVGL не линкуется.
#include "watch/sync_proto.h"
#include "watch/sync_rx.h"
#include "watch/update_note.h"
#include "watch/crc32.h"
#include "watch/clock.h"
#include "watch/lock_screen.h"
#include "watch/messages.h"
#include "watch/music_app.h"
#include "watch/audio.h"
#include "watch/photos.h"
#include "watch/memlog.h"
#include "watch/plat.h"
#include "watch/sys_ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
char *memlog_read(size_t *len) { *len = 0; return NULL; }   // журнал памяти в этом тесте не нужен
#include "fake_ota.h"

bool plat_battery(int *pct, bool *chg) { *pct = 80; *chg = false; return true; }
bool lock_screen_is_locked(void) { return false; }
void clock_set(int64_t e, int tz) { (void)e; (void)tz; }
void messages_add(uint32_t a, uint32_t b, const char *c, const char *d, const char *e) { (void)a;(void)b;(void)c;(void)d;(void)e; }
const char *music_dir(void) { return "x"; }
bool audio_wav_info(const char *p, wav_info_t *w) { (void)p;(void)w; return false; }
size_t photos_count(void) { return 0; }
bool photos_exists(uint32_t id) { (void)id; return false; }
bool photos_check_jpeg(const uint8_t *d, size_t n, int w, int h, int *a, int *b) { (void)d;(void)n;(void)w;(void)h;(void)a;(void)b; return true; }
bool photos_store(uint32_t id, uint32_t t, const uint8_t *a, size_t an, const uint8_t *b, size_t bn) { (void)id;(void)t;(void)a;(void)an;(void)b;(void)bn; return true; }
int photos_list(uint32_t *ids, uint32_t *t, int max) { (void)ids;(void)t;(void)max; return 0; }
bool photos_delete(uint32_t id) { (void)id; return true; }
bool plat_random(void *buf, size_t n) { memset(buf, 7, n); return true; }
// update_note.c: заглушки платформы и LVGL
void plat_sysinfo(plat_sysinfo_t *o) { memset(o, 0, sizeof *o); snprintf(o->version, sizeof o->version, "v1.0"); }
void sys_toast(const char *t) { (void)t; }
lv_timer_t *lv_timer_create(lv_timer_cb_t cb, uint32_t p, void *u) { (void)cb;(void)p;(void)u; return NULL; }
void lv_timer_delete(lv_timer_t *t) { (void)t; }
void lv_timer_set_repeat_count(lv_timer_t *t, int32_t n) { (void)t;(void)n; }

static uint8_t out[512]; static size_t out_n;
static void io_send(const uint8_t *d, size_t n, void *ud) { (void)ud; if (out_n + n <= sizeof out) { memcpy(out + out_n, d, n); out_n += n; } }
static int fails;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s\n", msg); fails++; } else printf("ok:   %s\n", msg); } while (0)
static const sync_io_t IO = { io_send, NULL };

static int ev_progress, last_pct = -1, bad_order, saw_none, ev_fw;
static sync_xfer_t last_kind;
static void on_ev(sync_event_t ev, void *ud)
{
    (void)ud;
    if (ev == SYNC_EV_FIRMWARE) ev_fw++;
    if (ev != SYNC_EV_PROGRESS) return;
    ev_progress++;
    sync_xfer_t k = sync_rx_xfer();
    if (k == SYNC_XFER_NONE) { saw_none++; last_pct = -1; return; }
    if (sync_rx_percent() < last_pct) bad_order++;
    last_pct = sync_rx_percent(); last_kind = k;
}

static bool frame(uint8_t type, const uint8_t *p, size_t n)
{
    uint8_t h[5] = { type, (uint8_t)n, (uint8_t)(n >> 8), (uint8_t)(n >> 16), (uint8_t)(n >> 24) };
    out_n = 0;
    if (!sync_rx_feed(h, 5)) return false;
    return n == 0 ? true : sync_rx_feed(p, n);
}
static void w32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static const char *g_ver = "v2.0";
static void inc_ver(char *o, size_t n) { snprintf(o, n, "%s", g_ver); }

int main(void)
{
    sync_rx_set_event_cb(on_ev, NULL);
    ota_hw_t hw = FAKE_OTA;
    hw.incoming_version = inc_ver;
    ota_set_hw(&hw);

    size_t fn = 100000;
    uint8_t *fw = malloc(fn);
    for (size_t i = 0; i < fn; i++) fw[i] = (uint8_t)(i * 31 + 7);
    fw[0] = 0xE9;

    sync_rx_open("123456", &IO);
    uint8_t hp[13]; hp[0] = 1; memcpy(hp + 1, "123456", 6); memcpy(hp + 7, "phone", 5);
    CHECK(frame(SYNC_T_HELLO, hp, 12) && out_n && out[0] == SYNC_T_HELLO_OK, "HELLO with one-time code");

    uint8_t b[8]; w32(b, (uint32_t)fn); w32(b + 4, crc32_update(0, fw, fn));
    CHECK(frame(SYNC_T_FW_BEGIN, b, 8) && out[0] == SYNC_T_OK, "FW_BEGIN accepted");
    CHECK(sync_rx_xfer() == SYNC_XFER_FW && sync_rx_percent() == 0, "after BEGIN: firmware transfer at 0%");
    for (size_t off = 0; off < fn; off += 9000) {
        size_t k = fn - off < 9000 ? fn - off : 9000;
        if (!frame(SYNC_T_FW_DATA, fw + off, k)) { CHECK(false, "FW_DATA accepted"); break; }
    }
    CHECK(last_kind == SYNC_XFER_FW && last_pct == 100, "progress reached 100% for firmware");
    CHECK(ev_progress >= 10 && ev_progress <= 102, "progress events: roughly one per percent step");
    CHECK(bad_order == 0, "percent never goes down");
    CHECK(frame(SYNC_T_FW_END, NULL, 0) && out[0] == SYNC_T_OK && ev_fw == 1, "FW_END ok, firmware event emitted");
    char ver[40];
    CHECK(ota_incoming_version(ver, sizeof ver) && strcmp(ver, "v2.0") == 0, "incoming version is available for the note");
    CHECK(sync_rx_xfer() == SYNC_XFER_FW && sync_rx_percent() == 100, "after success the bar stays at 100% until restart");
    sync_rx_close();
    CHECK(sync_rx_xfer() == SYNC_XFER_FW, "closing the session after success does not clear the finished transfer");

    // оборванная передача: полоса сбрасывается
    sync_rx_open("123456", &IO);
    CHECK(frame(SYNC_T_HELLO, hp, 12) && out[0] == SYNC_T_HELLO_OK, "second session");
    int none_before = saw_none;
    CHECK(frame(SYNC_T_FW_BEGIN, b, 8) && out[0] == SYNC_T_OK, "FW_BEGIN again");
    CHECK(frame(SYNC_T_FW_DATA, fw, 9000), "some data");
    sync_rx_close();
    CHECK(saw_none > none_before && sync_rx_xfer() == SYNC_XFER_NONE, "aborted transfer clears the progress");

    // сообщения после перезагрузки
    char t[160]; bool ok;
    update_note_text("v1.0", "v2.0", "v2.0", t, sizeof t, &ok);
    CHECK(ok && strstr(t, "Обновлено до v2.0"), "note: updated to the expected version");
    update_note_text("v1.0", "v2.0", "v1.0", t, sizeof t, &ok);
    CHECK(!ok && strstr(t, "не запустилась") && strstr(t, "v1.0"), "note: bootloader rolled back to the old version");
    update_note_text("v1.0", "", "v3.0", t, sizeof t, &ok);
    CHECK(ok && strstr(t, "Обновлено до v3.0"), "note: target unknown but version changed");
    update_note_text("v1.0", "", "v1.0", t, sizeof t, &ok);
    CHECK(ok && strstr(t, "перезапущены"), "note: target unknown, same version");
    update_note_text("v1.0", "v2.0", "v9", t, sizeof t, &ok);
    CHECK(strstr(t, "ожидалась v2.0"), "note: neither expected nor old");

    free(fw);
    printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
