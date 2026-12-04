#include "sync_rx.h"
#include "clock.h"
#include "crc32.h"
#include "lock_screen.h"
#include "messages.h"
#include "memlog.h"
#include "audio.h"
#include "fs.h"
#include "ota.h"
#include "plat.h"
#include "music_app.h"
#include "notes.h"
#include "paired.h"
#include "photos.h"
#include "sync_proto.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_AUTH_FAILS 3

typedef enum { SCOPE_NONE, SCOPE_FULL, SCOPE_MSG } scope_t;

typedef struct {
    bool open, authed;
    scope_t scope;
    bool via_code;               // вход по одноразовому коду с экрана Sync (только так можно получить токен)
    char name[PAIRED_NAME_MAX + 1];   // имя устройства из HELLO
    char code[SYNC_CODE_LEN + 1];
    int  auth_fails;
    sync_io_t io;

    // разбор потока кадров
    uint8_t  hdr[5];
    size_t   hdr_n;
    uint8_t  type;
    uint32_t len, got;
    uint8_t *payload;            // для кадров, кроме PHOTO_DATA

    // текущее фото
    bool     photo_active;
    uint32_t id, taken, thumb_n, full_n, crc, recv;
    uint8_t *buf;                // миниатюра + полный кадр подряд

    // текущий аудиофайл (пишется на диск по частям)
    bool     audio_active;
    uint32_t a_size, a_crc, a_recv, a_run;
    char     a_path[160], a_cover[164];

    // обновление прошивки: образ идёт прямо в неактивный OTA-слот
    bool     fw_active;
    uint32_t fw_size, fw_crc, fw_recv, fw_run;
    // текущая заметка (пишется во временный файл)
    bool     note_active;
    uint32_t n_id, n_ts, n_size, n_crc, n_recv;

    bool resource_active;
    uint8_t resource_id;
    uint32_t resource_size, resource_crc, resource_recv;

    // для полосы прогресса на экране
    int xk, xp;                  // sync_xfer_t и процент
} sess_t;

static sess_t        S;
static const char   *g_why = "";          // почему sync_rx_feed()/on_frame() потребовали закрыть соединение (для диагностики)
static char          g_notify_code[SYNC_CODE_LEN + 1];
static sync_event_cb g_cb;
static void         *g_cb_ud;
static void resource_reset(bool remove_tmp);

static void note_reset(bool remove_tmp)
{
    if (S.note_active && remove_tmp) { char t[140]; notes_tmp_path(t, sizeof t); fs_remove(t); }
    S.note_active = false;
    S.n_recv = 0;
}

void sync_rx_set_notify_code(const char *code)
{
    memset(g_notify_code, 0, sizeof g_notify_code);
    if (code && strlen(code) == SYNC_CODE_LEN) memcpy(g_notify_code, code, SYNC_CODE_LEN);
}

void sync_rx_set_event_cb(sync_event_cb cb, void *ud) { g_cb = cb; g_cb_ud = ud; }

static void emit(sync_event_t ev) { if (g_cb) g_cb(ev, g_cb_ud); }

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static void     wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static void send_frame(uint8_t type, const uint8_t *data, size_t n)
{
    uint8_t out[5 + 810];
    if (n > sizeof out - 5) return;
    out[0] = type;
    wr32(out + 1, (uint32_t)n);
    if (n) memcpy(out + 5, data, n);
    if (S.io.send) S.io.send(out, 5 + n, S.io.ud);
}

static void send_ok(uint8_t req, uint8_t status) { uint8_t p[2] = { req, status }; send_frame(SYNC_T_OK, p, 2); }
static void send_err(uint8_t req, uint8_t code)  { uint8_t p[2] = { req, code };   send_frame(SYNC_T_ERR, p, 2); }

sync_xfer_t sync_rx_xfer(void) { return (sync_xfer_t)S.xk; }
int         sync_rx_percent(void) { return S.xp; }

// Событие только при смене процента: за передачу их не больше ста.
static void xfer_progress(sync_xfer_t k, uint32_t done, uint32_t total)
{
    int pct = total ? (int)((uint64_t)done * 100 / total) : 0;
    if (pct > 100) pct = 100;
    if (S.xk == (int)k && S.xp == pct) return;
    S.xk = (int)k; S.xp = pct;
    emit(SYNC_EV_PROGRESS);
}

// Передача оборвана или закончена: полоса прячется. Для вида k, только если он и шёл.
static void xfer_clear(sync_xfer_t k)
{
    if (S.xk != (int)k) return;
    S.xk = SYNC_XFER_NONE; S.xp = 0;
    emit(SYNC_EV_PROGRESS);
}

static void photo_reset(void)
{
    if (S.photo_active) xfer_clear(SYNC_XFER_PHOTO);
    free(S.buf);
    S.buf = NULL;
    S.photo_active = false;
    S.recv = 0;
}

