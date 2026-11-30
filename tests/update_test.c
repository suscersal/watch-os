// update_test.c - обновление с GitHub (src/watch/update.c) без сети и LVGL: net_*, plat_battery и OTA подменены заглушками.
//   cmake --build build --target update_test
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "watch/net.h"
#include "watch/ota.h"
#include "watch/plat.h"
#include "watch/sha256.h"
#include "watch/update.h"
#include "watch/sync_proto.h"

static int fails;
#define CHECK(c, m) do { if (c) printf("ok:   %s\n", m); else { printf("FAIL: %s (line %d)\n", m, __LINE__); fails++; } } while (0)

// ---- заглушки сети и платформы
static const char *g_json;            // что вернёт net_get
static uint8_t    *g_fw;              // что отдаст net_download
static size_t      g_fw_n;
static bool        g_dl_fail;         // обрыв загрузки
static int         g_batt = 80;
static bool        g_chg;
static int         g_dl_calls;

char *net_get(const char *url, size_t max_size, char *err, size_t errn)
{
    (void)url; (void)max_size;
    if (!g_json) { snprintf(err, errn, "offline"); return NULL; }
    return strdup(g_json);
}
bool net_download(const char *url, size_t expect, net_chunk_cb cb, void *ud, char *err, size_t errn)
{
    (void)url; g_dl_calls++;
    if (g_dl_fail) { snprintf(err, errn, "Download interrupted"); return false; }
    if (expect && expect != g_fw_n) { snprintf(err, errn, "Download interrupted"); return false; }
    for (size_t off = 0; off < g_fw_n; off += 1000) {
        size_t k = g_fw_n - off < 1000 ? g_fw_n - off : 1000;
        if (!cb(g_fw + off, k, ud)) { snprintf(err, errn, "write failed"); return false; }
    }
    return true;
}
char *net_post_json(const char *u, const char *j, size_t m, int t, int *s, char *e, size_t en) { (void)u; (void)j; (void)m; (void)t; (void)s; (void)e; (void)en; return NULL; }
bool net_phone_host(char *h, size_t n) { (void)h; (void)n; return false; }
bool plat_battery(int *pct, bool *chg) { *pct = g_batt; *chg = g_chg; return true; }

// ---- поддельный OTA
static int  o_begin, o_end, o_abort, o_restart, o_fail_at;
static size_t o_bytes;
static bool o_begin_ok = true;
static int  o_end_result = OTA_OK;
static uint8_t *o_buf;
static bool hb(uint32_t size) { o_begin++; o_bytes = 0; free(o_buf); o_buf = malloc(size); return o_begin_ok; }
static int  hw(const uint8_t *d, size_t n)
{
    if (o_fail_at && o_bytes + n > (size_t)o_fail_at) return OTA_E_STORAGE;
    memcpy(o_buf + o_bytes, d, n); o_bytes += n; return OTA_OK;
}
static int  he(void) { o_end++; return o_end_result; }
static void ha(void) { o_abort++; }
static void hr(void) { o_restart++; }
static const ota_hw_t HW = { hb, hw, he, ha, hr };

static void reset_ota(void) { o_begin = o_end = o_abort = o_restart = o_fail_at = 0; o_bytes = 0; o_begin_ok = true; o_end_result = OTA_OK; g_dl_calls = 0; g_dl_fail = false; }

static char JSON_OK[2048];
static char HEX[65];

static int prog_calls; static uint32_t prog_last, prog_total;
static void prog(uint32_t d, uint32_t t, void *ud) { (void)ud; prog_calls++; prog_last = d; prog_total = t; }

