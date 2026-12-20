/* tests/test_brotato_terrain.cpp
 *
 * ZoneService's v1.2 random positions against the forbidden circles
 * (singletons/zone_service.gd):
 *   :59-80    valid sampling cells (64 px, x-major, centre outside every circle)
 *   :83-88    is_in_forbidden_zone (dist^2 <= 130^2)
 *   :202-225  get_rand_pos: cell pick, area acceptance, 3 resamples, fallback
 *   :285-294  push_out_of_forbidden (radius + 8)
 *   :296-301  _limit_dist_to_edge (int(smaller side * 0.2))
 */

#include "../ocean/brotato/brotato_core.h"

#include <stdio.h>
#include <string.h>

static int g_failures = 0;
static int g_checks = 0;

static void check(int cond, const char* msg) {
    g_checks++;
    if (!cond) { g_failures++; printf("  FAIL: %s\n", msg); }
}
static void check_near(float got, float want, float tol, const char* msg) {
    g_checks++;
    if (!(bt_fabsf(got - want) <= tol)) {
        g_failures++;
        printf("  FAIL: %s (got %.6f want %.6f)\n", msg, got, want);
    }
}

static BtState A;

static int draws_between(BtRng before, const BtRng* after) {
    for (int n = 0; n <= 4096; n++) {
        if (before.state == after->state) return n;
        (void)bt_rng_next(&before);
    }
    return -1;
}

static void set_holes(int n, const float* xy) {
    A.hole_n = (unsigned char)n;
    for (int k = 0; k < n; k++) { A.hole_x[k] = xy[2 * k]; A.hole_y[k] = xy[2 * k + 1]; }
    bt_rebuild_valid_cells(&A);
}

