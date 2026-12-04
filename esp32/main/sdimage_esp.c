// sdimage_esp.c - образ microSD для восстановления файлов (plat_sd_image, см. watch/plat.h).
// Карта читается по секторам напрямую (sdmmc_read_sectors), файловая система не нужна: так можно снять копию с карты,
// у которой FAT повреждена. Ничего не пишется. Отдача - простой HTTP на порту 8789, одно соединение за раз:
//   curl -C - -o sd.img http://<адрес часов>:8789/sd.img     (-C - докачивает после обрыва, работает Range)
// Нечитаемый сектор заменяется нулями (счётчик в логе), чтобы образ получился целиком.
#include "watch/plat.h"
#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "sdmmc_cmd.h"
#include "bsp/esp-bsp.h"

#define SDIMG_PORT   8789
#define SECT         512u
#define CHUNK_SECT   16u        // 8 КБ за чтение; при нехватке памяти 4 сектора
#define REQ_MAX      1024

static const char *TAG = "sdimage";
static volatile bool g_run;
static TaskHandle_t  g_task;

static void reply_status(int c, const char *line)
{
    char b[128];
    int n = snprintf(b, sizeof b, "HTTP/1.1 %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", line);
    send(c, b, (size_t)n, 0);
}

static bool send_all(int fd, const void *p, size_t n)
{
    const uint8_t *b = p;
    while (n) {
        int k = send(fd, b, n, 0);
        if (k <= 0) return false;
        b += k;
        n -= (size_t)k;
    }
    return true;
}

// Читает n секторов с повторами; если не вышло, по одному, а нечитаемый сектор заменяет нулями. bad - счётчик таких секторов.
static void read_sectors(uint8_t *buf, uint32_t first, uint32_t n, uint32_t *bad)
{
    for (int t = 0; t < 3; t++)
        if (sdmmc_read_sectors(bsp_sdcard, buf, first, n) == ESP_OK) return;
    for (uint32_t i = 0; i < n; i++) {
        bool ok = false;
        for (int t = 0; t < 3 && !ok; t++) ok = sdmmc_read_sectors(bsp_sdcard, buf + i * SECT, first + i, 1) == ESP_OK;
        if (!ok) { memset(buf + i * SECT, 0, SECT); (*bad)++; }
    }
}

// Значение Range: bytes=N- (только начало, этого хватает для curl -C -). Нет заголовка: 0.
static uint64_t parse_range_start(const char *req)
{
    char low[REQ_MAX];
    size_t i = 0;
    for (; req[i] && i < sizeof low - 1; i++) low[i] = (char)tolower((unsigned char)req[i]);
    low[i] = '\0';
    const char *p = strstr(low, "range: bytes=");
    return p ? strtoull(p + 13, NULL, 10) : 0;
}

