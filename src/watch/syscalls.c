#include "syscalls.h"
#include "ai.h"
#include "plat.h"
#include "power.h"
#include "audio.h"
#include "ui_renderer.h"
#include "voice_ui.h"
#include "storage.h"
#include "sys_ui.h"
#include "tables.h"
#include "vars.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void (*sys_fn)(app_run_t *r, const cJSON *a);
typedef struct { const char *name; uint32_t perm; bool ends; sys_fn fn; } sys_entry_t;

static const char *jstr(const cJSON *o, const char *k)
{
    const cJSON *i = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(i) ? i->valuestring : NULL;
}

// Аргумент как текст: строка (с подстановкой @vars), число или bool.
static void arg_text(const cJSON *a, const char *key, char *out, size_t n)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(a, key);
    out[0] = '\0';
    if (cJSON_IsString(v))      vars_expand(v->valuestring, out, n);
    else if (cJSON_IsNumber(v)) snprintf(out, n, "%.10g", v->valuedouble);
    else if (cJSON_IsBool(v))   snprintf(out, n, "%s", cJSON_IsTrue(v) ? "1" : "0");
}

static void sc_set(app_run_t *r, const cJSON *a)
{
    LV_UNUSED(r);
    const char *var = jstr(a, "var");
    if (!vars_valid_name(var)) { sys_toast("set: неверное имя переменной"); return; }
    char val[VAR_VAL];
    arg_text(a, "value", val, sizeof val);
    vars_set(var, val);
}

static void sc_add(app_run_t *r, const cJSON *a)
{
    LV_UNUSED(r);
    const char *var = jstr(a, "var");
    if (!vars_valid_name(var)) { sys_toast("add: неверное имя переменной"); return; }
    char val[VAR_VAL], res[VAR_VAL];
    arg_text(a, "value", val, sizeof val);
    double sum = strtod(vars_get(var), NULL) + (val[0] ? strtod(val, NULL) : 1.0);
    snprintf(res, sizeof res, "%.10g", sum);
    vars_set(var, res);
}

static void sc_goto(app_run_t *r, const cJSON *a)
{
    const char *s = jstr(a, "screen");
    if (!s) { sys_toast("goto: нет экрана"); return; }
    app_nav_goto(r, s);
}

static void sc_back(app_run_t *r, const cJSON *a) { LV_UNUSED(a); app_nav_back(r); }

static void sc_toast(app_run_t *r, const cJSON *a)
{
    LV_UNUSED(r);
    char t[VAR_VAL];
    arg_text(a, "text", t, sizeof t);
    sys_toast(t);
}

// Вопрос ИИ через телефон (приложение Watch AI, docs/ai-bridge.md). Вызов блокирующий; ответ обрезается до VAR_VAL.
static void sc_ai_ask(app_run_t *r, const cJSON *a)
{
    LV_UNUSED(r);
    char q[VAR_VAL - 16], res[VAR_VAL], err[96];
    arg_text(a, "q", q, sizeof q);
    sys_toast("Спрашиваю ИИ...");
    lv_refr_now(NULL);                      // запрос блокирующий: сначала рисуем статус
    if (!ai_ask(q, res, sizeof res, err, sizeof err)) {
        snprintf(res, sizeof res, "Ошибка: %s", err);
        sys_toast(err);
    }
    const char *out = jstr(a, "out");
    vars_set(vars_valid_name(out) ? out : "result", res);
}

// Перевод через телефон (Watch AI, офлайн-модель ML Kit, без ИИ-провайдера). q - текст, to - язык, out - переменная с результатом.
static void sc_ai_translate(app_run_t *r, const cJSON *a)
{
    LV_UNUSED(r);
    char q[VAR_VAL - 16], to[48], res[VAR_VAL], err[96];
    arg_text(a, "q", q, sizeof q);
    arg_text(a, "to", to, sizeof to);
    sys_toast("Перевожу...");
    lv_refr_now(NULL);                      // запрос блокирующий: сначала рисуем статус
    if (!ai_translate(q, to, res, sizeof res, err, sizeof err)) {
        snprintf(res, sizeof res, "Ошибка: %s", err);
        sys_toast(err);
    }
    const char *out = jstr(a, "out");
    vars_set(vars_valid_name(out) ? out : "result", res);
}

// Образ microSD для восстановления файлов (plat_sd_image): action "start" (по умолчанию) или "stop"; в out - адрес для скачивания.
static void sc_sd_image(app_run_t *r, const cJSON *a)
{
    LV_UNUSED(r);
    const char *act = jstr(a, "action");
    bool on = !(act && strcmp(act, "stop") == 0);
    char url[VAR_VAL], err[96] = "";
    url[0] = '\0';
    bool ok = plat_sd_image(on, url, sizeof url, err, sizeof err);
    power_keep_awake(on && ok);             // пока идёт передача, экран не гасим и часы не выключаем по бездействию
    if (!ok) { snprintf(url, sizeof url, "Ошибка: %s", err); sys_toast(err); }
    else if (!on) snprintf(url, sizeof url, "Остановлено");
    const char *out = jstr(a, "out");
    vars_set(vars_valid_name(out) ? out : "result", url);
}

