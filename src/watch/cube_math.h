// cube_math.h - поворот плиты «Куба» (чистая математика, без LVGL: проверяется тестом на ПК).
// Система экрана часов: x вправо, y вверх (к верху циферблата), z на зрителя. Вектор «вверх» из акселерометра (nx,ny,nz)
// задан в этой системе. Вид: x вправо, y вверх, z на зрителя.
//
// Режим «как часы» (follow): плита повторяет часы. Часы лежат - плита лежит, часы стоят - плита стоит, наклон вправо -
// плита наклоняется вправо. Камера стоит в мире спереди-сверху, как смотрит носящий часы. Акселерометр не знает курса
// (поворота вокруг вертикали), поэтому курс задаёт палец (yaw), а без него верх циферблата смотрит «от зрителя».
// Режим «в мире»: прежнее поведение. Плита всегда горизонтальна в мире, а наклоняются «часы» (экран) вокруг неё;
// с экрана это выглядит как противоход: часы лежат - плита стоит лицом к вам.
#pragma once
#include <math.h>
#include <stdbool.h>

typedef struct { float x, y, z; } v3;
typedef struct { float m[9]; } mat3;                       // по строкам

#define CUBE_CAM_X      0.42f      // режим «в мире»: камера чуть сверху и сбоку, иначе плиту видно только с лица
#define CUBE_CAM_Y     -0.38f
#define CUBE_ELEV       0.50f      // режим «как часы»: камера над горизонтом (рад)
#define CUBE_AZ         0.50f      // и немного сбоку, чтобы была видна боковая грань

static inline mat3 cm_mul(mat3 A, mat3 B)
{
    mat3 C;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            C.m[r * 3 + c] = A.m[r * 3] * B.m[c] + A.m[r * 3 + 1] * B.m[3 + c] + A.m[r * 3 + 2] * B.m[6 + c];
    return C;
}
static inline mat3 cm_t(mat3 A)
{
    mat3 T;
    for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) T.m[c * 3 + r] = A.m[r * 3 + c];
    return T;
}
static inline mat3 cm_rx(float a) { float c = cosf(a), s = sinf(a); return (mat3){{ 1, 0, 0,  0, c, -s,  0, s, c }}; }
static inline mat3 cm_ry(float a) { float c = cosf(a), s = sinf(a); return (mat3){{ c, 0, s,  0, 1, 0,  -s, 0, c }}; }
static inline mat3 cm_rz(float a) { float c = cosf(a), s = sinf(a); return (mat3){{ c, -s, 0,  s, c, 0,  0, 0, 1 }}; }

// Углы по вектору «вверх» (nx,ny,nz единичный): Rx(a)*Ry(b) переводит (0,0,1) в (nx,ny,nz).
static inline void cube_angles(float nx, float ny, float nz, float *a, float *b)
{
    *a = atan2f(-ny, nz);
    *b = asinf(nx > 1 ? 1 : nx < -1 ? -1 : nx);
}

// R: система плиты (корпус часов) -> вид.
static inline mat3 cube_matrix(float a, float b, float yaw, bool follow)
{
    mat3 M0 = cm_mul(cm_rx(a), cm_ry(b));                  // мир -> корпус
    if (follow) {
        float se = sinf(CUBE_ELEV), ce = cosf(CUBE_ELEV);
        mat3 cam = {{ 1, 0, 0,  0, se, ce,  0, -ce, se }};   // камера спереди-сверху: взгляд вниз на CUBE_ELEV
        return cm_mul(cam, cm_mul(cm_rz(CUBE_AZ + yaw), cm_t(M0)));   // корпус -> мир -> поворот вокруг вертикали -> вид
    }
    return cm_mul(cm_ry(CUBE_CAM_Y), cm_mul(cm_rx(CUBE_CAM_X), cm_mul(M0, cm_rz(yaw))));
}

static inline v3 cube_rot(const mat3 *R, v3 p)
{
    return (v3){ R->m[0] * p.x + R->m[1] * p.y + R->m[2] * p.z,
                 R->m[3] * p.x + R->m[4] * p.y + R->m[5] * p.z,
                 R->m[6] * p.x + R->m[7] * p.y + R->m[8] * p.z };
}
