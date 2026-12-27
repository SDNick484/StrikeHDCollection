/* Tests of the stereo depth model. */
#include <stdio.h>
#include <stdlib.h>
#include "stereo_depth.h"

/* Not assert(): the checks must run in Release builds too. */
#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c); \
    exit(1); } } while (0)

static void test_ground(void)
{
    stereo_params p = { 432, 4, 20, 0 };
    CHECK(stereo_range(&p) == 35);                 /* 432*4*20/1000 = 34.56 */
    CHECK(stereo_ground_disp(&p, 223) == 0);       /* bottom line at screen depth */
    CHECK(stereo_ground_disp(&p, 0) == 35);        /* top line farthest */
    CHECK(stereo_ground_disp(&p, 112) == 17);      /* 35*111/223 = 17.42 */
    p.converge = 100;
    CHECK(stereo_ground_disp(&p, 0) == 0 && stereo_ground_disp(&p, 223) == -35);
    p.converge = 50;
    CHECK(stereo_ground_disp(&p, 0) == 18);        /* +17.5 and -17.5 round */
    CHECK(stereo_ground_disp(&p, 223) == -18);     /* away from zero */
    p.strength = 0;
    for (int l = 0; l < STEREO_LINES; l++)
        CHECK(stereo_ground_disp(&p, l) == 0);
    CHECK(stereo_margin_px(&p) == 1);
}

static void test_clamping(void)
{
    stereo_params p = { 432, 4, 20, 0 };
    CHECK(stereo_ground_disp(&p, -5) == stereo_ground_disp(&p, 0));
    CHECK(stereo_ground_disp(&p, 500) == stereo_ground_disp(&p, 223));

    stereo_params over = { 432, 4, 99, 250 };
    stereo_params top = { 432, 4, STEREO_STRENGTH_MAX, 100 };
    stereo_params under = { 432, 4, -7, -7 };
    CHECK(stereo_range(&over) == stereo_range(&top));
    CHECK(stereo_range(&under) == 0);
    for (int l = 0; l < STEREO_LINES; l++) {
        CHECK(stereo_ground_disp(&over, l) == stereo_ground_disp(&top, l));
        CHECK(stereo_ground_disp(&under, l) == 0);
    }
    under.strength = 20;                           /* converge below 0 acts as 0 */
    CHECK(stereo_ground_disp(&under, 223) == 0);
    CHECK(stereo_ground_disp(&under, 0) == 35);
}

/* Rows beyond the screen: the ground's line goes on, up to its limits. */
static void test_rows(void)
{
    stereo_params p = { 432, 4, 20, 0 };                /* range 35 over 223 rows */
    CHECK(STEREO_ROW_MIN == -64 && STEREO_ROW_MAX == 303 && STEREO_ROWS == 368);
    CHECK(stereo_row_disp(&p, 223) == 0);
    CHECK(stereo_row_disp(&p, 303) == -13);             /* 35*-80/223 = -12.56 */
    CHECK(stereo_row_disp(&p, -64) == 45);              /* 35*287/223 = 45.04 */
    CHECK(stereo_row_disp(&p, 304) == -13 && stereo_row_disp(&p, 40000) == -13);
    CHECK(stereo_row_disp(&p, -65) == 45 && stereo_row_disp(&p, -40000) == 45);
    p.converge = 50;
    CHECK(stereo_row_disp(&p, 303) == -30);             /* 35*(-80/223 - 1/2) = -30.06 */
    int16_t table[STEREO_ROWS];
    stereo_row_table(&p, table);
    for (int r = STEREO_ROW_MIN; r <= STEREO_ROW_MAX; r++) {
        CHECK(table[r - STEREO_ROW_MIN] == stereo_row_disp(&p, r));
        if (r >= 0 && r < STEREO_LINES)
            CHECK(stereo_row_disp(&p, r) == stereo_ground_disp(&p, r));
    }
}