// Голос: окно записи -> расшифровка на телефоне (POST /stt) -> текст в переменную out (по умолчанию q) -> on_done.
// Само ai.listen ничего не спрашивает у ИИ: если нужен ответ, добавьте в on_done вызов ai.ask.
static struct { app_run_t *r; const cJSON *done; char out[VAR_NAME]; } pend_listen;

static void listen_done(bool ok, const char *text, void *ud)
{
    LV_UNUSED(ud);
    app_run_t *r = pend_listen.r;
    pend_listen.r = NULL;
    if (!r || r != app_runtime_current()) return;       // приложение закрыли, пока шла запись
    if (!ok) {
        if (text && text[0]) sys_toast(text);           // отмена - текст пустой, тост не нужен
        return;
    }
    vars_set(pend_listen.out, text);
    if (cJSON_IsArray(pend_listen.done)) sys_run_actions(r, pend_listen.done);
    else app_refresh_bindings(r);
}

static void sc_ai_listen(app_run_t *r, const cJSON *a)
{
    const char *out = jstr(a, "out");
    pend_listen.r = r;
    pend_listen.done = cJSON_GetObjectItemCaseSensitive(a, "on_done");
    snprintf(pend_listen.out, sizeof pend_listen.out, "%s", vars_valid_name(out) ? out : "q");
    voice_listen(listen_done, NULL);
}

// Таблица от ИИ (phone: режим "table", docs/ai-bridge.md). Вызов блокирующий. Таблица кладётся под именем out;
// при ошибке в ней одна строка с текстом ошибки, чтобы экран с виджетом table не был пустым.
static void sc_ai_ask_table(app_run_t *r, const cJSON *a)
{
    LV_UNUSED(r);
    char q[VAR_VAL - 16], err[96];
    arg_text(a, "q", q, sizeof q);
    const char *out = jstr(a, "out");
    const char *name = vars_valid_name(out) ? out : "result";
    sys_toast("Спрашиваю ИИ...");
    lv_refr_now(NULL);
    if (!ai_ask_table(q, name, err, sizeof err)) {
        const char *cells[] = { "Ошибка", err };
        tables_set_cells(name, 1, 2, cells);
        sys_toast(err);
    }
}

// Постоянное хранилище приложения. Ключи и значения - текст; доступ только к своим данным.
static void sc_store_get(app_run_t *r, const cJSON *a)
{
    const char *key = jstr(a, "key");
    if (!vars_valid_name(key)) { sys_toast("store: неверный ключ"); return; }
    const char *out = jstr(a, "out");
    char val[VAR_VAL], def[VAR_VAL];
    arg_text(a, "default", def, sizeof def);
    if (!storage_get(r->app->id, key, val, sizeof val)) snprintf(val, sizeof val, "%s", def);
    vars_set(vars_valid_name(out) ? out : key, val);
}

static void sc_store_set(app_run_t *r, const cJSON *a)
{
    const char *key = jstr(a, "key");
    if (!vars_valid_name(key)) { sys_toast("store: неверный ключ"); return; }
    char val[VAR_VAL];
    arg_text(a, "value", val, sizeof val);
    if (!storage_set(r->app->id, key, val)) sys_toast("Не удалось сохранить");
}

static void sc_store_remove(app_run_t *r, const cJSON *a)
{
    const char *key = jstr(a, "key");
    if (!vars_valid_name(key)) { sys_toast("store: неверный ключ"); return; }
    storage_remove(r->app->id, key);
}

// ---- звук: только WAV из папки самого приложения; управлять можно только тем, что запустило это же приложение ----
#define LOOP_POLL_MS 300

static void loop_cb(lv_timer_t *t)
{
    app_run_t *r = lv_timer_get_user_data(t);
    if (r->loop_path[0] && audio_finished()) audio_play(r->loop_path, 0);   // по кругу
}

static void loop_stop(app_run_t *r)
{
    if (r->loop_timer) { lv_timer_delete(r->loop_timer); r->loop_timer = NULL; }
    r->loop_path[0] = '\0';
}

static void sc_audio_play(app_run_t *r, const cJSON *a)
{
    const char *f = jstr(a, "file");
    if (!app_file_name_ok(f, ".wav")) { sys_toast("audio.play: нужен файл .wav из папки приложения"); return; }
    char path[sizeof r->loop_path];
    snprintf(path, sizeof path, "%s/%s", r->app->dir, f);   // только своя папка: имя проверено, слэшей и ".." в нём нет
    loop_stop(r);
    if (!audio_play(path, 0)) { sys_toast("Не удалось проиграть файл"); return; }
    r->audio_started = true;
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(a, "loop"))) {
        snprintf(r->loop_path, sizeof r->loop_path, "%s", path);
        r->loop_timer = lv_timer_create(loop_cb, LOOP_POLL_MS, r);
    }
}