static void audio_reset(bool remove_file)
{
    if (S.audio_active) xfer_clear(SYNC_XFER_AUDIO);
    if (S.audio_active && remove_file && S.a_path[0]) { fs_remove(S.a_path); fs_remove(S.a_cover); }
    S.audio_active = false;
    S.a_recv = 0;
}


#ifndef WATCH_ROOT
#define WATCH_ROOT ""
#endif
static const char *resource_path(uint8_t id)
{
    static char path[96];
    const char *name = sync_resource_name(id);
    if (!name) return NULL;
    snprintf(path, sizeof path, "%sassets/blob/%s", WATCH_ROOT, name);
    return path;
}

static void resource_reset(bool remove_tmp)
{
    if (S.resource_active) xfer_clear(SYNC_XFER_RESOURCE);
    if (S.resource_active && remove_tmp) {
        const char *path = resource_path(S.resource_id);
        if (path) { char tmp[180]; snprintf(tmp, sizeof tmp, "%s.ota.tmp", path); fs_remove(tmp); }
    }
    S.resource_active = false;
    S.resource_recv = 0;
}

static void on_resource_begin(void)
{
    resource_reset(true);
    if (!S.via_code || S.scope != SCOPE_FULL) { send_err(SYNC_T_RESOURCE_BEGIN, SYNC_E_SCOPE); return; }
    if (S.len != 9) { send_err(SYNC_T_RESOURCE_BEGIN, SYNC_E_BAD_FRAME); return; }
    uint8_t id = S.payload[0];
    const char *path = resource_path(id);
    uint32_t size = rd32(S.payload + 1), crc = rd32(S.payload + 5);
    if (!path) { send_err(SYNC_T_RESOURCE_BEGIN, SYNC_E_UNSUPPORTED); return; }
    if (!size || size > SYNC_RESOURCE_MAX_BYTES) { send_err(SYNC_T_RESOURCE_BEGIN, SYNC_E_TOO_BIG); return; }
    long long free_bytes = fs_free_bytes(path);
    if (free_bytes >= 0 && free_bytes < (long long)size + 32768) { send_err(SYNC_T_RESOURCE_BEGIN, SYNC_E_NOSPACE); return; }
    char tmp[180]; snprintf(tmp, sizeof tmp, "%s.ota.tmp", path); fs_remove(tmp);
    S.resource_active = true; S.resource_id = id; S.resource_size = size;
    S.resource_crc = crc; S.resource_recv = 0;
    send_ok(SYNC_T_RESOURCE_BEGIN, SYNC_S_READY);
    xfer_progress(SYNC_XFER_RESOURCE, 0, size);
}

static void on_resource_end(void)
{
    if (!S.resource_active || S.resource_recv != S.resource_size) { resource_reset(true); send_err(SYNC_T_RESOURCE_END, SYNC_E_STATE); return; }
    const char *path = resource_path(S.resource_id);
    char tmp[180]; snprintf(tmp, sizeof tmp, "%s.ota.tmp", path);
    uint8_t buf[1024]; uint32_t crc = 0; size_t off = 0;
    while (off < S.resource_size) {
        size_t want = S.resource_size - off < sizeof buf ? S.resource_size - off : sizeof buf;
        long n = fs_read_range(tmp, off, buf, want);
        if (n != (long)want) { resource_reset(true); send_err(SYNC_T_RESOURCE_END, SYNC_E_STORAGE); return; }
        crc = crc32_update(crc, buf, want); off += want;
    }
    if (crc != S.resource_crc) { resource_reset(true); send_err(SYNC_T_RESOURCE_END, SYNC_E_CRC); return; }
    if (!fs_rename(tmp, path)) { resource_reset(true); send_err(SYNC_T_RESOURCE_END, SYNC_E_STORAGE); return; }
    resource_reset(false);
    send_ok(SYNC_T_RESOURCE_END, 0);
}

static void fw_reset(void)
{
    if (S.fw_active) { ota_abort(); xfer_clear(SYNC_XFER_FW); }
    S.fw_active = false;
    S.fw_recv = 0;
}

void sync_rx_open(const char *code, const sync_io_t *io)
{
    sync_rx_close();
    memset(&S, 0, sizeof S);
    g_why = "";
    S.open = true;
    snprintf(S.code, sizeof S.code, "%s", code);
    S.io = *io;
    emit(SYNC_EV_CONNECTED);
}

void sync_rx_close(void)
{
    if (!S.open) return;
    photo_reset();
    audio_reset(true);
    note_reset(true);
    fw_reset();                  // оборванное обновление: слот остаётся неактивным, прежняя прошивка цела
    resource_reset(true);
    free(S.payload);
    S.payload = NULL;
    S.open = false;
    S.authed = false;
    S.scope = SCOPE_NONE;
    emit(SYNC_EV_DISCONNECTED);
}