int main(void) {
    printf("[1] no circles: uniform over the bounds, randi + 3 randf per accepted cell\n");
    {
        bt_core_init(&A, 7u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
        set_holes(0, 0);
        check(bt_valid_cells_n(&A) == BT_CELLS_X * BT_CELLS_Y, "every 64 px cell is valid");
        BtRng r0 = A.rng;
        float x, y;
        bt_rand_pos(&A, 0.0f, &x, &y);
        check(draws_between(r0, &A.rng) == 4, "edge 0: one cell, one acceptance, two coordinates");
        int out = 0, quad[4] = { 0, 0, 0, 0 };
        double sx = 0.0, sy = 0.0;
        const int N = 200000;
        for (int i = 0; i < N; i++) {
            bt_rand_pos(&A, BT_EDGE_MAP_DIST, &x, &y);
            if (x < BT_EDGE_MAP_DIST || x > BT_ARENA_W - BT_EDGE_MAP_DIST ||
                y < BT_EDGE_MAP_DIST || y > BT_ARENA_H - BT_EDGE_MAP_DIST) out++;
            quad[(x >= BT_ARENA_W * 0.5f ? 1 : 0) + (y >= BT_ARENA_H * 0.5f ? 2 : 0)]++;
            sx += x; sy += y;
        }
        check(out == 0, "every point inside the bounds");
        check_near((float)(sx / N), BT_ARENA_W * 0.5f, 6.0f, "mean x at the centre (4.5 sigma)");
        check_near((float)(sy / N), BT_ARENA_H * 0.5f, 4.5f, "mean y at the centre (4.5 sigma)");
        for (int q = 0; q < 4; q++)
            check_near((float)quad[q] / (float)N, 0.25f, 0.01f, "each quadrant holds a quarter");
        /* the 64 px edge band: (2048-128)/2048 of the cells along x keep area */
        int band = 0;
        for (int i = 0; i < N; i++) {
            bt_rand_pos(&A, 100.0f, &x, &y);
            if (x < 128.0f) band++;
        }
        check_near((float)band / (float)N, 28.0f / 1848.0f, 0.003f,
                   "a clipped edge cell is accepted in proportion to its area");
    }

    printf("[2] _limit_dist_to_edge truncates to an int\n");
    check(bt_limit_edge(400.0f) == 307.0f, "1536 * 0.2 = 307.2 -> 307");
    check(bt_limit_edge(160.0f) == 160.0f, "below the factor the edge stays");

    printf("[3] forbidden circles: cells, sampling, push-out\n");
    {
        bt_core_init(&A, 9u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
        const float holes[4] = { 910.0f, 535.0f, 1097.0f, 851.0f };   /* holes_scene_01 +1 */
        set_holes(2, holes);
        int want = 0;
        for (int xi = 0; xi < BT_CELLS_X; xi++)
            for (int yi = 0; yi < BT_CELLS_Y; yi++) {
                float cx = xi * 64.0f + 32.0f, cy = yi * 64.0f + 32.0f;
                int bad = 0;
                for (int k = 0; k < 2; k++) {
                    float dx = cx - holes[2 * k], dy = cy - holes[2 * k + 1];
                    if (dx * dx + dy * dy <= 16900.0f) bad = 1;
                }
                want += !bad;
            }
        check(bt_valid_cells_n(&A) == want && want < BT_CELLS_X * BT_CELLS_Y,
              "a cell is dropped when its centre lies in a circle");
        float cx, cy;
        bt_valid_cell(&A, 0, &cx, &cy);
        check(cx == 0.0f && cy == 0.0f, "the first valid cell is the zone origin");
        int inside = 0;
        for (int i = 0; i < 20000; i++) {
            float x, y;
            bt_rand_pos(&A, BT_EDGE_MAP_DIST, &x, &y);
            if (bt_in_forbidden(&A, x, y)) inside++;
        }
        check(inside == 0, "get_rand_pos never returns a point in a circle");
        float px = holes[0], py = holes[1];
        bt_push_out_forbidden(&A, &px, &py);
        check(px == holes[0] + 138.0f && py == holes[1], "the centre leaves along (1, 0) at radius + 8");
        px = holes[0] + 30.0f; py = holes[1] + 40.0f;
        bt_push_out_forbidden(&A, &px, &py);
        check_near(px, holes[0] + 0.6f * 138.0f, 1e-3f, "a point inside moves out along its direction (x)");
        check_near(py, holes[1] + 0.8f * 138.0f, 1e-3f, "a point inside moves out along its direction (y)");
    }

    printf("[4] spawn_holes waves: one layout pick, circles for the area/target redraws\n");
    {
        bt_core_init(&A, 11u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
        A.zone = 2;
        struct { int wave; int holes; } waves[] = { { 4, 1 }, { 5, 0 }, { 10, 1 }, { 16, 1 },
                                                    { 26, 1 }, { 27, 0 }, { 36, 1 }, { 24, 0 } };
        for (unsigned c = 0; c < sizeof waves / sizeof waves[0]; c++) {
            A.wave = waves[c].wave;
            BtRng r0 = A.rng;
            bt_wave_holes(&A);
            check((A.hole_n > 0) == (waves[c].holes == 1), "spawn_holes follows the wave data");
            check(draws_between(r0, &A.rng) == waves[c].holes, "one pick_random per hole wave");
            if (A.hole_n)
                check(A.hole_layout < BT_HOLE_SET_N[0] && A.hole_n == BT_HOLE_LAYOUT_N[A.hole_layout],
                      "a standard layout with all its holes");
        }
        A.zone = 0; A.wave = 4;
        bt_wave_holes(&A);
        check(A.hole_n == 0, "no holes outside the jungle");

        A.zone = 2; A.wave = 4;
        bt_wave_holes(&A);
        int kind = 0;
        int in_area = 0, in_target = 0, in_loot = 0;
        for (int i = 0; i < 5000; i++) {
            float x, y;
            bt_pos_in_area(&A, A.hole_x[0], A.hole_y[0], 400.0f, 0.0f, 0, &x, &y);
            in_area += bt_in_forbidden(&A, x, y);
            bt_loot_rand_pos_in_area(&A, A.hole_x[1], A.hole_y[1], 300.0f, &x, &y);
            in_loot += bt_in_forbidden(&A, x, y);
            BtVec2 t = bt_mov_new_rand_target(&A, kind);
            in_target += bt_in_forbidden(&A, t.x, t.y);
        }
        check(in_area == 0, "get_rand_pos_in_area around a hole avoids its circle");
        check(in_loot == 0, "loot drop points avoid the circles");
        check(in_target == 0, "random movement targets avoid the circles");
    }

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
