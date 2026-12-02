// audio_esp.c - звук на плате через официальный BSP Waveshare и esp_codec_dev.
//   Пины (из BSP): I2C SCL14/SDA15, I2S MCLK16 BCLK41 WS45 DOUT40 DIN42, усилитель динамика GPIO46 (включает BSP).
//   Шина I2S у BSP одна и работает на 24 кГц, поэтому:
//     воспроизведение: любой 16-битный WAV (8 кГц и выше, моно/стерео) -> 24 кГц стерео;
//     запись: микрофон 1 (слот 0 ES7210) 24 кГц -> 16 кГц моно, как ждёт watch/audio (AUDIO_REC_RATE).
#include "audio_esp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_codec_dev.h"
#include "bsp/esp32_s3_touch_amoled_2_06.h"
#include "watch/audio.h"
#include "driver/i2s_std.h"

static const char *TAG = "audio_esp";

#define BUS_RATE     24000
#define CHUNK        480            // 20 мс при 24 кГц
#define MIC_GAIN_DB  24.0f
#define MIC_MASK     0x01           // слот/микрофон 1

static esp_codec_dev_handle_t s_spk, s_mic;
static volatile int s_vol = 70;
// Один мьютекс на все операции с s_spk: open / close / set_vol. Во время write и ожидания задачи его НЕ держим.
static SemaphoreHandle_t s_spk_lock;
static bool s_spk_open;   // только под s_spk_lock

// ---------- простой линейный ресемплер (моно, дробный шаг 16.16) ----------
typedef struct { uint32_t step, acc; int16_t prev; } rs_t;

static void rs_init(rs_t *r, uint32_t in_rate, uint32_t out_rate)
{
    r->step = (uint32_t)(((uint64_t)in_rate << 16) / out_rate);
    r->acc = 0;
    r->prev = 0;
}

// Возвращает число выходных отсчётов. out должен вмещать n * in_rate / out_rate + 2.
static size_t rs_run(rs_t *r, const int16_t *in, size_t n, int16_t *out)
{
    size_t o = 0;
    while (((r->acc >> 16) + 1) <= n) {
        uint32_t i = r->acc >> 16, f = r->acc & 0xFFFF;
        int32_t a = i == 0 ? r->prev : in[i - 1];
        int32_t b = in[i];
        out[o++] = (int16_t)(a + (((b - a) * (int32_t)f) >> 16));
        r->acc += r->step;
    }
    r->acc -= (uint32_t)n << 16;
    r->prev = in[n - 1];
    return o;
}

// ---------- воспроизведение ----------
typedef struct { FILE *f; uint32_t rate; uint16_t channels; uint32_t remain; } play_t;
static volatile bool s_play_stop, s_play_alive;

// Задача и буферы создаются один раз при старте, пока внутренняя куча не фрагментирована: после Wi-Fi самый большой
// свободный блок бывает меньше 4 КБ, и xTaskCreate(стек 4096) на каждый трек не проходил (звука нет, плеер "играет").
#define MAX_OUT (CHUNK * BUS_RATE / 8000 + 4)   // худший случай: вход 8 кГц
static SemaphoreHandle_t s_play_go;
static play_t *s_job;
static uint8_t *s_raw;
static int16_t *s_mono, *s_res, *s_st;

// Буфер stdio для чтения WAV с карты: во внутренней DMA-памяти, выровнен, размер кратен сектору (512).
// Тогда sdmmc читает прямо в него и не выделяет временный буфер (иначе при нехватке памяти:
// "sdmmc_read_sectors: not enough mem, err=0x101" -> fread возвращает 0 -> трек обрывается молча).
#define FBUF_SZ 2048
static uint8_t *s_fbuf;

static void *big_alloc(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : heap_caps_malloc(n, MALLOC_CAP_8BIT);
}

