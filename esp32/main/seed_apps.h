// seed_apps.h - встроенные приложения: докладывает apps/<id>/*.json из прошивки в /flash/apps
#pragma once

typedef struct { const char *path; const unsigned char *data; unsigned len; } seed_file_t;
extern const seed_file_t seed_files[];   // создаёт CMake (seed_apps.cmake), список кончается {0, 0, 0}

// Обновление по воздуху меняет только программу, а apps/ лежит в разделе storage. Поэтому при старте каждый встроенный файл
// сверяется с копией на LittleFS: нет или отличается - записывается заново (PIN, будильники, настройки и чужие файлы не трогаются).
// Возвращает число записанных файлов.
int seed_apps(const char *apps_root);
