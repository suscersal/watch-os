// game2048_test.c - проверка логики 2048 (без LVGL), с AddressSanitizer/UBSan.
#include "watch/game2048.h"
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static int count_tiles(const g2048_t *g) { int n = 0; for (int i = 0; i < 16; i++) n += g->t[i] != 0; return n; }

static void set(g2048_t *g, const uint8_t b[16]) { memset(g, 0, sizeof *g); memcpy(g->t, b, 16); g->rng = 12345; }

int main(void)
{
    g2048_t g;

    g2048_new(&g, 1);
    CHECK(count_tiles(&g) == 2 && g.score == 0);

    // [2 2 2 2] -> влево [4 4 _ _], очки 8; плюс одна новая плитка
    uint8_t a[16] = {1,1,1,1, 0,0,0,0, 0,0,0,0, 0,0,0,0};
    set(&g, a);
    uint32_t gain = 0;
    CHECK(g2048_move(&g, G2048_LEFT, &gain));
    CHECK(g.t[0] == 2 && g.t[1] == 2 && gain == 8 && g.score == 8);
    CHECK(count_tiles(&g) == 3);

    // [2 2 4 _] -> влево [4 4 _ _], а не [8 _ _ _] (двойное слияние запрещено)
    uint8_t b[16] = {1,1,2,0, 0,0,0,0, 0,0,0,0, 0,0,0,0};
    set(&g, b);
    g2048_move(&g, G2048_LEFT, &gain);
    CHECK(g.t[0] == 2 && g.t[1] == 2 && gain == 4);

    // вправо: [2 _ 2 4] -> [_ _ 4 4]
    uint8_t c[16] = {1,0,1,2, 0,0,0,0, 0,0,0,0, 0,0,0,0};
    set(&g, c);
    g2048_move(&g, G2048_RIGHT, &gain);
    CHECK(g.t[2] == 2 && g.t[3] == 2 && gain == 4);

    // вверх и вниз по столбцу 0: [2,2,4,4] -> вверх [4,8,_,_]
    uint8_t d[16] = {1,0,0,0, 1,0,0,0, 2,0,0,0, 2,0,0,0};
    set(&g, d);
    g2048_move(&g, G2048_UP, &gain);
    CHECK(g.t[0] == 2 && g.t[4] == 3 && gain == 12);
    set(&g, d);
    g2048_move(&g, G2048_DOWN, &gain);
    CHECK(g.t[12] == 3 && g.t[8] == 2 && gain == 12);

    // ход, который ничего не меняет, не добавляет плитку и очков
    uint8_t e[16] = {1,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0};
    set(&g, e);
    CHECK(!g2048_move(&g, G2048_LEFT, &gain) && gain == 0 && count_tiles(&g) == 1);

    // конец игры: шахматное поле без слияний
    uint8_t full[16] = {1,2,1,2, 2,1,2,1, 1,2,1,2, 2,1,2,1};
    set(&g, full);
    CHECK(!g2048_can_move(&g));
    full[15] = 2;                       // рядом одинаковые - ход есть
    set(&g, full);
    CHECK(g2048_can_move(&g));

    // сохранение и загрузка, мусор отклоняется
    char s[17];
    set(&g, a); g.score = 77;
    g2048_save_board(&g, s);
    g2048_t h;
    CHECK(g2048_load_board(&h, s, 77, 5) && memcmp(h.t, g.t, 16) == 0 && h.score == 77);
    CHECK(!g2048_load_board(&h, "zzzzzzzzzzzzzzzz", 0, 5));
    CHECK(!g2048_load_board(&h, "0000000000000000", 0, 5));
    CHECK(!g2048_load_board(&h, "123", 0, 5));

    // длинная партия случайными ходами: инварианты не нарушаются
    g2048_new(&g, 42);
    for (int i = 0; i < 20000 && g2048_can_move(&g); i++) {
        uint32_t before = g.score;
        g2048_move(&g, i % 4, NULL);
        CHECK(g.score >= before);
        for (int k = 0; k < 16; k++) CHECK(g.t[k] <= 17);
    }
    CHECK(!g2048_can_move(&g));

    printf(fails ? "game2048_test: %d FAILED\n" : "game2048_test: OK\n", fails);
    return fails != 0;
}
