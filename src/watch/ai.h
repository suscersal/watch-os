// ai.h - запрос к ИИ через телефон (docs/ai-bridge.md). Ключ OpenRouter хранится только в приложении Watch AI на телефоне.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AI_PORT 8787

// Отправляет вопрос приложению на телефоне и кладёт ответ в out (обрезается по границе символа UTF-8, переводы строк
// сохраняются). Блокирующий вызов, ждёт до ~60 с. При ошибке возвращает false и пишет причину в err.
bool ai_ask(const char *question, char *out, size_t outn, char *err, size_t errn);

// Перевод текста на телефоне без ИИ-провайдера: POST /translate {"q":..., "to":...}, офлайн-модель Google ML Kit в Watch AI.
// to - название языка по-русски ("английский") или код ("en"); исходный язык телефон определяет сам. Блокирующий вызов.
bool ai_translate(const char *text, const char *to, char *out, size_t outn, char *err, size_t errn);

// Сбрасывает историю диалога в приложении Watch AI на телефоне (только из памяти).
void ai_session_reset(void);

// Вопрос про фото: jpeg (JPEG из хранилища Gallery, до 256 КБ) уходит телефону base64-строкой в поле "img".
// Модель на телефоне должна уметь картинки (по умолчанию openai/gpt-4o-mini умеет). Ответ - простой текст.
bool ai_ask_image(const char *question, const uint8_t *jpeg, size_t n, char *out, size_t outn, char *err, size_t errn);

// Голос -> текст: WAV (16 кГц, 16 бит, моно, как пишет audio_rec_*) уходит телефону на POST /stt, ответ - расшифровка.
// Ограничение по длине записи: AI_STT_MAX_MS. Блокирующий вызов, ждёт до ~60 с.
#define AI_STT_MAX_MS 20000
bool ai_transcribe(const char *wav_path, char *out, size_t outn, char *err, size_t errn);

// Таблица от ИИ: телефон отвечает JSON {"rows": [[...], ...]} (первая строка - заголовок), ядро кладёт её в таблицу
// с именем name (tables.h). Показывается виджетом "table" с "src": "<name>".
bool ai_ask_table(const char *question, const char *name, char *err, size_t errn);

// Произвольный POST с JSON-телом на Watch AI (веб-браузер: /search и /page, см. web.c). Ответ 200 -> malloc-текст (освобождать free),
// иначе NULL и причина в err. Блокирующий вызов.
char *ai_phone_post(const char *path, const char *body, size_t max_answer, int timeout_s, char *err, size_t errn);