bool sync_rx_authenticated(void) { return S.open && S.authed; }
const char *sync_rx_close_reason(void) { return g_why; }

// Сравнение кода за постоянное время. Пустой код (одноразовый закрыт или уведомления выключены) никогда не совпадает.
static bool code_match(const char *expect)
{
    if (!expect[0]) return false;
    uint8_t diff = 0;
    for (int i = 0; i < SYNC_CODE_LEN; i++) diff |= (uint8_t)(S.payload[1 + i] ^ (uint8_t)expect[i]);
    return diff == 0;
}

static void read_name(size_t off)
{
    size_t n = S.len > off ? S.len - off : 0;
    if (n > PAIRED_NAME_MAX) n = PAIRED_NAME_MAX;
    size_t k = 0;
    for (size_t i = 0; i < n; i++) { uint8_t c = S.payload[off + i]; if (c >= 0x20 && c != 0x7F) S.name[k++] = (char)c; }
    S.name[k] = '\0';
}

static void hello_ok(bool full)
{
    S.authed = true;
    S.scope = full ? SCOPE_FULL : SCOPE_MSG;
    uint8_t p[9];
    p[0] = SYNC_PROTO_VERSION;
    size_t cnt = full ? photos_count() : 0;         // сопряжение для уведомлений о фото ничего не знает
    p[1] = (uint8_t)cnt; p[2] = (uint8_t)(cnt >> 8);
    p[3] = (uint8_t)PHOTOS_MAX; p[4] = (uint8_t)(PHOTOS_MAX >> 8);
    wr32(p + 5, PHOTO_FULL_MAX_BYTES);
    send_frame(SYNC_T_HELLO_OK, p, sizeof p);
    emit(SYNC_EV_AUTH_OK);
}

static void on_hello(bool locked)
{
    if (S.len < 1 + SYNC_CODE_LEN || S.payload[0] != SYNC_PROTO_VERSION) { send_err(SYNC_T_HELLO, SYNC_E_BAD_FRAME); return; }
    bool full = code_match(S.code);
    bool msg  = code_match(g_notify_code);          // оба сравнения выполняются всегда
    if (locked && !msg) { send_err(SYNC_T_HELLO, SYNC_E_LOCKED); S.auth_fails = MAX_AUTH_FAILS; return; }   // полный доступ при блокировке закрыт
    if (!full && !msg) {
        S.auth_fails++;
        send_err(SYNC_T_HELLO, SYNC_E_AUTH);
        emit(SYNC_EV_AUTH_FAIL);
        return;
    }
    read_name(1 + SYNC_CODE_LEN);
    S.via_code = full;
    hello_ok(full);
}

// HELLO_TOKEN: proto u8, token[16], имя. Токен даёт полный доступ, но не при блокировке PIN (как и одноразовый код).
static void on_hello_token(bool locked)
{
    if (S.len < 1 + PAIRED_TOKEN_LEN || S.payload[0] != SYNC_PROTO_VERSION) { send_err(SYNC_T_HELLO_TOKEN, SYNC_E_BAD_FRAME); return; }
    if (locked) { send_err(SYNC_T_HELLO_TOKEN, SYNC_E_LOCKED); S.auth_fails = MAX_AUTH_FAILS; return; }
    if (!paired_verify(S.payload + 1)) {
        S.auth_fails++;
        send_err(SYNC_T_HELLO_TOKEN, SYNC_E_AUTH);
        emit(SYNC_EV_AUTH_FAIL);
        return;
    }
    read_name(1 + PAIRED_TOKEN_LEN);
    S.via_code = false;
    hello_ok(true);
}

// PAIR_REQ: выдать постоянный токен. Только в сессии с одноразовым кодом, то есть пока на часах открыт экран Sync.
static void on_pair_req(void)
{
    if (!S.via_code) { send_err(SYNC_T_PAIR_REQ, SYNC_E_SCOPE); return; }
    uint8_t tok[PAIRED_TOKEN_LEN];
    if (!paired_add(S.name, tok)) { send_err(SYNC_T_PAIR_REQ, SYNC_E_STORAGE); return; }
    send_frame(SYNC_T_TOKEN, tok, sizeof tok);
    memset(tok, 0, sizeof tok);
    emit(SYNC_EV_PAIRED);
}

static void on_time(void)
{
    if (S.len < 10) { send_err(SYNC_T_TIME, SYNC_E_BAD_FRAME); return; }
    int64_t epoch = 0;
    for (int i = 7; i >= 0; i--) epoch = (epoch << 8) | S.payload[i];
    int tz = (int16_t)((uint16_t)S.payload[8] | ((uint16_t)S.payload[9] << 8));
    if (epoch < 1500000000 || tz < -14 * 60 || tz > 14 * 60) { send_err(SYNC_T_TIME, SYNC_E_BAD_FRAME); return; }
    clock_set(epoch, tz);
    send_ok(SYNC_T_TIME, 0);
    emit(SYNC_EV_TIME_SET);
}

