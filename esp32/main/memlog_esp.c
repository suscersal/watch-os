// memlog_esp.c - отказы выделения памяти из ESP-IDF попадают в журнал (watch/memlog.c).
// Обратный вызов может прийти из любой задачи и с занятой кучей, поэтому он только запоминает отказ в ОЗУ:
// ничего не выделяет и не пишет в файл. Запись в файл и окно делает таймер интерфейса (watch/memlog_ui.c).
#include "memlog_esp.h"
#include "esp_heap_caps.h"
#include "esp_debug_helpers.h"
#include "watch/memlog.h"

static void failed_cb(size_t size, uint32_t caps, const char *function_name)
{
    // Отладка: кто именно просит память. Стек вызовов уходит в консоль (idf.py monitor сам расшифровывает адреса);
    // esp_backtrace_print ничего не выделяет. Первые 8 отказов, чтобы не засыпать консоль.
    static unsigned s_bt;
    if (s_bt < 8) { s_bt++; esp_backtrace_print(12); }
    // Просьба с явным MALLOC_CAP_SPIRAM почти всегда имеет запасной путь (например, audio_esp.c пробует PSRAM, потом любую память),
    // поэтому такой отказ только пишется в журнал, а окно не вызывает. Остальные отказы - настоящая нехватка.
    memlog_alloc_failed(size, caps, function_name, (caps & MALLOC_CAP_SPIRAM) != 0);
}

void memlog_esp_start(void) { heap_caps_register_failed_alloc_callback(failed_cb); }
