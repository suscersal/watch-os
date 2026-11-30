// update_res_test.c - обновление ресурсов с GitHub (src/watch/update_res.c) без сети: net_* подменены, файлы настоящие (fs_posix.c).
//   cmake --build build --target update_res_test
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "watch/fs.h"
#include "watch/net.h"
#include "watch/sha256.h"
#include "watch/update_res.h"

static int fails;
#define CHECK(c, m) do { if (c) printf("ok:   %s\n", m); else { printf("FAIL: %s (line %d)\n", m, __LINE__); fails++; } } while (0)

static const char *g_json;
static const char *g_body;        // что отдаст net_download
static int         g_dl_calls;
static bool        g_dl_fail;

char *net_get(const char *u, size_t m, char *err, size_t en) { (void)u; (void)m; if (!g_json) { snprintf(err, en, "offline"); return NULL; } return strdup(g_json); }
bool net_download(const char *u, size_t expect, net_chunk_cb cb, void *ud, char *err, size_t en)
{
    (void)u; g_dl_calls++;
    if (g_dl_fail) { snprintf(err, en, "Download interrupted"); return false; }
    size_t n = strlen(g_body);
    if (expect && expect != n) { snprintf(err, en, "Download interrupted"); return false; }
    for (size_t o = 0; o < n; o += 3) if (!cb((const uint8_t *)g_body + o, n - o < 3 ? n - o : 3, ud)) { snprintf(err, en, "write failed"); return false; }
    return true;
}
char *net_post_json(const char *u, const char *j, size_t m, int t, int *s, char *e, size_t en) { (void)u; (void)j; (void)m; (void)t; (void)s; (void)e; (void)en; return NULL; }
bool net_phone_host(char *h, size_t n) { (void)h; (void)n; return false; }

static void sha_hex(const char *s, char out[65])
{
    sha256_ctx c; uint8_t h[32];
    sha256_init(&c); sha256_update(&c, (const uint8_t *)s, strlen(s)); sha256_final(&c, h);
    for (int i = 0; i < 32; i++) snprintf(out + i * 2, 3, "%02x", h[i]);
}

static void mkjson(char *out, size_t n, const char *digest)
{
    snprintf(out, n,
        "[{\"tag_name\":\"build-abc1234\",\"draft\":false,\"assets\":["
        "{\"name\":\"watch_os.bin\",\"size\":1000,\"browser_download_url\":\"https://github.com/x/y/releases/download/t/watch_os.bin\"},"
        "{\"name\":\"f00.jpg\",\"size\":5,\"browser_download_url\":\"https://github.com/x/y/releases/download/t/f00.jpg\",\"digest\":\"sha256:%s\"},"
        "{\"name\":\"evil.sh\",\"size\":5,\"browser_download_url\":\"https://github.com/x/y/releases/download/t/evil.sh\"},"
        "{\"name\":\"f01.jpg\",\"size\":5,\"browser_download_url\":\"https://evil.example/f01.jpg\"},"
        "{\"name\":\"f02.jpg\",\"size\":99999999,\"browser_download_url\":\"https://github.com/x/y/f02.jpg\"}]}]", digest);
}

int main(void)
{
    char dir[] = WATCH_ROOT;
    (void)dir;
    system("rm -rf " WATCH_ROOT "; mkdir -p " WATCH_ROOT "data " WATCH_ROOT "assets/blob");
    fs_write_file(WATCH_ROOT "data/user.json", "{\"mine\":1}", 10);          // пользовательские данные
    fs_write_file(WATCH_ROOT "assets/blob/f00.jpg", "OLD", 3);               // старая версия

    char good[65], bad[65], js[4096];
    sha_hex("HELLO", good);
    memset(bad, 'a', 64); bad[64] = 0;

    update_res_set_t s;
    mkjson(js, sizeof js, good);
    CHECK(update_res_parse(js, &s), "parse: release with resources");
    CHECK(s.count == 1 && s.items[0].url[0], "parse: only allowlisted f00.jpg kept (evil.sh, non-github, oversize dropped)");
    CHECK(strcmp(s.items[0].digest, good) == 0, "parse: digest read");
    CHECK(!update_res_parse("[{\"tag_name\":\"t\",\"assets\":[{\"name\":\"watch_os.bin\",\"size\":5,\"browser_download_url\":\"https://github.com/a\"}]}]", &s), "parse: release without resources rejected");
    CHECK(!update_res_parse("garbage", &s), "parse: invalid json rejected");

    // 1. неверная контрольная сумма: старый файл цел, tmp убран
    mkjson(js, sizeof js, bad);
    g_json = js; g_body = "HELLO";
    char err[96] = ""; int done = -1;
    CHECK(update_res_check(&s, err, sizeof err) == UPD_OK && s.need_count == 1, "check: old file differs, 1 to update");
    CHECK(update_res_install(&s, NULL, NULL, &done, err, sizeof err) == UPD_E_HASH && done == 0, "install: checksum mismatch rejected");
    char *f = fs_read_file(WATCH_ROOT "assets/blob/f00.jpg", 100);
    CHECK(f && strcmp(f, "OLD") == 0, "install: old file kept after failure"); free(f);
    CHECK(fs_file_size(WATCH_ROOT "assets/blob/f00.jpg.ota.tmp") < 0, "install: tmp removed after failure");

    // 2. обрыв сети
    mkjson(js, sizeof js, good);
    update_res_check(&s, err, sizeof err);
    g_dl_fail = true;
    CHECK(update_res_install(&s, NULL, NULL, &done, err, sizeof err) == UPD_E_NET, "install: network failure reported");
    f = fs_read_file(WATCH_ROOT "assets/blob/f00.jpg", 100);
    CHECK(f && strcmp(f, "OLD") == 0, "install: old file kept after network failure"); free(f);
    g_dl_fail = false;

    // 3. успех
    CHECK(update_res_install(&s, NULL, NULL, &done, err, sizeof err) == UPD_OK && done == 1, "install: ok");
    f = fs_read_file(WATCH_ROOT "assets/blob/f00.jpg", 100);
    CHECK(f && strcmp(f, "HELLO") == 0, "install: file replaced"); free(f);
    f = fs_read_file(WATCH_ROOT "data/user.json", 100);
    CHECK(f && strcmp(f, "{\"mine\":1}") == 0, "install: user data untouched"); free(f);

    // 4. повторная проверка: всё актуально, скачивания нет
    update_res_check(&s, err, sizeof err);
    int calls = g_dl_calls;
    CHECK(s.need_count == 0, "check: up to date after install");
    CHECK(update_res_install(&s, NULL, NULL, &done, err, sizeof err) == UPD_OK && g_dl_calls == calls, "install: nothing downloaded when up to date");

    printf(fails ? "FAILED: %d\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