static void handle(int c, uint8_t *buf, uint32_t chunk)
{
    struct timeval tv = { .tv_sec = 5, .tv_usec = 0 };
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    tv.tv_sec = 15;                                        // send ждёт не дольше 15 с: телефон ушёл - отпускаем соединение
    setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);

    char req[REQ_MAX];
    size_t got = 0;
    while (got < sizeof req - 1) {
        int k = recv(c, req + got, sizeof req - 1 - got, 0);
        if (k <= 0) return;
        got += (size_t)k;
        req[got] = '\0';
        if (strstr(req, "\r\n\r\n")) break;
    }
    req[got] = '\0';
    bool head = strncmp(req, "HEAD /sd.img", 12) == 0;
    if (!head && strncmp(req, "GET /sd.img", 11) != 0) { reply_status(c, "404 Not Found"); return; }
    if (!bsp_sdcard || bsp_sdcard->csd.sector_size != SECT) { reply_status(c, "503 Service Unavailable"); return; }
    const uint64_t total = (uint64_t)bsp_sdcard->csd.capacity * SECT;
    uint64_t pos = parse_range_start(req);
    if (pos >= total) { reply_status(c, "416 Range Not Satisfiable"); return; }

    char hdr[256];
    int hn;
    if (pos == 0)
        hn = snprintf(hdr, sizeof hdr, "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: %llu\r\nAccept-Ranges: bytes\r\nConnection: close\r\n\r\n",
                      (unsigned long long)total);
    else
        hn = snprintf(hdr, sizeof hdr, "HTTP/1.1 206 Partial Content\r\nContent-Type: application/octet-stream\r\nContent-Length: %llu\r\nContent-Range: bytes %llu-%llu/%llu\r\nAccept-Ranges: bytes\r\nConnection: close\r\n\r\n",
                      (unsigned long long)(total - pos), (unsigned long long)pos, (unsigned long long)(total - 1), (unsigned long long)total);
    if (!send_all(c, hdr, (size_t)hn) || head) return;

    ESP_LOGI(TAG, "sending image: %llu of %llu bytes from %llu", (unsigned long long)(total - pos), (unsigned long long)total, (unsigned long long)pos);
    uint32_t bad = 0;
    while (g_run && pos < total) {
        uint32_t first = (uint32_t)(pos / SECT);
        uint64_t left = (total - (uint64_t)first * SECT) / SECT;        // секторов до конца карты
        uint32_t n = left < chunk ? (uint32_t)left : chunk;
        read_sectors(buf, first, n, &bad);
        size_t skip = (size_t)(pos - (uint64_t)first * SECT);           // докачка может начаться посреди сектора
        size_t len = (size_t)n * SECT - skip;
        if (!send_all(c, buf + skip, len)) { ESP_LOGW(TAG, "client gone at %llu", (unsigned long long)pos); return; }
        pos += len;
    }
    ESP_LOGI(TAG, "done at %llu, unreadable sectors: %u", (unsigned long long)pos, (unsigned)bad);
}

static void serve_task(void *arg)
{
    int ls = (int)(intptr_t)arg;
    uint32_t chunk = CHUNK_SECT;
    uint8_t *buf = heap_caps_malloc(chunk * SECT, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);    // DMA-буфер: sdmmc читает прямо в него
    if (!buf) { chunk = 4; buf = heap_caps_malloc(chunk * SECT, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL); }
    if (!buf) ESP_LOGE(TAG, "no memory for read buffer");
    while (g_run && buf) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(ls, &rf);
        struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
        if (select(ls + 1, &rf, NULL, NULL, &tv) <= 0) continue;
        int c = accept(ls, NULL, NULL);
        if (c < 0) continue;
        handle(c, buf, chunk);
        close(c);
    }
    free(buf);
    close(ls);
    g_run = false;
    g_task = NULL;
    vTaskDelete(NULL);
}

bool plat_sd_image(bool on, char *url, size_t url_n, char *err, size_t err_n)
{
    if (!on) { g_run = false; return true; }                       // задача сама закроет сокет в течение секунды
    if (g_task && !g_run) { snprintf(err, err_n, "Wait a second"); return false; }
    if (!plat_sd_present() || !bsp_sdcard) { snprintf(err, err_n, "No SD card"); return false; }
    char ip[24];
    if (!plat_local_ip(ip, sizeof ip)) { snprintf(err, err_n, "No Wi-Fi connection"); return false; }
    snprintf(url, url_n, "http://%s:%d/sd.img", ip, SDIMG_PORT);
    if (g_task) return true;                                       // уже запущено

    int ls = socket(AF_INET, SOCK_STREAM, 0);
    if (ls < 0) { snprintf(err, err_n, "No socket"); return false; }
    int one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(SDIMG_PORT), .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (bind(ls, (struct sockaddr *)&a, sizeof a) != 0 || listen(ls, 1) != 0) { close(ls); snprintf(err, err_n, "Port %d busy", SDIMG_PORT); return false; }
    g_run = true;
    if (xTaskCreate(serve_task, "sdimage", 6144, (void *)(intptr_t)ls, 3, &g_task) != pdPASS) {
        g_run = false; g_task = NULL; close(ls);
        snprintf(err, err_n, "No memory");
        return false;
    }
    return true;
}