int main(void)
{
    g_fw_n = 100000;
    g_fw = malloc(g_fw_n);
    for (size_t i = 0; i < g_fw_n; i++) g_fw[i] = (uint8_t)(i * 31 + 7);
    { sha256_ctx c; uint8_t h[32]; sha256_init(&c); sha256_update(&c, g_fw, g_fw_n); sha256_final(&c, h);
      for (int i = 0; i < 32; i++) snprintf(HEX + i * 2, 3, "%02x", h[i]); }

    snprintf(JSON_OK, sizeof JSON_OK,
        "[{\"tag_name\":\"build-a6e6d84\",\"target_commitish\":\"a6e6d84f0c1b2a3948576a6b5c4d3e2f1a0b9c8d\",\"draft\":false,\"prerelease\":true,"
        "\"assets\":[{\"name\":\"watch-os-full.bin\",\"size\":16000000,\"browser_download_url\":\"https://github.com/suscersal/watch-os/releases/download/build-a6e6d84/watch-os-full.bin\"},"
        "{\"name\":\"watch_os.bin\",\"size\":%zu,\"digest\":\"sha256:%s\",\"browser_download_url\":\"https://github.com/suscersal/watch-os/releases/download/build-a6e6d84/watch_os.bin\"}]}]",
        g_fw_n, HEX);

    // --- разбор релиза
    update_info_t u;
    CHECK(update_parse_release(JSON_OK, &u), "parse: array with a pre-release");
    CHECK(strcmp(u.tag, "build-a6e6d84") == 0 && u.prerelease && u.size == g_fw_n, "parse: tag, pre-release flag, size of watch_os.bin (not the full image)");
    CHECK(strcmp(u.digest, HEX) == 0, "parse: sha256 digest taken");
    CHECK(strstr(u.url, "/watch_os.bin") != NULL, "parse: url points to watch_os.bin");
    CHECK(!update_parse_release("[]", &u), "parse: empty list");
    CHECK(update_parse_release("{\"tag_name\":\"latest\",\"name\":\"build-8aca0d3\",\"target_commitish\":\"8aca0d3f0c1b2a3948576a6b5c4d3e2f1a0b9c8d\",\"assets\":[{\"name\":\"watch_os.bin\",\"size\":100000,\"browser_download_url\":\"https://github.com/a/b/releases/download/latest/watch_os.bin\"}]}", &u)
          && strcmp(u.tag, "build-8aca0d3") == 0 && update_is_installed(&u, "8aca0d3"), "parse: release \"latest\" is shown and compared by its name");
    CHECK(!update_parse_release("not json", &u), "parse: garbage");
    CHECK(!update_parse_release("[{\"tag_name\":\"v1\",\"assets\":[{\"name\":\"other.bin\",\"size\":5,\"browser_download_url\":\"https://github.com/x/y/o.bin\"}]}]", &u), "parse: no watch_os.bin in the release");
    CHECK(!update_parse_release("[{\"tag_name\":\"v1\",\"assets\":[{\"name\":\"watch_os.bin\",\"size\":100000,\"browser_download_url\":\"https://evil.example/watch_os.bin\"}]}]", &u), "parse: link outside github.com rejected");
    CHECK(!update_parse_release("[{\"tag_name\":\"v1\",\"draft\":true,\"assets\":[{\"name\":\"watch_os.bin\",\"size\":100000,\"browser_download_url\":\"https://github.com/a/b/c\"}]}]", &u), "parse: draft skipped");
    CHECK(update_parse_release("{\"tag_name\":\"v0.2.0\",\"assets\":[{\"name\":\"watch_os.bin\",\"size\":100000,\"digest\":\"sha256:zz\",\"browser_download_url\":\"https://github.com/a/b/watch_os.bin\"}]}", &u) && u.digest[0] == 0, "parse: single release object, broken digest ignored");

    // --- та же ли версия
    update_parse_release(JSON_OK, &u);
    CHECK(update_is_installed(&u, "a6e6d84"), "installed: git describe short hash == build tag");
    CHECK(update_is_installed(&u, "a6e6d84f"), "installed: longer abbreviation of the same commit");
    CHECK(update_is_installed(&u, "v0.1.0-3-ga6e6d84"), "installed: describe with tag distance");
    CHECK(!update_is_installed(&u, "5658241"), "installed: other commit -> update offered");
    CHECK(!update_is_installed(&u, "a6e6d84-dirty"), "installed: local changes (-dirty) -> update offered");
    CHECK(!update_is_installed(&u, ""), "installed: unknown version -> update offered");
    CHECK(!update_is_installed(&u, "a6e6"), "installed: too short hash is not a match");
    update_info_t v2; update_parse_release("{\"tag_name\":\"v0.2.0\",\"assets\":[{\"name\":\"watch_os.bin\",\"size\":100000,\"browser_download_url\":\"https://github.com/a/b/watch_os.bin\"}]}", &v2);
    CHECK(update_is_installed(&v2, "v0.2.0") && !update_is_installed(&v2, "v0.1.0"), "installed: plain version tags");

    // --- update_check
    char err[128];
    g_json = JSON_OK;
    CHECK(update_check(&u, err, sizeof err) == UPD_OK && u.size == g_fw_n, "check: ok");
    g_json = NULL;
    CHECK(update_check(&u, err, sizeof err) == UPD_E_NET && strcmp(err, "offline") == 0, "check: network error passed on");
    g_json = "[]";
    CHECK(update_check(&u, err, sizeof err) == UPD_E_FORMAT, "check: release without firmware");
    g_json = JSON_OK;
    update_check(&u, err, sizeof err);

    // --- установка
    CHECK(update_install(&u, NULL, NULL, err, sizeof err) == UPD_E_NOOTA, "install: no OTA platform (PC)");
    ota_set_hw(&HW);

    reset_ota();
    CHECK(update_install(&u, prog, NULL, err, sizeof err) == UPD_OK, "install: ok");
    CHECK(o_begin == 1 && o_end == 1 && o_abort == 0 && o_restart == 1 && o_bytes == g_fw_n && memcmp(o_buf, g_fw, g_fw_n) == 0, "install: all bytes written once, finished, restart requested");
    CHECK(prog_calls > 50 && prog_last == g_fw_n && prog_total == g_fw_n, "install: progress reaches 100%");

    reset_ota(); g_batt = 20; g_chg = false;
    CHECK(update_install(&u, NULL, NULL, err, sizeof err) == UPD_E_BATTERY && o_begin == 0 && g_dl_calls == 0, "install: low battery -> nothing started");
    g_chg = true;
    CHECK(update_install(&u, NULL, NULL, err, sizeof err) == UPD_OK, "install: low battery but charging is fine");
    g_batt = 80; g_chg = false;

    reset_ota();
    { update_info_t b = u; b.size = 1000;
      CHECK(update_install(&b, NULL, NULL, err, sizeof err) == UPD_E_SIZE && o_begin == 0, "install: tiny size rejected before download");
    }
    reset_ota(); o_begin_ok = false;
    CHECK(update_install(&u, NULL, NULL, err, sizeof err) == UPD_E_WRITE && g_dl_calls == 0, "install: no free slot -> no download");

    reset_ota(); g_dl_fail = true;
    CHECK(update_install(&u, NULL, NULL, err, sizeof err) == UPD_E_NET && o_abort == 1 && o_end == 0 && o_restart == 0, "install: connection lost -> slot dropped, no restart");

    reset_ota(); o_fail_at = 20000;
    CHECK(update_install(&u, NULL, NULL, err, sizeof err) == UPD_E_WRITE && o_abort >= 1 && o_end == 0 && o_restart == 0, "install: flash write error -> aborted");

    reset_ota(); g_fw[500] ^= 1;                                   // файл не тот, что в digest
    CHECK(update_install(&u, NULL, NULL, err, sizeof err) == UPD_E_HASH && o_end == 0 && o_abort == 1 && o_restart == 0, "install: checksum mismatch -> slot never becomes bootable");
    g_fw[500] ^= 1;

    reset_ota(); o_end_result = OTA_E_FORMAT;
    CHECK(update_install(&u, NULL, NULL, err, sizeof err) == UPD_E_FORMAT && o_restart == 0, "install: image rejected by the platform -> no restart");

    reset_ota();
    { update_info_t nd = u; nd.digest[0] = 0;
      CHECK(update_install(&nd, NULL, NULL, err, sizeof err) == UPD_OK && o_end == 1, "install: release without digest still installs (TLS + image checks)"); }

    free(g_fw); free(o_buf);
    printf(fails ? "UPDATE TEST FAILED (%d)\n" : "ALL PASSED\n", fails);
    return fails != 0;
}
