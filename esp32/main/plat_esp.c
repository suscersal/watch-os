// plat_esp.c - случайные числа на ESP32 (замена чтения /dev/urandom с ПК).
// Настоящая случайность аппаратный генератор даёт при включённом Wi-Fi/Bluetooth; соли PIN нужна
// только уникальность, поэтому этого достаточно.
#include "watch/plat.h"
#include "esp_random.h"

bool plat_random(void *buf, size_t n)
{
    esp_fill_random(buf, n);
    return true;
}

#include "esp_netif.h"
#include <stdio.h>

bool plat_local_ip(char *buf, size_t n)
{
    esp_netif_t *nif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t info;
    if (!nif || esp_netif_get_ip_info(nif, &info) != ESP_OK || info.ip.addr == 0) return false;
    snprintf(buf, n, IPSTR, IP2STR(&info.ip));
    return true;
}

// ---------- RTC PCF85063 (адрес 0x51) и питание AXP2101 (адрес 0x34) на общей шине I2C платы ----------
// Шину создаёт BSP (дисплей и тач уже на ней). ПРОВЕРЬТЕ на плате: имена bsp_i2c_init()/bsp_i2c_get_handle() взяты из
// стандартного esp-bsp; если в вашей версии BSP они называются иначе, поправьте только plat_esp_i2c_dev() ниже.
#include "bsp/esp-bsp.h"
#include "driver/i2c_master.h"
#include "plat_esp_i2c.h"
#include <string.h>
#include <time.h>

i2c_master_dev_handle_t plat_esp_i2c_dev(uint8_t addr, i2c_master_dev_handle_t *slot)
{
    if (*slot) return *slot;
    if (bsp_i2c_init() != ESP_OK) return NULL;                 // повторный вызов безвреден
    i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = 400000 };
    if (i2c_master_bus_add_device(bsp_i2c_get_handle(), &dc, slot) != ESP_OK) *slot = NULL;
    return *slot;
}

static i2c_master_dev_handle_t g_rtc, g_pmu;

i2c_master_dev_handle_t plat_esp_pmu(void) { return plat_esp_i2c_dev(0x34, &g_pmu); }   // AXP2101: одно устройство на всех (батарея, кнопка PWR)

