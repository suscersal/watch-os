// game2048.c - логика 2048. Ничего не выделяет в куче и не держит таймеров.
#include "game2048.h"
#include <string.h>

static uint32_t rnd(g2048_t *g)
{
    uint32_t x = g->rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return g->rng = x;
}

static void spawn(g2048_t *g)
{
    int free_idx[G2048_CELLS], n = 0;
    for (int i = 0; i < G2048_CELLS; i++) if (!g->t[i]) free_idx[n++] = i;
    if (!n) return;
    int i = free_idx[rnd(g) % (uint32_t)n];
    g->t[i] = (rnd(g) % 10 == 0) ? 2 : 1;           // 90% двойка, 10% четвёрка
}

void g2048_new(g2048_t *g, uint32_t seed)
{
    memset(g, 0, sizeof *g);
    g->rng = seed ? seed : 0x9E3779B9u;             // xorshift не терпит нуля
    spawn(g); spawn(g);
}

// Сдвиг одной линии из 4 клеток к началу массива. Возвращает true, если линия изменилась.
static bool slide_line(uint8_t v[G2048_N], uint32_t *gain)
{
    uint8_t out[G2048_N] = {0};
    int k = 0;
    bool merged_last = false;
    for (int i = 0; i < G2048_N; i++) {
        if (!v[i]) continue;
        if (k > 0 && out[k - 1] == v[i] && !merged_last) {
            out[k - 1]++;
            *gain += 1u << out[k - 1];
            merged_last = true;                     // за один ход плитка сливается только один раз
        } else {
            out[k++] = v[i];
            merged_last = false;
        }
    }
    bool changed = memcmp(out, v, G2048_N) != 0;
    memcpy(v, out, G2048_N);
    return changed;
}

bool g2048_move(g2048_t *g, int dir, uint32_t *gain_out)
{
    uint32_t gain = 0;
    bool changed = false;
    for (int line = 0; line < G2048_N; line++) {
        uint8_t v[G2048_N];
        int idx[G2048_N];
        for (int i = 0; i < G2048_N; i++) {
            switch (dir) {
                case G2048_LEFT:  idx[i] = line * 4 + i;           break;
                case G2048_RIGHT: idx[i] = line * 4 + (3 - i);     break;
                case G2048_UP:    idx[i] = i * 4 + line;           break;
                default:          idx[i] = (3 - i) * 4 + line;     break;
            }
            v[i] = g->t[idx[i]];
        }
        if (slide_line(v, &gain)) changed = true;
        for (int i = 0; i < G2048_N; i++) g->t[idx[i]] = v[i];
    }
    if (changed) { g->score += gain; spawn(g); }
    if (gain_out) *gain_out = gain;
    return changed;
}

bool g2048_can_move(const g2048_t *g)
{
    for (int r = 0; r < G2048_N; r++)
        for (int c = 0; c < G2048_N; c++) {
            uint8_t a = g->t[r * 4 + c];
            if (!a) return true;
            if (c + 1 < G2048_N && g->t[r * 4 + c + 1] == a) return true;
            if (r + 1 < G2048_N && g->t[(r + 1) * 4 + c] == a) return true;
        }
    return false;
}

int g2048_max_exp(const g2048_t *g)
{
    int m = 0;
    for (int i = 0; i < G2048_CELLS; i++) if (g->t[i] > m) m = g->t[i];
    return m;
}

void g2048_save_board(const g2048_t *g, char out[G2048_CELLS + 1])
{
    for (int i = 0; i < G2048_CELLS; i++) out[i] = "0123456789abcdef"[g->t[i] > 15 ? 15 : g->t[i]];   // 15 = 32768, выше в обычной партии не бывает
    out[G2048_CELLS] = 0;
}

bool g2048_load_board(g2048_t *g, const char *s, uint32_t score, uint32_t seed)
{
    if (!s || strlen(s) != G2048_CELLS) return false;
    uint8_t t[G2048_CELLS];
    int filled = 0;
    for (int i = 0; i < G2048_CELLS; i++) {
        char c = s[i];
        int v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
        if (v < 0) return false;
        t[i] = (uint8_t)v;
        if (v) filled++;
    }
    if (!filled) return false;                      // пустое поле - мусор, начнём новую игру
    memcpy(g->t, t, sizeof t);
    g->score = score;
    g->rng = seed ? seed : 0x9E3779B9u;
    return true;
}