static void sc_audio_stop(app_run_t *r, const cJSON *a)
{
    LV_UNUSED(a);
    if (!r->audio_started) return;
    loop_stop(r);
    audio_stop();
    r->audio_started = false;
}

static void sc_audio_pause(app_run_t *r, const cJSON *a)  { LV_UNUSED(a); if (r->audio_started) audio_pause(); }
static void sc_audio_resume(app_run_t *r, const cJSON *a) { LV_UNUSED(a); if (r->audio_started) audio_resume(); }
static void sc_audio_toggle(app_run_t *r, const cJSON *a)
{
    LV_UNUSED(a);
    if (!r->audio_started) return;
    if (audio_is_playing()) audio_pause(); else audio_resume();
}

void sys_app_cleanup(app_run_t *r)
{
    loop_stop(r);
    if (r->audio_started) { audio_stop(); r->audio_started = false; }
}

static void sc_anim_pause(app_run_t *r, const cJSON *a)  { LV_UNUSED(a); ui_anim_control(r, 1); }
static void sc_anim_resume(app_run_t *r, const cJSON *a) { LV_UNUSED(a); ui_anim_control(r, 0); }
static void sc_anim_toggle(app_run_t *r, const cJSON *a) { LV_UNUSED(a); ui_anim_control(r, 2); }

// Подтверждение: показывает системное окно; при OK выполняет on_yes.
static struct { app_run_t *r; const cJSON *yes; } pend_confirm;

static void confirm_done(bool ok, void *ud)
{
    LV_UNUSED(ud);
    if (ok && pend_confirm.r && pend_confirm.r == app_runtime_current())
        sys_run_actions(pend_confirm.r, pend_confirm.yes);
    pend_confirm.r = NULL;
}

static void sc_confirm(app_run_t *r, const cJSON *a)
{
    char t[VAR_VAL];
    arg_text(a, "text", t, sizeof t);
    const cJSON *yes = cJSON_GetObjectItemCaseSensitive(a, "on_yes");
    if (!cJSON_IsArray(yes)) { sys_toast("confirm: нет on_yes"); return; }
    pend_confirm.r = r;
    pend_confirm.yes = yes;
    sys_confirm(jstr(a, "title") ? jstr(a, "title") : "Подтвердите", t, confirm_done, NULL);
}

static const sys_entry_t table[] = {
    {"confirm", 0,       true,  sc_confirm},
    {"set",    0,        false, sc_set},
    {"add",    0,        false, sc_add},
    {"toast",  0,        false, sc_toast},
    {"goto",   0,        true,  sc_goto},
    {"back",   0,        true,  sc_back},
    {"ai.ask",       PERM_NET,     false, sc_ai_ask},
    {"ai.ask_table", PERM_NET,     false, sc_ai_ask_table},
    {"ai.translate", PERM_NET,     false, sc_ai_translate},
    {"ai.listen",    PERM_NET | PERM_MIC, false, sc_ai_listen},
    {"sd.image",     PERM_SDRAW,   false, sc_sd_image},
    {"store.get",    PERM_STORAGE, false, sc_store_get},
    {"store.set",    PERM_STORAGE, false, sc_store_set},
    {"store.remove", PERM_STORAGE, false, sc_store_remove},
    {"audio.play",   PERM_AUDIO,   false, sc_audio_play},
    {"audio.stop",   PERM_AUDIO,   false, sc_audio_stop},
    {"audio.pause",  PERM_AUDIO,   false, sc_audio_pause},
    {"audio.resume", PERM_AUDIO,   false, sc_audio_resume},
    {"audio.toggle", PERM_AUDIO,   false, sc_audio_toggle},
    {"anim.pause",   0,            false, sc_anim_pause},
    {"anim.resume",  0,            false, sc_anim_resume},
    {"anim.toggle",  0,            false, sc_anim_toggle},
};

void sys_run_actions(app_run_t *r, const cJSON *actions)
{
    if (!cJSON_IsArray(actions)) return;
    int steps = 0;
    const cJSON *a;
    cJSON_ArrayForEach(a, actions) {
        if (++steps > MAX_ACTIONS) break;
        const char *name = jstr(a, "do");
        const sys_entry_t *e = NULL;
        for (size_t i = 0; name && i < sizeof(table) / sizeof(table[0]); i++)
            if (strcmp(table[i].name, name) == 0) { e = &table[i]; break; }

        if (!e) { sys_toast("Неизвестный вызов"); break; }
        if (e->perm & ~r->app->perms) {
            char msg[64];
            snprintf(msg, sizeof msg, "Нет разрешения: %s", e->name);
            sys_toast(msg);
            break;
        }
        e->fn(r, a);
        if (e->ends) return;   // после перехода остальные действия не выполняются
    }
    app_refresh_bindings(r);
}