static void on_photo_begin(void)
{
    if (S.len != 20) { send_err(SYNC_T_PHOTO_BEGIN, SYNC_E_BAD_FRAME); return; }
    photo_reset();
    uint32_t id = rd32(S.payload), taken = rd32(S.payload + 4), tn = rd32(S.payload + 8), fn = rd32(S.payload + 12), crc = rd32(S.payload + 16);
    if (tn == 0 || fn == 0 || tn > PHOTO_THUMB_MAX_BYTES || fn > PHOTO_FULL_MAX_BYTES) { send_err(SYNC_T_PHOTO_BEGIN, SYNC_E_TOO_BIG); return; }
    if (photos_exists(id)) { send_ok(SYNC_T_PHOTO_BEGIN, SYNC_S_HAVE); return; }
    if (photos_count() >= PHOTOS_MAX) { send_err(SYNC_T_PHOTO_BEGIN, SYNC_E_STORAGE); return; }
    S.buf = malloc((size_t)tn + fn);
    if (!S.buf) { send_err(SYNC_T_PHOTO_BEGIN, SYNC_E_STORAGE); return; }
    S.photo_active = true;
    S.id = id; S.taken = taken; S.thumb_n = tn; S.full_n = fn; S.crc = crc; S.recv = 0;
    send_ok(SYNC_T_PHOTO_BEGIN, SYNC_S_READY);
    xfer_progress(SYNC_XFER_PHOTO, 0, tn + fn);
}

static void on_photo_end(void)
{
    if (!S.photo_active || S.recv != S.thumb_n + S.full_n) { photo_reset(); send_err(SYNC_T_PHOTO_END, SYNC_E_STATE); return; }
    if (crc32_update(0, S.buf, S.recv) != S.crc) { photo_reset(); send_err(SYNC_T_PHOTO_END, SYNC_E_CRC); return; }
    const uint8_t *thumb = S.buf, *full = S.buf + S.thumb_n;
    if (!photos_check_jpeg(thumb, S.thumb_n, PHOTO_THUMB_MAX, PHOTO_THUMB_MAX, NULL, NULL) ||
        !photos_check_jpeg(full, S.full_n, PHOTO_FULL_MAX_W, PHOTO_FULL_MAX_H, NULL, NULL)) {
        photo_reset(); send_err(SYNC_T_PHOTO_END, SYNC_E_FORMAT); return;
    }
    bool ok = photos_store(S.id, S.taken, thumb, S.thumb_n, full, S.full_n);
    photo_reset();
    if (!ok) { send_err(SYNC_T_PHOTO_END, SYNC_E_STORAGE); return; }
    send_ok(SYNC_T_PHOTO_END, 0);
    emit(SYNC_EV_PHOTO);
}

#define AUDIO_SPACE_RESERVE (64 * 1024)   // запас под обложку (до 20 КБ) и служебные данные файловой системы

// AUDIO_BEGIN: id u32, size u32, crc u32, name_len u8, name. Имя очищается от путей и получает суффикс .wav.
static void on_audio_begin(void)
{
    if (S.len < 13) { send_err(SYNC_T_AUDIO_BEGIN, SYNC_E_BAD_FRAME); return; }
    audio_reset(true);
    uint32_t size = rd32(S.payload + 4), crc = rd32(S.payload + 8);
    size_t nl = S.payload[12];
    if (nl == 0 || nl > 80 || 13 + nl != S.len) { send_err(SYNC_T_AUDIO_BEGIN, SYNC_E_BAD_FRAME); return; }
    if (size < 44 || size > SYNC_AUDIO_MAX_BYTES) { send_err(SYNC_T_AUDIO_BEGIN, SYNC_E_TOO_BIG); return; }
    char name[96];
    size_t k = 0;
    for (size_t i = 0; i < nl && k < 80; i++) {
        uint8_t c = S.payload[13 + i];
        if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = '_';
        name[k++] = (char)c;
    }
    name[k] = '\0';
    if (name[0] == '.') name[0] = '_';
    if (k < 4 || strcasecmp(name + k - 4, ".wav") != 0) snprintf(name + k, sizeof name - k, ".wav");
    snprintf(S.a_path, sizeof S.a_path, "%s/%s", music_dir(), name);
    if (fs_file_size(S.a_path) >= 0) { send_ok(SYNC_T_AUDIO_BEGIN, SYNC_S_HAVE); return; }   // уже есть
    fs_mkdir(music_dir());
    {                                                       // место проверяем до передачи, а не после половины файла
        long long fr = fs_free_bytes(music_dir());
        if (fr >= 0 && fr < (long long)size + AUDIO_SPACE_RESERVE) { send_err(SYNC_T_AUDIO_BEGIN, SYNC_E_NOSPACE); return; }
    }
    {
        size_t pl = strlen(S.a_path) - 4;                   // путь заканчивается на .wav
        memcpy(S.a_cover, S.a_path, pl);
        memcpy(S.a_cover + pl, ".jpg", 5);
    }
    fs_remove(S.a_cover);                                   // обложка от прежнего файла с таким именем
    S.audio_active = true;
    S.a_size = size; S.a_crc = crc; S.a_recv = 0; S.a_run = 0;
    send_ok(SYNC_T_AUDIO_BEGIN, SYNC_S_READY);
    xfer_progress(SYNC_XFER_AUDIO, 0, size);
}

