// update_note.h - сообщение после перезагрузки, вызванной обновлением прошивки: «Обновлено до …» или «Откат на …».
// Перед перезагрузкой update_note_mark() записывает, с какой версии уходим и какая должна загрузиться; при следующем запуске
// update_note_check() сравнивает это с запущенной версией, показывает тост и стирает запись.
// Откат (новая прошивка не стартовала, загрузчик вернул прежнюю) виден как «запущена старая версия».
#pragma once
#include <stdbool.h>
#include <stddef.h>

void update_note_init(const char *data_root);   // где лежит update_note.json (как power_init)
void update_note_mark(void);                    // вызвать после успешного ota_end(), до перезагрузки
void update_note_check(void);                   // вызвать после создания интерфейса: тост покажется через пару секунд

// Текст сообщения по версиям: from - до обновления, to - ожидаемая ("" - неизвестна), now - запущенная. Для тестов.
void update_note_text(const char *from, const char *to, const char *now, char *out, size_t n, bool *ok);