static void play_run(play_t *p)
{
    const size_t frame = 2u * p->channels;
    uint8_t *raw = s_raw;
    int16_t *mono = s_mono, *res = s_res, *st = s_st;
    rs_t rs;
    rs_init(&rs, p->rate, BUS_RATE);
    uint32_t total = 0;
    const char *why = "конец данных";
    int werr = 0;
    ESP_LOGI(TAG, "play_task: старт, %u Гц, %u кан., данных %u Б, vol=%d", (unsigned)p->rate, p->channels, (unsigned)p->remain, s_vol);

    while (!s_play_stop && p->remain) {
        size_t want = p->remain < CHUNK * frame ? p->remain : CHUNK * frame;
        size_t got = 0;
        for (int t = 0; t < 20; t++) {   // сбой чтения с карты (нехватка памяти и т.п.) бывает временным: пробуем ещё до ~200 мс
            got = fread(raw, 1, want, p->f);
            if (got >= frame || feof(p->f)) break;
            ESP_LOGW(TAG, "fread: %u из %u Б, повтор %d", (unsigned)got, (unsigned)want, t + 1);
            clearerr(p->f);
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        size_t n = got / frame;
        if (n == 0) { why = "fread вернул 0"; break; }
        p->remain -= (uint32_t)(n * frame);
        const int16_t *s16 = (const int16_t *)raw;
        for (size_t i = 0; i < n; i++)
            mono[i] = p->channels == 1 ? s16[i] : (int16_t)(((int32_t)s16[2 * i] + s16[2 * i + 1]) / 2);
        size_t m = rs_run(&rs, mono, n, res);
        for (size_t i = 0; i < m; i++) st[2 * i] = st[2 * i + 1] = res[i];
        if (m) {
            werr = esp_codec_dev_write(s_spk, st, (int)(m * 4));
            if (werr != ESP_CODEC_DEV_OK) { why = "ошибка write"; break; }
            total += (uint32_t)(m * 4);
        }
    }
    if (s_play_stop) why = "stop";
    ESP_LOGI(TAG, "play_task: конец (%s), write_err=%d, записано %u Б", why, werr, (unsigned)total);
    xSemaphoreTake(s_spk_lock, portMAX_DELAY);
    if (s_spk_open) { esp_codec_dev_close(s_spk); s_spk_open = false; }
    xSemaphoreGive(s_spk_lock);
    fclose(p->f);
    free(p);
    s_play_alive = false;
}

static void play_worker(void *arg)
{
    for (;;) {
        xSemaphoreTake(s_play_go, portMAX_DELAY);
        play_t *p = s_job;
        s_job = NULL;
        if (p) play_run(p);
    }
}

static void hw_play_stop(void)
{
    if (!s_play_alive) return;
    s_play_stop = true;
    for (int i = 0; i < 100 && s_play_alive; i++) vTaskDelay(pdMS_TO_TICKS(10));
}

static bool hw_play_start(const char *path, uint32_t start_ms)
{
    hw_play_stop();
    if (!s_play_go) { ESP_LOGE(TAG, "play_start: рабочая задача не создана"); return false; }
    if (s_play_alive) { ESP_LOGW(TAG, "play_start: предыдущее воспроизведение ещё не остановилось"); return false; }
    wav_info_t wi;
    if (!audio_wav_info(path, &wi) || wi.bits != 16 || wi.channels < 1 || wi.channels > 2 || wi.rate < 8000) {
        ESP_LOGW(TAG, "WAV не подходит: %s", path);
        return false;
    }
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    uint32_t frame = 2u * wi.channels;
    uint64_t skip = (uint64_t)start_ms * wi.rate / 1000 * frame;
    if (skip > wi.data_bytes) skip = wi.data_bytes;
    // Читаем кусками, начинающимися на границе буфера (кратной сектору): сначала встаём на ближайшую границу назад
    // и отбрасываем лишнее, дальше каждое заполнение буфера - ровно FBUF_SZ байт по выровненному смещению.
    uint32_t pos = (uint32_t)(wi.data_off + skip);
    if (s_fbuf) {
        setvbuf(f, (char *)s_fbuf, _IOFBF, FBUF_SZ);
        uint32_t base = pos & ~(uint32_t)(FBUF_SZ - 1);
        bool ok = fseek(f, (long)base, SEEK_SET) == 0;
        for (uint32_t left = pos - base; ok && left;) {
            size_t k = left < (CHUNK * 4) ? left : (CHUNK * 4);
            if (fread(s_raw, 1, k, f) != k) ok = false;
            left -= (uint32_t)k;
        }
        if (!ok) { ESP_LOGW(TAG, "play_start: не удалось встать на позицию %u", (unsigned)pos); fclose(f); return false; }
    } else {
        fseek(f, (long)pos, SEEK_SET);
    }

    esp_codec_dev_sample_info_t fs = { .bits_per_sample = 16, .channel = 2, .sample_rate = BUS_RATE };
    xSemaphoreTake(s_spk_lock, portMAX_DELAY);
    if (esp_codec_dev_open(s_spk, &fs) != ESP_CODEC_DEV_OK) {
        xSemaphoreGive(s_spk_lock);
        fclose(f);
        return false;
    }
    s_spk_open = true;
    int em = esp_codec_dev_set_out_mute(s_spk, false);
    int ev = esp_codec_dev_set_out_vol(s_spk, s_vol);
    xSemaphoreGive(s_spk_lock);
    ESP_LOGI(TAG, "play_start: %s, с %u мс, mute->%d vol(%d)->%d", path, (unsigned)start_ms, em, (int)s_vol, ev);

    play_t *p = malloc(sizeof *p);
    if (!p) {
        xSemaphoreTake(s_spk_lock, portMAX_DELAY);
        esp_codec_dev_close(s_spk); s_spk_open = false;
        xSemaphoreGive(s_spk_lock);
        fclose(f);
        return false;
    }
    *p = (play_t){ .f = f, .rate = wi.rate, .channels = wi.channels, .remain = (uint32_t)(wi.data_bytes - skip) };
    s_job = p;
    s_play_stop = false;
    s_play_alive = true;
    xSemaphoreGive(s_play_go);
    return true;
}

static void hw_set_volume(int pct)
{
    s_vol = pct;
    if (!s_spk || !s_spk_lock) return;
    xSemaphoreTake(s_spk_lock, portMAX_DELAY);
    if (s_spk_open) {   // на закрытом устройстве не нужно: громкость ставится при открытии
        int e = esp_codec_dev_set_out_vol(s_spk, pct);
        if (e != ESP_CODEC_DEV_OK) ESP_LOGW(TAG, "set_out_vol(%d) -> %d", pct, e);
    }
    xSemaphoreGive(s_spk_lock);
}

// ---------- запись ----------
typedef struct { FILE *f; } rec_t;
static volatile bool s_rec_stop, s_rec_pause, s_rec_alive;
static volatile int s_level;

static void put32(uint8_t *b, uint32_t v) { b[0] = v; b[1] = v >> 8; b[2] = v >> 16; b[3] = v >> 24; }

static void wav_header(uint8_t *h, uint32_t data_bytes)
{
    memcpy(h, "RIFF", 4);  put32(h + 4, 36 + data_bytes);
    memcpy(h + 8, "WAVEfmt ", 8);  put32(h + 16, 16);
    h[20] = 1; h[21] = 0;                       // PCM
    h[22] = 1; h[23] = 0;                       // моно
    put32(h + 24, AUDIO_REC_RATE);
    put32(h + 28, AUDIO_REC_RATE * 2);
    h[32] = 2; h[33] = 0; h[34] = 16; h[35] = 0;
    memcpy(h + 36, "data", 4);  put32(h + 40, data_bytes);
}

// Как и воспроизведение: задача и буферы создаются один раз при старте (audio_esp_init), пока внутренняя куча не
// фрагментирована. Раньше xTaskCreate(стек 8192) вызывался на каждую запись, а после Wi-Fi самый большой свободный
// блок внутренней RAM был 7680 Б -> «ALLOC FAIL 8192B caps=0x804», запись не стартовала.
static SemaphoreHandle_t s_rec_go;
static rec_t *s_rec_job;
static int16_t *s_rec_in, *s_rec_out;

static void rec_run(rec_t *r)
{
    int16_t *in = s_rec_in, *out = s_rec_out;
    rs_t rs;
    rs_init(&rs, BUS_RATE, AUDIO_REC_RATE);
    uint32_t bytes = 0;

    while (!s_rec_stop) {
        if (esp_codec_dev_read(s_mic, in, CHUNK * sizeof(int16_t)) != ESP_CODEC_DEV_OK) break;
        if (s_rec_pause) { s_level = 0; continue; }              // на паузе читаем и выбрасываем, чтобы шина не переполнялась
        int peak = 0;
        for (int i = 0; i < CHUNK; i++) { int v = in[i] < 0 ? -in[i] : in[i]; if (v > peak) peak = v; }
        int lvl = peak * 100 / 12000;
        if (lvl > 100) lvl = 100;
        s_level = lvl > s_level ? lvl : s_level * 3 / 4;
        size_t m = rs_run(&rs, in, CHUNK, out);
        if (fwrite(out, 2, m, r->f) != m) break;
        bytes += (uint32_t)(m * 2);
    }
    uint8_t h[44];
    wav_header(h, bytes);
    fseek(r->f, 0, SEEK_SET);
    fwrite(h, 1, sizeof h, r->f);
    fclose(r->f);
    esp_codec_dev_close(s_mic);
    free(r);
    s_level = 0;
    s_rec_alive = false;
}

static void rec_worker(void *arg)
{
    for (;;) {
        xSemaphoreTake(s_rec_go, portMAX_DELAY);
        rec_t *r = s_rec_job;
        s_rec_job = NULL;
        if (r) rec_run(r);
    }
}

static bool hw_rec_start(const char *path)
{
    if (s_rec_alive) return false;
    if (!s_rec_go) { ESP_LOGE(TAG, "rec_start: рабочая задача не создана"); return false; }
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    uint8_t h[44];
    wav_header(h, 0);
    fwrite(h, 1, sizeof h, f);

    esp_codec_dev_sample_info_t fs = { .bits_per_sample = 16, .channel = 1, .channel_mask = MIC_MASK, .sample_rate = BUS_RATE };
    if (esp_codec_dev_open(s_mic, &fs) != ESP_CODEC_DEV_OK) { fclose(f); return false; }
    esp_codec_dev_set_in_channel_gain(s_mic, MIC_MASK, MIC_GAIN_DB);

    rec_t *r = malloc(sizeof *r);
    if (!r) { esp_codec_dev_close(s_mic); fclose(f); return false; }
    r->f = f;
    s_rec_stop = s_rec_pause = false;
    s_level = 0;
    s_rec_alive = true;
    s_rec_job = r;
    xSemaphoreGive(s_rec_go);
    return true;
}

static void hw_rec_stop(void)
{
    if (!s_rec_alive) return;
    s_rec_stop = true;
    for (int i = 0; i < 100 && s_rec_alive; i++) vTaskDelay(pdMS_TO_TICKS(10));
}

static int  hw_rec_level(void)  { return s_level; }
static void hw_rec_pause(void)  { s_rec_pause = true; }
static void hw_rec_resume(void) { s_rec_pause = false; }

esp_err_t audio_esp_init(void)
{
    const i2s_std_config_t i2s_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(BUS_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                        I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = BSP_I2S_MCLK,
            .bclk = BSP_I2S_SCLK,
            .ws   = BSP_I2S_LCLK,
            .dout = BSP_I2S_DOUT,
            .din  = BSP_I2S_DSIN,
        },
    };
    esp_err_t e = bsp_audio_init(&i2s_cfg);
    if (e != ESP_OK) { ESP_LOGE(TAG, "аудиошина: %s", esp_err_to_name(e)); return e; }

    s_spk_lock = xSemaphoreCreateMutex();
    if (!s_spk_lock) return ESP_ERR_NO_MEM;
    s_fbuf = heap_caps_aligned_alloc(32, FBUF_SZ, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!s_fbuf) ESP_LOGW(TAG, "нет DMA-буфера под чтение WAV: чтение без выравнивания (возможны сбои при нехватке памяти)");
    s_raw  = big_alloc(CHUNK * 4);
    s_mono = big_alloc(CHUNK * sizeof(int16_t));
    s_res  = big_alloc(MAX_OUT * sizeof(int16_t));
    s_st   = big_alloc(MAX_OUT * 2 * sizeof(int16_t));
    s_play_go = xSemaphoreCreateBinary();
    if (!s_raw || !s_mono || !s_res || !s_st || !s_play_go ||
        xTaskCreate(play_worker, "play", 4096, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "не удалось создать задачу/буферы воспроизведения (внутр. своб. %u, макс. блок %u)",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        s_play_go = NULL;
        return ESP_ERR_NO_MEM;
    }
    // Задача записи: не критична для остального звука, поэтому при нехватке памяти только предупреждаем.
    s_rec_in  = big_alloc(CHUNK * sizeof(int16_t));
    s_rec_out = big_alloc((CHUNK * AUDIO_REC_RATE / BUS_RATE + 4) * sizeof(int16_t));
    s_rec_go  = xSemaphoreCreateBinary();
    bool rec_ok = s_rec_in && s_rec_out && s_rec_go;
    if (rec_ok) {
        static const uint32_t stacks[] = { 6144, 4096 };
        rec_ok = false;
        for (int i = 0; i < 2 && !rec_ok; i++)
            rec_ok = xTaskCreate(rec_worker, "rec", stacks[i], NULL, 5, NULL) == pdPASS;
    }
    if (!rec_ok) {
        ESP_LOGE(TAG, "не удалось создать задачу записи (внутр. своб. %u, макс. блок %u)",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        s_rec_go = NULL;
    }
    s_spk = bsp_audio_codec_speaker_init();
    s_mic = bsp_audio_codec_microphone_init();
    if (!s_spk || !s_mic) { ESP_LOGE(TAG, "кодек динамика/микрофона не создан"); return ESP_FAIL; }

    static const audio_hw_t hw = {
        .play_start = hw_play_start, .play_stop = hw_play_stop, .set_volume = hw_set_volume,
        .rec_start = hw_rec_start, .rec_stop = hw_rec_stop, .rec_level = hw_rec_level,
        .rec_pause = hw_rec_pause, .rec_resume = hw_rec_resume,
    };
    audio_set_hw(&hw);
    return ESP_OK;
}