static void on_audio_cover(void)
{
    if (!S.audio_active || S.a_recv != 0) { send_err(SYNC_T_AUDIO_COVER, SYNC_E_STATE); return; }
    if (S.len == 0 || S.len > 20000) { send_err(SYNC_T_AUDIO_COVER, SYNC_E_TOO_BIG); return; }
    if (!photos_check_jpeg(S.payload, S.len, 160, 160, NULL, NULL)) { send_err(SYNC_T_AUDIO_COVER, SYNC_E_FORMAT); return; }
    if (!fs_write_file(S.a_cover, (const char *)S.payload, S.len)) { send_err(SYNC_T_AUDIO_COVER, SYNC_E_STORAGE); return; }
    send_ok(SYNC_T_AUDIO_COVER, 0);
}

static void on_audio_end(void)
{
    if (!S.audio_active || S.a_recv != S.a_size) { audio_reset(true); send_err(SYNC_T_AUDIO_END, SYNC_E_STATE); return; }
    wav_info_t w;
    if (S.a_run != S.a_crc) { audio_reset(true); send_err(SYNC_T_AUDIO_END, SYNC_E_CRC); return; }
    if (!audio_wav_info(S.a_path, &w)) { audio_reset(true); send_err(SYNC_T_AUDIO_END, SYNC_E_FORMAT); return; }
    audio_reset(false);
    send_ok(SYNC_T_AUDIO_END, 0);
    emit(SYNC_EV_AUDIO);
}

// FW_BEGIN: size u32, crc32 u32. Прошивку принимает только сеанс по одноразовому коду (часы в руках у владельца, открыт экран Sync):
// токен и постоянный код уведомлений для этого не годятся, их можно подсмотреть в сети (трафик не шифруется).
static void on_fw_begin(void)
{
    fw_reset();
    if (!S.via_code || S.scope != SCOPE_FULL) { send_err(SYNC_T_FW_BEGIN, SYNC_E_SCOPE); return; }
    if (!ota_available()) { send_err(SYNC_T_FW_BEGIN, SYNC_E_UNSUPPORTED); return; }
    if (S.len != 8) { send_err(SYNC_T_FW_BEGIN, SYNC_E_BAD_FRAME); return; }
    uint32_t size = rd32(S.payload), crc = rd32(S.payload + 4);
    if (size < SYNC_FW_MIN_BYTES) { send_err(SYNC_T_FW_BEGIN, SYNC_E_FORMAT); return; }
    if (size > SYNC_FW_MAX_BYTES) { send_err(SYNC_T_FW_BEGIN, SYNC_E_TOO_BIG); return; }
    int pct; bool chg;
    if (plat_battery(&pct, &chg) && !chg && pct < SYNC_FW_MIN_BATTERY) { send_err(SYNC_T_FW_BEGIN, SYNC_E_LOWBATT); return; }
    photo_reset();
    audio_reset(true);
    if (!ota_begin(size)) { send_err(SYNC_T_FW_BEGIN, SYNC_E_STORAGE); return; }
    S.fw_active = true;
    S.fw_size = size; S.fw_crc = crc; S.fw_recv = 0; S.fw_run = 0;
    send_ok(SYNC_T_FW_BEGIN, SYNC_S_READY);
    xfer_progress(SYNC_XFER_FW, 0, size);          // экран часов покажет полосу с 0%
}

static void on_fw_end(void)
{
    if (!S.fw_active || S.fw_recv != S.fw_size) { fw_reset(); send_err(SYNC_T_FW_END, SYNC_E_STATE); return; }
    if (S.fw_run != S.fw_crc) { fw_reset(); send_err(SYNC_T_FW_END, SYNC_E_CRC); return; }
    int e = ota_end();                  // проверка образа и выбор слота; после этого дескриптор приёма закрыт
    S.fw_active = false;
    S.fw_recv = 0;
    if (e != OTA_OK) { send_err(SYNC_T_FW_END, e == OTA_E_FORMAT ? SYNC_E_FORMAT : SYNC_E_STORAGE); return; }
    send_ok(SYNC_T_FW_END, 0);
    xfer_progress(SYNC_XFER_FW, 1, 1);             // 100%: полоса остаётся до перезагрузки
    emit(SYNC_EV_FIRMWARE);
    ota_restart_soon();
}

