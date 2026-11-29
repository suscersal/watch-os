// voice_ui.h - голосовой ввод: окно записи поверх всего, потом расшифровка на телефоне (ai_transcribe, POST /stt).
#pragma once
#include <stdbool.h>
#include "lvgl_inc.h"

// ok=true: text - расшифровка. ok=false: text - причина ошибки, либо пустая строка, если пользователь нажал «Отмена».
typedef void (*voice_cb)(bool ok, const char *text, void *ud);

void voice_init(const char *root);              // временный файл записи: <root>/voice.wav (удаляется после расшифровки)
void voice_listen(voice_cb cb, void *ud);       // открыть окно записи; запись сама остановится через AI_STT_MAX_MS
void voice_cancel(void);                        // закрыть окно без вызова cb
