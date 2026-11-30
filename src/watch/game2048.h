// game2048.h - логика игры 2048 без LVGL (чтобы проверять тестом и не тянуть интерфейс).
// Поле 4x4, клетка хранит степень двойки: 0 - пусто, 1 - плитка 2, 2 - плитка 4, ... 11 - плитка 2048.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define G2048_N     4
#define G2048_CELLS 16

enum { G2048_LEFT, G2048_RIGHT, G2048_UP, G2048_DOWN };

typedef struct {
    uint8_t  t[G2048_CELLS];   // t[row * 4 + col]
    uint32_t score;
    uint32_t rng;              // состояние xorshift32 (случайные числа без обращения к системному генератору)
} g2048_t;

void g2048_new(g2048_t *g, uint32_t seed);          // чистое поле и две плитки
// Сдвиг. Возвращает true, если что-то сдвинулось или слилось (тогда добавлена новая плитка).
// gain - очки за этот ход (может быть NULL).
bool g2048_move(g2048_t *g, int dir, uint32_t *gain);
bool g2048_can_move(const g2048_t *g);              // false - игра окончена
int  g2048_max_exp(const g2048_t *g);               // наибольшая степень на поле

// Сохранение: поле строкой из 16 шестнадцатеричных цифр. Возвращает false при мусоре (тогда g не менялся).
void g2048_save_board(const g2048_t *g, char out[G2048_CELLS + 1]);
bool g2048_load_board(g2048_t *g, const char *s, uint32_t score, uint32_t seed);
