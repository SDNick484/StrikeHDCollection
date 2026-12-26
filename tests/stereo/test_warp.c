/* Tests of the forward map of one layer line into one eye's line. */
#include <stdio.h>
#include <stdlib.h>
#include "stereo_warp.h"

/* Not assert(): the checks must run in Release builds too. */
#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c); \
    exit(1); } } while (0)

#define N 16
#define GUARD 64
#define GUARD_VALUE 0x5A5A5A5A
#define OUT_MAX (N * 4)

static int32_t buf[GUARD + OUT_MAX + GUARD];
static int32_t *const map = buf + GUARD;
static int16_t disp[N];
static uint8_t present[N];

static void fill(int d)
{
    for (int i = 0; i < N; i++) { disp[i] = (int16_t)d; present[i] = 1; }
}

/* Run the map between guard values, and check that they survive. */
static void run(int scale, int eye, int crop, int out_n)
{
    for (int i = 0; i < GUARD + OUT_MAX + GUARD; i++) buf[i] = GUARD_VALUE;
    stereo_map_line(disp, present, N, scale, eye, crop, out_n, map);
    for (int i = 0; i < GUARD; i++) CHECK(buf[i] == GUARD_VALUE);
    for (int i = GUARD + out_n; i < GUARD + OUT_MAX + GUARD; i++) CHECK(buf[i] == GUARD_VALUE);
}

static void test_identity(void)
{
    static const int scales[] = { 1, 2, 4 };
    fill(0);
    for (int s = 0; s < 3; s++)
        for (int eye = 0; eye < 2; eye++)
            for (int crop = 0; crop < 4; crop++) {
                int S = scales[s], out_n = (N - 2 * crop) * S;
                run(S, eye, crop, out_n);
                for (int X = 0; X < out_n; X++) CHECK(map[X] == X + crop * S);
            }
}

static void test_uniform(void)
{
    /* behind the screen: the left eye's picture moves left, the right eye's right */
    fill(6);
    run(4, 0, 2, 48);
    for (int X = 0; X < 48; X++) CHECK(map[X] == X + 8 + 3);
    run(4, 1, 2, 48);
    for (int X = 0; X < 48; X++) CHECK(map[X] == X + 8 - 3);
    /* in front of the screen, odd: the right eye takes the larger half */
    fill(-7);
    run(4, 0, 2, 48);
    for (int X = 0; X < 48; X++) CHECK(map[X] == X + 8 - 3);
    run(4, 1, 2, 48);
    for (int X = 0; X < 48; X++) CHECK(map[X] == X + 8 + 4);
}

static void test_absent(void)
{
    fill(6);
    present[5] = 0;
    run(4, 1, 0, 64);
    for (int X = 0; X < 64; X++) {
        int src = X - 3;
        CHECK(map[X] == (src < 0 || src / 4 == 5 ? -1 : src));
    }
    for (int i = 0; i < N; i++) present[i] = 0;
    run(4, 0, 0, 64);
    for (int X = 0; X < 64; X++) CHECK(map[X] == -1);
}

static void test_edges(void)
{
    fill(40);                                       /* 20 sub-pixels each way */
    run(4, 0, 0, 64);
    for (int X = 0; X < 64; X++) CHECK(map[X] == (X < 44 ? X + 20 : -1));
    run(4, 1, 0, 64);
    for (int X = 0; X < 64; X++) CHECK(map[X] == (X < 20 ? -1 : X - 20));
    fill(400);                                      /* everything is outside */
    for (int eye = 0; eye < 2; eye++) {
        run(4, eye, 0, 64);
        for (int X = 0; X < 64; X++) CHECK(map[X] == -1);
    }
    fill(0);                                        /* an output narrower than the source */
    run(4, 0, 0, 10);
    for (int X = 0; X < 10; X++) CHECK(map[X] == X);
}

static void test_collision(void)
{
    /* right eye: pixel 2 is far (+6), pixel 3 near (+2); both land on 14..17 */
    fill(0);
    for (int i = 0; i < N; i++) present[i] = i == 2 || i == 3;
    disp[2] = 12; disp[3] = 4;
    run(4, 1, 0, 64);
    for (int X = 0; X < 64; X++) CHECK(map[X] == (X >= 14 && X < 18 ? 12 + X - 14 : -1));

    /* left eye: pixel 2 is near (-2), pixel 3 far (-6); both land on 6..9, and
     * the near one comes first in the line, so arrival order must not decide */
    disp[2] = 4; disp[3] = 12;
    run(4, 0, 0, 64);
    for (int X = 0; X < 64; X++) CHECK(map[X] == (X >= 6 && X < 10 ? 8 + X - 6 : -1));

    /* a near pixel with nothing in it hides nothing */
    present[2] = 0;
    run(4, 0, 0, 64);
    for (int X = 0; X < 64; X++) CHECK(map[X] == (X >= 6 && X < 10 ? 12 + X - 6 : -1));

    /* in front of the screen is nearer than behind it: left eye, pixel 2 at
     * -4 moves +2, pixel 3 at 4 moves -2; both land on 10..13 */
    present[2] = 1; disp[2] = -4; disp[3] = 4;
    run(4, 0, 0, 64);
    for (int X = 0; X < 64; X++) CHECK(map[X] == (X >= 10 && X < 14 ? 8 + X - 10 : -1));

    /* a step in depth opens a gap */
    fill(0);
    for (int i = 8; i < N; i++) disp[i] = 8;
    run(4, 1, 0, 64);
    for (int X = 0; X < 64; X++) CHECK(map[X] == (X < 32 ? X : X < 36 ? -1 : X - 4));
}

int main(void)
{
    test_identity();
    test_uniform();
    test_absent();
    test_edges();
    test_collision();
    puts("stereo warp: all checks passed");
    return 0;
}
