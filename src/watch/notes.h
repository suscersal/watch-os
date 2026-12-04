// notes.h - заметки с телефона: текст до 64 КБ, файлы data/notes/<ts hex8>_<id hex8>.txt. Первая строка файла - заголовок.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NOTES_MAX       100
#define NOTE_MAX_BYTES  (64u * 1024)
#define NOTE_TITLE_MAX  64

typedef struct { uint32_t id, ts; char title[NOTE_TITLE_MAX + 1]; } note_info_t;

void  notes_init(const char *dir);
int   notes_list(note_info_t *out, int max);          // новые первыми; возвращает число
bool  notes_has(uint32_t id);
int   notes_count(void);
bool  notes_delete(uint32_t id);
char *notes_read(uint32_t id, size_t *len);            // весь файл (malloc, с нулём в конце), освобождать free()
// Приём: данные дописываются во временный файл, notes_commit переименовывает его в заметку.
void  notes_tmp_path(char *out, size_t n);
bool  notes_commit(uint32_t id, uint32_t ts);