// NOTE_BEGIN: id u32, ts u32, size u32, crc u32. Текст приходит кадрами NOTE_DATA (до 16384 байт) в обычном порядке кадров.
static void on_note_begin(void)
{
    note_reset(true);
    if (S.len != 16) { send_err(SYNC_T_NOTE_BEGIN, SYNC_E_BAD_FRAME); return; }
    uint32_t id = rd32(S.payload), ts = rd32(S.payload + 4), size = rd32(S.payload + 8), crc = rd32(S.payload + 12);
    if (size == 0 || size > SYNC_NOTE_MAX_BYTES) { send_err(SYNC_T_NOTE_BEGIN, SYNC_E_TOO_BIG); return; }
    if (notes_has(id)) { send_ok(SYNC_T_NOTE_BEGIN, SYNC_S_HAVE); return; }
    if (notes_count() >= NOTES_MAX) { send_err(SYNC_T_NOTE_BEGIN, SYNC_E_STORAGE); return; }
    long long fr = fs_free_bytes(WATCH_ROOT "data");
    if (fr >= 0 && fr < (long long)size + 16 * 1024) { send_err(SYNC_T_NOTE_BEGIN, SYNC_E_NOSPACE); return; }
    char t[140]; notes_tmp_path(t, sizeof t); fs_remove(t);
    S.note_active = true; S.n_id = id; S.n_ts = ts; S.n_size = size; S.n_crc = crc; S.n_recv = 0;
    send_ok(SYNC_T_NOTE_BEGIN, SYNC_S_READY);
}

static void on_note_data(void)
{
    if (!S.note_active || S.n_recv + S.len > S.n_size) { note_reset(true); send_err(SYNC_T_NOTE_DATA, SYNC_E_STATE); return; }
    char t[140]; notes_tmp_path(t, sizeof t);
    if (!fs_append_file(t, S.payload, S.len)) { note_reset(true); send_err(SYNC_T_NOTE_DATA, SYNC_E_STORAGE); return; }
    S.n_recv += S.len;
}

static void on_note_end(void)
{
    if (!S.note_active || S.n_recv != S.n_size) { note_reset(true); send_err(SYNC_T_NOTE_END, SYNC_E_STATE); return; }
    char t[140]; notes_tmp_path(t, sizeof t);
    size_t n = 0;
    char *d = fs_read_file_n(t, SYNC_NOTE_MAX_BYTES + 16, &n);
    uint32_t crc = d ? crc32_update(0, d, n) : 0;
    free(d);
    if (!d || n != S.n_size || crc != S.n_crc) { note_reset(true); send_err(SYNC_T_NOTE_END, SYNC_E_CRC); return; }
    if (!notes_commit(S.n_id, S.n_ts)) { note_reset(true); send_err(SYNC_T_NOTE_END, SYNC_E_STORAGE); return; }
    note_reset(false);
    send_ok(SYNC_T_NOTE_END, 0);
    emit(SYNC_EV_NOTE);
}

// LOG_GET: журнал памяти кусками (кадр send_frame не больше 810 байт), в конце OK. Пустой журнал - только OK.
static void on_log_get(void)
{
    size_t n = 0;
    char *log = memlog_read(&n);
    for (size_t off = 0; log && off < n; off += SYNC_LOG_CHUNK) {
        size_t k = n - off < SYNC_LOG_CHUNK ? n - off : SYNC_LOG_CHUNK;
        send_frame(SYNC_T_LOG, (const uint8_t *)log + off, k);
    }
    free(log);
    send_ok(SYNC_T_LOG_GET, 0);
}

static void on_list(void)
{
    uint32_t ids[200];
    int n = photos_list(ids, NULL, 200);
    uint8_t p[2 + 200 * 4];
    p[0] = (uint8_t)n; p[1] = (uint8_t)(n >> 8);
    for (int i = 0; i < n; i++) wr32(p + 2 + 4 * i, ids[i]);
    send_frame(SYNC_T_LIST, p, (size_t)(2 + 4 * n));
}

static void on_delete(void)
{
    if (S.len != 4) { send_err(SYNC_T_PHOTO_DELETE, SYNC_E_BAD_FRAME); return; }
    if (photos_delete(rd32(S.payload))) { send_ok(SYNC_T_PHOTO_DELETE, 0); emit(SYNC_EV_PHOTO_DELETED); }
    else send_err(SYNC_T_PHOTO_DELETE, SYNC_E_STATE);
}

