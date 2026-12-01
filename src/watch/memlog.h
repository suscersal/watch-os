// memlog.h - журнал нехватки оперативной памяти: data/memlog.txt (текст, до 8 КБ, старые строки отбрасываются).
// Пишется при отказе выделения памяти, при падении свободной внутренней RAM ниже порога и при старте.
// Журнал можно выгрузить с телефона (кадр LOG_GET в sync_proto.h, кнопка в Android-приложении), окно с предупреждением
// показывает memlog_ui.c. Отказ выделения приходит из любого потока: memlog_alloc_failed() ничего не выделяет и не пишет в файл,
// запись делает memlog_poll() из потока интерфейса.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MEMLOG_MAX_BYTES   8192
#define MEMLOG_LOW_BYTES   (20u * 1024)    // ниже этого свободной внутренней RAM строка LOW попадает в журнал

typedef struct {
    unsigned count;                        // отказов с прошлого опроса
    size_t   first_size, last_size;        // сколько байт просили (первый и последний отказ)
    unsigned first_caps, last_caps;
    char     first_fn[40], last_fn[40];    // где просили (имя функции из ESP-IDF)
    bool     hard;                          // был отказ без запасного пути (не «попробуем ещё в PSRAM»): стоит показать окно
    size_t   int_free, int_largest;        // внутренняя RAM на момент записи
    char     app[32];                      // приложение, открытое последним
} memlog_fail_t;

void memlog_init(const char *data_root);                       // где лежит memlog.txt; пишет строку «boot»
void memlog_note(const char *what);                            // произвольная строка с временем и памятью
void memlog_app_open(const char *app_id);                      // запомнить открытое приложение и память до него (в файл не пишет)
void memlog_alloc_failed(size_t size, uint32_t caps, const char *fn, bool soft);   // из любого потока, без выделений
bool memlog_poll(memlog_fail_t *out);                          // поток интерфейса; true - были новые отказы (записаны, out заполнен)
char *memlog_read(size_t *len);                                // содержимое журнала в malloc-буфере (NULL, если пуст)
void memlog_clear(void);