static uint8_t bcd2bin(uint8_t v) { return (uint8_t)((v >> 4) * 10 + (v & 0x0F)); }
static uint8_t bin2bcd(uint8_t v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

// дней от 1970-01-01 до даты (алгоритм Говарда Хиннанта), чтобы не зависеть от timegm
static int64_t days_from_civil(int y, unsigned m, unsigned d)
{
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

bool plat_rtc_read(int64_t *epoch_utc)
{
    i2c_master_dev_handle_t d = plat_esp_i2c_dev(0x51, &g_rtc);
    if (!d) return false;
    uint8_t reg = 0x04, r[7];                                  // секунды, минуты, часы, день, день недели, месяц, год
    if (i2c_master_transmit_receive(d, &reg, 1, r, sizeof r, 100) != ESP_OK) return false;
    if (r[0] & 0x80) return false;                             // бит OS: генератор останавливался, время недостоверно
    int sec = bcd2bin(r[0] & 0x7F), min = bcd2bin(r[1] & 0x7F), hour = bcd2bin(r[2] & 0x3F);
    int day = bcd2bin(r[3] & 0x3F), mon = bcd2bin(r[5] & 0x1F), year = 2000 + bcd2bin(r[6]);
    if (sec > 59 || min > 59 || hour > 23 || day < 1 || day > 31 || mon < 1 || mon > 12) return false;
    *epoch_utc = days_from_civil(year, (unsigned)mon, (unsigned)day) * 86400 + hour * 3600 + min * 60 + sec;
    return true;
}

void plat_rtc_write(int64_t epoch_utc)
{
    i2c_master_dev_handle_t d = plat_esp_i2c_dev(0x51, &g_rtc);
    if (!d || epoch_utc < 946684800) return;
    time_t t = (time_t)epoch_utc;
    struct tm tm;
    gmtime_r(&t, &tm);
    if (tm.tm_year < 100 || tm.tm_year > 199) return;          // PCF85063 хранит годы 2000..2099
    uint8_t ctl;
    uint8_t reg0 = 0x00;
    if (i2c_master_transmit_receive(d, &reg0, 1, &ctl, 1, 100) == ESP_OK && (ctl & 0x22)) {   // STOP (бит 5) и 12-часовой формат (бит 1) - в рабочий режим
        uint8_t w[2] = { 0x00, (uint8_t)(ctl & ~0x22) };
        i2c_master_transmit(d, w, sizeof w, 100);
    }
    uint8_t w[8] = { 0x04, bin2bcd((uint8_t)tm.tm_sec), bin2bcd((uint8_t)tm.tm_min), bin2bcd((uint8_t)tm.tm_hour),
                     bin2bcd((uint8_t)tm.tm_mday), (uint8_t)tm.tm_wday, bin2bcd((uint8_t)(tm.tm_mon + 1)), bin2bcd((uint8_t)(tm.tm_year - 100)) };
    i2c_master_transmit(d, w, sizeof w, 100);                  // запись секунд со сброшенным битом OS снимает флаг недостоверности
}

bool plat_battery(int *pct, bool *charging)
{
    i2c_master_dev_handle_t d = plat_esp_i2c_dev(0x34, &g_pmu);
    if (!d) return false;
    uint8_t reg = 0x00, st1;                                   // STATUS1: бит 3 - батарея подключена
    if (i2c_master_transmit_receive(d, &reg, 1, &st1, 1, 50) != ESP_OK || !(st1 & 0x08)) return false;
    uint8_t rp = 0xA4, p, rs = 0x01, st2;                      // 0xA4 - процент заряда; STATUS2 бит 7..5 == 1 - идёт зарядка
    if (i2c_master_transmit_receive(d, &rp, 1, &p, 1, 50) != ESP_OK) return false;
    if (i2c_master_transmit_receive(d, &rs, 1, &st2, 1, 50) != ESP_OK) st2 = 0;
    *pct = p > 100 ? 100 : p;
    *charging = (st2 >> 5) == 1;
    return true;
}

// Аппаратное выключение: AXP2101, регистр 0x10 (COMMON_CONFIG), бит 0 - soft power off (XPowersLib: shutdown()).
// Включается обратно коротким нажатием PWR. При подключённом USB контроллер может сразу включиться снова: так и задумано.
void plat_sd_shutdown(void);
void plat_sd_resume(void);

void plat_power_off(void)
{
    plat_sd_shutdown();                 // размонтировать карту до отключения питания, иначе FAT остаётся «грязной»
    i2c_master_dev_handle_t d = plat_esp_i2c_dev(0x34, &g_pmu);
    uint8_t reg = 0x10, v;
    if (d && i2c_master_transmit_receive(d, &reg, 1, &v, 1, 50) == ESP_OK) {
        uint8_t w[2] = { 0x10, (uint8_t)(v | 0x01) };
        i2c_master_transmit(d, w, sizeof w, 50);
    }
    plat_sd_resume();                           // питание должно пропасть до возврата отсюда; если нет (например, USB), карту подключаем обратно
}

// Подробности для экрана «Батарея». Регистры AXP2101 (даташит, XPowersLib): 0x00 STATUS1 (бит 3 - батарея есть, бит 5 - VBUS есть),
// 0x01 STATUS2 (биты 7..5 == 1 - идёт зарядка, биты 2..0 == 4 - зарядка закончена), 0x30 - включение каналов АЦП (бит 0 - напряжение
// батареи, бит 4 - температура кристалла), 0x34/0x35 - напряжение батареи (14 бит, мВ), 0x3C/0x3D - температура кристалла (14 бит,
// T = 22 + (7274 - raw) / 20). ПРОВЕРЬТЕ на плате: числа вне разумных пределов отбрасываются (поле станет "неизвестно"), но формулу
// температуры и включение АЦП в этом окружении проверить было нечем.
bool plat_battery_info(plat_batt_info_t *o)
{
    i2c_master_dev_handle_t d = plat_esp_i2c_dev(0x34, &g_pmu);
    if (!d) return false;
    uint8_t reg = 0x00, st[2];
    if (i2c_master_transmit_receive(d, &reg, 1, st, 2, 50) != ESP_OK || !(st[0] & 0x08)) return false;
    uint8_t rp = 0xA4, p;
    if (i2c_master_transmit_receive(d, &rp, 1, &p, 1, 50) != ESP_OK) return false;

    static bool adc_on;
    if (!adc_on) {                                             // один раз включаем измерение напряжения батареи и температуры
        uint8_t r30 = 0x30, v;
        if (i2c_master_transmit_receive(d, &r30, 1, &v, 1, 50) == ESP_OK) {
            if ((v & 0x11) != 0x11) { uint8_t w[2] = { 0x30, (uint8_t)(v | 0x11) }; i2c_master_transmit(d, w, sizeof w, 50); }
            adc_on = true;
        }
    }

    o->pct = p > 100 ? 100 : p;
    o->vbus = (st[0] & 0x20) != 0;
    o->full = o->vbus && ((st[1] & 0x07) == 4 || o->pct >= 100);
    o->charging = ((st[1] >> 5) == 1) && !o->full;

    o->mv = PLAT_BATT_UNKNOWN;
    uint8_t rv = 0x34, b[2];
    if (i2c_master_transmit_receive(d, &rv, 1, b, 2, 50) == ESP_OK) {
        int mv = ((b[0] & 0x3F) << 8) | b[1];
        if (mv >= 2500 && mv <= 4700) o->mv = mv;
    }
    o->temp_c10 = PLAT_BATT_UNKNOWN;
    uint8_t rt = 0x3C;
    if (i2c_master_transmit_receive(d, &rt, 1, b, 2, 50) == ESP_OK) {
        int raw = ((b[0] & 0x3F) << 8) | b[1];
        int t10 = 220 + (7274 - raw) / 2;
        if (t10 >= -200 && t10 <= 1200) o->temp_c10 = t10;
    }
    return true;
}

// ---------- microSD (слот SDMMC, 1 линия данных; монтирует BSP) ----------
// Контакта обнаружения карты у платы нет, поэтому фоновая задача раз в SD_POLL_MS пробует смонтировать карту,
// а пока она смонтирована - проверяет, что она отвечает (sdmmc_get_status). Нечитаемую карту не форматируем.
// Первый вызов plat_sd_present()/plat_sd_root() запускает задачу; до первого монтирования карты "нет".
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"
#include "esp_vfs_fat.h"

#define SD_POLL_MS 4000

static volatile bool g_sd_ok;
static volatile bool g_sd_busy;      // идёт форматирование: задача наблюдения не трогает карту
static volatile int  g_fmt_state;    // 0 - не запускали, 1 - идёт, 2 - готово, 3 - ошибка
static TaskHandle_t  g_sd_task;
static char          g_mount_err[40];   // последняя ошибка монтирования (показывается в Файлах, пока карты нет)

static void sd_task(void *arg)
{
    (void)arg;
    int fails = 0;
    for (;;) {
        if (g_sd_busy) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
        if (!g_sd_ok) {
            esp_err_t mr = bsp_sdcard_mount();
            if (mr == ESP_OK) { g_sd_ok = true; fails = 0; g_mount_err[0] = '\0'; }
            else snprintf(g_mount_err, sizeof g_mount_err, "%s", esp_err_to_name(mr));
        } else if (!bsp_sdcard || sdmmc_get_status(bsp_sdcard) != ESP_OK) {
            // Один сбой CMD13 (например, пока другая задача читает/пишет по одной линии данных) - не повод
            // размонтировать: размонтирование посреди записи портит FAT (папки с именами "?", пропавшие фото).
            // Размонтируем только после нескольких сбоев подряд.
            if (++fails >= 3) {
                snprintf(g_mount_err, sizeof g_mount_err, "карта перестала отвечать");
                bsp_sdcard_unmount();                          // карту вынули: освобождаем ресурсы, чтобы вставка подхватилась
                g_sd_ok = false;
                fails = 0;
            }
        } else {
            fails = 0;
        }
        vTaskDelay(pdMS_TO_TICKS(fails ? 1000 : SD_POLL_MS));
    }
}

bool plat_sd_present(void)
{
    if (!g_sd_task) xTaskCreate(sd_task, "sd_watch", 6144, NULL, 3, &g_sd_task);   // первый вызов - из интерфейса
    return g_sd_ok;
}

const char *plat_sd_root(void) { return plat_sd_present() ? BSP_SD_MOUNT_POINT : NULL; }

static char g_fmt_err[40];

static void sd_format_task(void *arg)
{
    (void)arg;
    esp_err_t r = ESP_OK;
    if (!g_sd_ok || !bsp_sdcard) {
        // Карта не смонтирована (например, файловая система повреждена): монтируем с форматированием при неудаче.
        if (bsp_sdcard) bsp_sdcard_unmount();
        bsp_sdcard_force_format = true;
        r = bsp_sdcard_mount();
        bsp_sdcard_force_format = false;
        if (r == ESP_OK) g_sd_ok = true;
    }
    if (r == ESP_OK) r = esp_vfs_fat_sdcard_format(BSP_SD_MOUNT_POINT, bsp_sdcard);   // FAT32, карта остаётся смонтированной
    snprintf(g_fmt_err, sizeof g_fmt_err, "%s", r == ESP_OK ? "" : esp_err_to_name(r));
    g_fmt_state = (r == ESP_OK) ? 2 : 3;
    if (r != ESP_OK) { if (g_sd_ok && bsp_sdcard) bsp_sdcard_unmount(); g_sd_ok = false; }   // не вышло: пусть задача смонтирует заново
    g_sd_busy = false;
    vTaskDelete(NULL);
}

// Чистое отключение карты перед выключением питания или перезагрузкой: задача наблюдения её больше не трогает.
void plat_sd_shutdown(void)
{
    g_sd_busy = true;
    if (g_sd_ok && bsp_sdcard) bsp_sdcard_unmount();
    g_sd_ok = false;
    vTaskDelay(pdMS_TO_TICKS(50));
}

void plat_sd_resume(void)    // выключение не состоялось: через полсекунды задача наблюдения смонтирует карту снова
{
    vTaskDelay(pdMS_TO_TICKS(500));
    g_sd_busy = false;
}

bool plat_sd_format_start(void)
{
    plat_sd_present();                      // запускает задачу наблюдения, если ещё не запущена
    if (g_sd_busy) return false;
    g_sd_busy = true;
    g_fmt_state = 1;
    g_fmt_err[0] = '\0';
    if (xTaskCreate(sd_format_task, "sd_fmt", 6144, NULL, 3, NULL) != pdPASS) {
        g_sd_busy = false; g_fmt_state = 3;
        snprintf(g_fmt_err, sizeof g_fmt_err, "нет памяти для задачи");
        return false;
    }
    return true;
}

const char *plat_sd_format_error(void) { return g_fmt_err; }
const char *plat_sd_mount_error(void) { return g_mount_err; }

int plat_sd_format_state(void) { return g_fmt_state; }

// ---------- сведения о системе («О часах») ----------
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_littlefs.h"
#include "esp_vfs_fat.h"
#include "esp_ota_ops.h"

void plat_sysinfo(plat_sysinfo_t *o)
{
    memset(o, 0, sizeof *o);
    o->platform = "ESP32-S3";
    esp_app_desc_t d;
    if (esp_ota_get_partition_description(esp_ota_get_running_partition(), &d) == ESP_OK) {
        snprintf(o->version, sizeof o->version, "%.31s", d.version);
        snprintf(o->built, sizeof o->built, "%.12s %.8s", d.date, d.time);
    }
    o->heap_free    = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    o->heap_total   = heap_caps_get_total_size(MALLOC_CAP_INTERNAL);
    o->psram_free   = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    o->psram_total  = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    size_t total = 0, used = 0;
    if (esp_littlefs_info("storage", &total, &used) == ESP_OK) {
        o->store_total = total;
        o->store_free  = total > used ? total - used : 0;
    }
}

void plat_heap_stats(plat_heap_t *o)
{
    o->int_free    = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    o->int_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    o->int_min     = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    o->psram_free  = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    o->uptime_s    = (uint32_t)(esp_timer_get_time() / 1000000);
}

// Свободное место: путь под точкой монтирования карты - FAT на microSD, всё остальное - раздел LittleFS "storage".
long long plat_free_bytes(const char *path)
{
    size_t sl = strlen(BSP_SD_MOUNT_POINT);
    if (path && strncmp(path, BSP_SD_MOUNT_POINT, sl) == 0 && (path[sl] == '/' || path[sl] == '\0')) {
        uint64_t total = 0, fr = 0;
        if (!g_sd_ok || esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &total, &fr) != ESP_OK) return -1;
        return (long long)fr;
    }
    size_t total = 0, used = 0;
    if (esp_littlefs_info("storage", &total, &used) != ESP_OK) return -1;
    return total > used ? (long long)(total - used) : 0;
}