static void test_eye_shift(void)
{
    for (int d = -9; d <= 9; d++)
        CHECK(stereo_eye_shift(d, 1) - stereo_eye_shift(d, 0) == d);
    CHECK(stereo_eye_shift(7, 0) == -3 && stereo_eye_shift(7, 1) == 4);
    CHECK(stereo_eye_shift(-7, 0) == 3 && stereo_eye_shift(-7, 1) == -4);
}

static void test_margin(void)
{
    stereo_params p = { 432, 4, 20, 0 };           /* row -64: 45, so the largest shift is 23 */
    CHECK(stereo_margin_px(&p) == 7);
    stereo_params wide = { 768, 4, 30, 0 };        /* 92*287/223 = 118.4: largest shift 59 */
    CHECK(stereo_margin_px(&wide) == 16);
    /* 388*4*20/1000 = 31 sub-pixels of range, and 31*287/223 = 39.9: the
     * largest shift is 40 - 20 = 20, exactly 5 game pixels, plus the spare one */
    stereo_params even = { 388, 4, 20, 0 };
    CHECK(stereo_margin_px(&even) == 6);
    /* converging at the top, the nearest row decides: 35*-303/223 = -47.6 */
    stereo_params near = { 432, 4, 20, 100 };
    CHECK(stereo_margin_px(&near) == 7);
}

/* Properties that must hold over the whole range of settings. */
static void test_sweep(void)
{
    static const int widths[] = { 256, 320, 432, 768 };
    static const int scales[] = { 1, 2, 4 };
    for (int w = 0; w < 4; w++)
    for (int s = 0; s < 3; s++)
    for (int strength = 0; strength <= STEREO_STRENGTH_MAX; strength++)
    for (int converge = 0; converge <= 100; converge += 5) {
        stereo_params p = { widths[w], scales[s], strength, converge };
        int margin = stereo_margin_px(&p);
        int16_t table[STEREO_LINES];
        stereo_line_table(&p, table);
        for (int l = 0; l < STEREO_LINES; l++)
            CHECK(table[l] == stereo_ground_disp(&p, l));
        int most = 0;
        for (int r = STEREO_ROW_MIN; r <= STEREO_ROW_MAX; r++) {
            int d = stereo_row_disp(&p, r);
            /* farther up is never nearer */
            if (r > STEREO_ROW_MIN)
                CHECK(stereo_row_disp(&p, r - 1) >= d);
            /* the margin covers every shift */
            for (int eye = 0; eye < 2; eye++) {
                int shift = abs(stereo_eye_shift(d, eye));
                CHECK(shift <= (margin - 1) * p.scale);
                if (shift > most)
                    most = shift;
            }
        }
        /* and is no wider than it has to be */
        if (most > 0)
            CHECK(most > (margin - 2) * p.scale);
    }
}

static void check_total(int ext, int margin_px, int max_ext, int want, int want_margin)
{
    int margin = -1;
    int got = stereo_total_ext(ext, margin_px, max_ext, &margin);
    if (got != want || margin != want_margin) {
        fprintf(stderr, "total_ext(%d, %d, %d) = %d margin %d, want %d margin %d\n",
                ext, margin_px, max_ext, got, margin, want, want_margin);
        exit(1);
    }
}

static void test_total_ext(void)
{
    check_total(56, 5, 272, 64, 8);
    check_total(272, 5, 272, 272, 0);
    check_total(0, 5, 272, 8, 8);
    check_total(0, 0, 272, 0, 0);
    check_total(0, 5, 0, 0, 0);
    check_total(56, 5, -8, 0, 0);
    check_total(0, 20, 12, 8, 8);      /* max_ext rounds down to 8 */
    check_total(56, 5, 40, 40, 0);     /* already past the limit */
}

int main(void)
{
    test_ground();
    test_clamping();
    test_rows();
    test_eye_shift();
    test_margin();
    test_sweep();
    test_total_ext();
    puts("stereo depth: all checks passed");
    return 0;
}
