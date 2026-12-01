#include "app_runtime.h"
#include "ai.h"
#include "fs.h"
#include "sys_ui.h"
#include "tables.h"
#include "ui_renderer.h"
#include "syscalls.h"
#include <strings.h>
#include "vars.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static app_run_t *g_run;
static lv_obj_t  *g_launcher;

app_run_t *app_runtime_current(void) { return g_run; }

// Освобождаем разобранный JSON с задержкой: старый экран ещё доигрывает анимацию
// и его кнопки хранят указатели внутрь этого JSON.
static void free_run_cb(lv_timer_t *t)
{
    app_run_t *r = lv_timer_get_user_data(t);
    cJSON_Delete(r->root);
    free(r);
}

static void load_initial_vars(const cJSON *root)
{
    const cJSON *vs = cJSON_GetObjectItemCaseSensitive(root, "vars");
    const cJSON *it;
    cJSON_ArrayForEach(it, vs) {
        char buf[VAR_VAL];
        if (cJSON_IsString(it))      snprintf(buf, sizeof buf, "%s", it->valuestring);
        else if (cJSON_IsNumber(it)) snprintf(buf, sizeof buf, "%.10g", it->valuedouble);
        else continue;
        vars_set(it->string, buf);
    }
}

void app_runtime_launch(const app_info_t *a, lv_obj_t *launcher)
{
    if (g_run) return;
    g_launcher = launcher;

    char path[160];
    snprintf(path, sizeof path, "%s/%s", a->dir, a->entry);
    char *txt = fs_read_file(path, APP_JSON_MAX);
    if (!txt) { sys_toast("Не удалось прочитать приложение (нет файла или >16 КБ)"); return; }
    cJSON *root = cJSON_ParseWithLength(txt, strlen(txt));
    free(txt);
    if (!root) { sys_toast("app.json: syntax error"); return; }

    cJSON *screens = cJSON_GetObjectItemCaseSensitive(root, "screens");
    const cJSON *start = cJSON_GetObjectItemCaseSensitive(root, "start");
    if (!cJSON_IsObject(screens) || !cJSON_IsString(start) || strlen(start->valuestring) >= sizeof(g_run->hist[0]) ||
        !cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(screens, start->valuestring))) {
        cJSON_Delete(root);
        sys_toast("app.json: bad start/screens");
        return;
    }

    app_run_t *r = calloc(1, sizeof *r);
    if (!r) { cJSON_Delete(root); return; }
    r->app = a;
    r->root = root;
    r->screens = screens;
    snprintf(r->hist[0], sizeof r->hist[0], "%s", start->valuestring);
    r->depth = 1;

    vars_clear();
    tables_clear();
    load_initial_vars(root);

    lv_obj_t *scr = ui_build_screen(r, r->hist[0]);
    ai_session_reset();   // новая сессия при запуске приложения
    g_run = r;
    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, false);   // лаунчер не удаляем
}

void app_nav_goto(app_run_t *r, const char *name)
{
    if (strlen(name) >= sizeof r->hist[0] ||
        !cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(r->screens, name))) {
        sys_toast("Неизвестный экран");
        return;
    }
    if (r->depth >= MAX_HIST) { sys_toast("Слишком много экранов"); return; }
    snprintf(r->hist[r->depth], sizeof r->hist[0], "%s", name);
    r->depth++;
    sys_keyboard_hide();
    lv_obj_t *scr = ui_build_screen(r, name);
    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 200, 0, true);
}

void app_nav_back(app_run_t *r)
{
    sys_keyboard_hide();
    if (r->depth > 1) {
        r->depth--;
        lv_obj_t *scr = ui_build_screen(r, r->hist[r->depth - 1]);
        lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_MOVE_RIGHT, 200, 0, true);
        return;
    }
    // первый экран: выходим в лаунчер, экран приложения удаляется
    ai_session_reset();   // очищаем контекст при выходе в лаунчер
    sys_confirm_close();
    sys_app_cleanup(r);   // звук приложения не должен играть после выхода
    g_run = NULL;
    lv_screen_load_anim(g_launcher, sys_exit_anim(), 200, 0, true);
    lv_timer_t *t = lv_timer_create(free_run_cb, 500, r);
    lv_timer_set_repeat_count(t, 1);
}

bool app_file_name_ok(const char *s, const char *ext)
{
    size_t n = s ? strlen(s) : 0;
    if (n < 5 || n > 40 || s[0] == '.') return false;
    for (size_t i = 0; i < n; i++) {
        char ch = s[i];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-' || ch == '.')) return false;
    }
    if (strstr(s, "..")) return false;
    const char *e = strrchr(s, '.');
    return e && ext && strcasecmp(e, ext) == 0;
}

void app_refresh_bindings(app_run_t *r)
{
    for (int i = 0; i < r->nbind; i++) {
        if (r->binds[i].kind == BIND_BAR) {
            lv_bar_set_value(r->binds[i].obj, (int32_t)strtod(vars_get(r->binds[i].tmpl), NULL), LV_ANIM_OFF);
            continue;
        }
        static char buf[VAR_EXP];   // не на стеке: ответ ИИ длинный
        vars_expand(r->binds[i].tmpl, buf, sizeof buf);
        if (r->binds[i].kind == BIND_MATH) ui_math_fill(r->binds[i].obj, buf);
        else lv_label_set_text(r->binds[i].obj, buf);
    }
}