// MESSAGE: id u32, ts u32, app_len u8, title_len u8, text_len u16, app, title, text. Длины должны сходиться с размером кадра.
static void on_message(void)
{
    if (S.len < 12) { send_err(SYNC_T_MESSAGE, SYNC_E_BAD_FRAME); return; }
    uint32_t id = rd32(S.payload), ts = rd32(S.payload + 4);
    size_t al = S.payload[8], tl = S.payload[9], xl = (size_t)S.payload[10] | ((size_t)S.payload[11] << 8);
    if (al > SYNC_MSG_APP_MAX || tl > SYNC_MSG_TITLE_MAX || xl > SYNC_MSG_TEXT_MAX || 12 + al + tl + xl != S.len) {
        send_err(SYNC_T_MESSAGE, al > SYNC_MSG_APP_MAX || tl > SYNC_MSG_TITLE_MAX || xl > SYNC_MSG_TEXT_MAX ? SYNC_E_TOO_BIG : SYNC_E_BAD_FRAME);
        return;
    }
    char app[SYNC_MSG_APP_MAX + 1], title[SYNC_MSG_TITLE_MAX + 1], text[SYNC_MSG_TEXT_MAX + 1];
    memcpy(app, S.payload + 12, al);           app[al] = '\0';
    memcpy(title, S.payload + 12 + al, tl);    title[tl] = '\0';
    memcpy(text, S.payload + 12 + al + tl, xl); text[xl] = '\0';
    messages_add(id, ts, app, title, text);
    send_ok(SYNC_T_MESSAGE, 0);
    emit(SYNC_EV_MESSAGE);
}

// Возвращает false, если соединение надо закрыть.
static bool on_frame(void)
{
    bool locked = lock_screen_is_locked();
    if (S.type == SYNC_T_BYE) { g_why = "phone said bye"; return false; }
    if (S.type == SYNC_T_HELLO) {
        on_hello(locked);
        if (S.auth_fails >= MAX_AUTH_FAILS) { g_why = locked ? "watch is locked" : "3 wrong codes"; return false; }
        return true;
    }
    if (S.type == SYNC_T_HELLO_TOKEN) {
        on_hello_token(locked);
        if (S.auth_fails >= MAX_AUTH_FAILS) { g_why = locked ? "watch is locked" : "3 wrong tokens"; return false; }
        return true;
    }
    if (locked && S.scope != SCOPE_MSG) { send_err(S.type, SYNC_E_LOCKED); g_why = "watch is locked"; return false; }
    if (!S.authed) { send_err(S.type, SYNC_E_STATE); g_why = "frame before HELLO"; return false; }
    if (S.scope == SCOPE_MSG && S.type != SYNC_T_TIME && S.type != SYNC_T_MESSAGE) {
        send_err(S.type, SYNC_E_SCOPE);
        return true;
    }
    switch (S.type) {
    case SYNC_T_TIME:         on_time(); break;
    case SYNC_T_PAIR_REQ:     on_pair_req(); break;
    case SYNC_T_MESSAGE:      on_message(); break;
    case SYNC_T_AUDIO_BEGIN:  on_audio_begin(); break;
    case SYNC_T_AUDIO_COVER:  on_audio_cover(); break;
    case SYNC_T_AUDIO_END:    on_audio_end(); break;
    case SYNC_T_FW_BEGIN:     on_fw_begin(); break;
    case SYNC_T_FW_END:       on_fw_end(); break;
    case SYNC_T_RESOURCE_BEGIN: on_resource_begin(); break;
    case SYNC_T_RESOURCE_END:   on_resource_end(); break;
    case SYNC_T_PHOTO_BEGIN:  on_photo_begin(); break;
    case SYNC_T_PHOTO_END:    on_photo_end(); break;
    case SYNC_T_PHOTO_LIST:   on_list(); break;
    case SYNC_T_LOG_GET:      on_log_get(); break;
    case SYNC_T_NOTE_BEGIN:   on_note_begin(); break;
    case SYNC_T_NOTE_DATA:    on_note_data(); break;
    case SYNC_T_NOTE_END:     on_note_end(); break;
    case SYNC_T_PHOTO_DELETE: on_delete(); break;
    default:                  send_err(S.type, SYNC_E_BAD_FRAME); break;
    }
    return true;
}

bool sync_rx_feed(const uint8_t *d, size_t n)
{
    if (!S.open) { g_why = "no open session"; return false; }
    while (n > 0) {
        if (S.hdr_n < 5) {                          // читаем заголовок кадра
            S.hdr[S.hdr_n++] = *d++; n--;
            if (S.hdr_n < 5) continue;
            S.type = S.hdr[0];
            S.len = rd32(S.hdr + 1);
            S.got = 0;
            if (S.len > SYNC_MAX_FRAME) { send_err(S.type, SYNC_E_TOO_BIG); g_why = "frame too big"; return false; }
            if (S.type != SYNC_T_PHOTO_DATA && S.type != SYNC_T_AUDIO_DATA && S.type != SYNC_T_FW_DATA && S.type != SYNC_T_RESOURCE_DATA) {
                free(S.payload);
                S.payload = malloc(S.len ? S.len : 1);
                if (!S.payload) { g_why = "out of memory"; return false; }
            } else if (S.type == SYNC_T_AUDIO_DATA) {
                if (!S.authed || S.scope != SCOPE_FULL || !S.audio_active) { send_err(S.type, SYNC_E_STATE); g_why = "audio data without BEGIN"; return false; }
            } else if (S.type == SYNC_T_FW_DATA) {
                if (!S.authed || S.scope != SCOPE_FULL || !S.via_code || !S.fw_active) { send_err(S.type, SYNC_E_STATE); g_why = "firmware data without BEGIN"; return false; }
            } else if (S.type == SYNC_T_RESOURCE_DATA) {
                if (!S.authed || S.scope != SCOPE_FULL || !S.via_code || !S.resource_active) { send_err(S.type, SYNC_E_STATE); g_why = "resource data without BEGIN"; return false; }
            } else if (!S.authed || !S.photo_active) {
                send_err(S.type, SYNC_E_STATE);
                g_why = "photo data without BEGIN";
                return false;
            }
            if (S.len == 0) {                       // пустой кадр: сразу обработать
                S.hdr_n = 0;
                if (S.type == SYNC_T_PHOTO_DATA || S.type == SYNC_T_AUDIO_DATA || S.type == SYNC_T_FW_DATA || S.type == SYNC_T_RESOURCE_DATA) continue;
                if (!on_frame()) return false;
            }
            continue;
        }
        size_t take = S.len - S.got;                // читаем данные кадра
        if (take > n) take = n;
        if (S.type == SYNC_T_AUDIO_DATA) {
            if (S.a_recv + take > S.a_size) { send_err(S.type, SYNC_E_TOO_BIG); audio_reset(true); g_why = "audio data overflow"; return false; }
            if (!fs_append_file(S.a_path, d, take)) { send_err(S.type, SYNC_E_STORAGE); audio_reset(true); g_why = "storage write failed"; return false; }
            S.a_run = crc32_update(S.a_run, d, take);
            S.a_recv += (uint32_t)take;
            xfer_progress(SYNC_XFER_AUDIO, S.a_recv, S.a_size);
        } else if (S.type == SYNC_T_RESOURCE_DATA) {
            if (S.resource_recv + take > S.resource_size) { send_err(S.type, SYNC_E_TOO_BIG); resource_reset(true); g_why = "resource data overflow"; return false; }
            char tmp[180]; snprintf(tmp, sizeof tmp, "%s.ota.tmp", resource_path(S.resource_id));
            if (!fs_append_file(tmp, d, take)) { send_err(S.type, SYNC_E_STORAGE); resource_reset(true); g_why = "resource write failed"; return false; }
            S.resource_recv += (uint32_t)take;
            xfer_progress(SYNC_XFER_RESOURCE, S.resource_recv, S.resource_size);
        } else if (S.type == SYNC_T_FW_DATA) {
            if (S.fw_recv + take > S.fw_size) { send_err(S.type, SYNC_E_TOO_BIG); fw_reset(); g_why = "firmware data overflow"; return false; }
            int e = ota_write(d, take);
            if (e != OTA_OK) { send_err(S.type, e == OTA_E_FORMAT ? SYNC_E_FORMAT : SYNC_E_STORAGE); fw_reset(); g_why = "firmware write failed"; return false; }
            S.fw_run = crc32_update(S.fw_run, d, take);
            S.fw_recv += (uint32_t)take;
            xfer_progress(SYNC_XFER_FW, S.fw_recv, S.fw_size);
        } else if (S.type == SYNC_T_PHOTO_DATA) {
            if (S.recv + take > S.thumb_n + S.full_n) { send_err(S.type, SYNC_E_TOO_BIG); photo_reset(); g_why = "photo data overflow"; return false; }
            memcpy(S.buf + S.recv, d, take);
            S.recv += (uint32_t)take;
            xfer_progress(SYNC_XFER_PHOTO, S.recv, S.thumb_n + S.full_n);
        } else {
            memcpy(S.payload + S.got, d, take);
        }
        S.got += (uint32_t)take; d += take; n -= take;
        if (S.got == S.len) {
            S.hdr_n = 0;
            if (S.type != SYNC_T_PHOTO_DATA && S.type != SYNC_T_AUDIO_DATA && S.type != SYNC_T_FW_DATA && S.type != SYNC_T_RESOURCE_DATA && !on_frame()) return false;
        }
    }
    return true;
}
