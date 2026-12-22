/* tests/test_brotato_orbit.cpp
 *
 * Orbiting bullets: pivot.gd Pivots carrying EnemyProjectileRotating children
 * (predator, giant, jellyfish).
 *   pivot.gd:11-25                       direction pick, start_rotation, spin
 *   enemy_projectile_rotating.gd:13-26   target distance, radial push, no stop on hit
 *   enemy.gd:231-233                     damage follows _damage_percent_modifier
 *   giant.gd:8-11                        one shared direction for both pivots
 *   predator.gd:10-18                    state 0 speeds the pivot up, die frees it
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

static int find_kind(const char* name) {
    for (int i = 0; i < BT_NKINDS; i++)
        if (BT_KIND_NAME[i] && strcmp(BT_KIND_NAME[i], name) == 0) return i;
    return -1;
}

static void reset_arena(bt_u64 seed) {
    bt_core_init(&A, seed, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    A.n_live_groups = 0;
    for (int i = 0; i < BT_MAX; i++) bt_enemy_set_alive(&A, i, 0);
    for (int i = 0; i < BT_MAX_PROJ; i++) A.pralive[i] = 0;
    A.ecount = 0;
    A.invulnerable = 1;
}

static int orbit_count(int slot) {
    int n = 0;
    for (int i = 0; i < (int)A.pr_used; i++)
        n += A.pralive[i] && A.prshape[i] == BT_SHAPE_ORBIT && (int)A.prsrc[i] == slot;
    return n;
}

int main(void) {
    int pred = find_kind("predator"), giant = find_kind("giant");
    float obs[BT_OBS_SIZE], rew, term;

    printf("[1] predator: nine bullets on one pivot, spinning and pushed out\n");
    {
        check(BT_KIND_ORBIT_N[pred] == 1 && BT_ORBIT_PIVOTS[BT_KIND_ORBIT_FIRST[pred]].n == 9,
              "predator.tscn: one Pivot, nine EnemyProjectileRotating");
        reset_arena(31u);
        bt_spawn_kind_at(&A, 0, pred, 1000.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        check(orbit_count(0) == 9, "a fresh predator instances its nine bullets");
        check(A.e_pivot_dir[0][0] == 1 || A.e_pivot_dir[0][0] == -1, "the pivot drew a direction");
        BT_CONST_PTR(BtOrbitPivot) P = &BT_ORBIT_PIVOTS[BT_KIND_ORBIT_FIRST[pred]];
        int b0 = -1;
        for (int i = 0; i < (int)A.pr_used; i++)
            if (A.pralive[i] && A.prshape[i] == BT_SHAPE_ORBIT && BT_ORBIT_BULLETS[A.pr_data[i].orbit.bullet].dist == 250.0f) b0 = i;
        check(b0 >= 0, "the 250 px bullet exists");
        float rot0 = A.pr_data[b0].orbit.rot;
        for (int t = 0; t < 60; t++) bt_core_step(&A, 0, obs, &rew, &term);
        check_near(A.pr_data[b0].orbit.r, 100.0f, 0.01f, "one second at 100 px/s");
        check_near(A.pr_data[b0].orbit.rot - rot0, (float)A.e_pivot_dir[0][0] * 1.2f, 1e-4f,
                   "the pivot turned direction * 1.2 rad in a second");
        float rot = A.pr_data[b0].orbit.rot;
        check_near(A.prx[b0], A.ehx[0] + P->x + bt_cosf(rot) * A.pr_data[b0].orbit.r, 1e-3f, "bullet x on the pivot");
        check_near(A.pry[b0], A.ehy[0] + P->y + bt_sinf(rot) * A.pr_data[b0].orbit.r, 1e-3f, "bullet y on the pivot");
        for (int t = 0; t < 240; t++) bt_core_step(&A, 0, obs, &rew, &term);
        check(A.pr_data[b0].orbit.r >= 250.0f && A.pr_data[b0].orbit.r < 250.0f + 100.0f / 60.0f + 1e-3f,
              "the push stops on the first frame past the target");
    }

    printf("[2] a hit reports once per entry and never stops the bullet\n");
    {
        reset_arena(32u);
        A.invulnerable = 0;
        bt_spawn_kind_at(&A, 0, pred, 1000.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        int b = -1;
        for (int i = 0; i < (int)A.pr_used; i++)
            if (A.pralive[i] && A.prshape[i] == BT_SHAPE_ORBIT) { b = i; break; }
        A.px = A.prx[b]; A.py = A.pry[b] - BT_PLAYER_HURT_Y;
        float r = 0.0f;
        A.hitq.np = 0;
        A.pr_data[b].orbit.w = 0.0f;
        A.enemy_time_factor = 0.0f;
        bt_orbit_step(&A);
        A.enemy_time_factor = 1.0f;
        A.px = A.prx[b]; A.py = A.pry[b] - BT_PLAYER_HURT_Y;
        bt_eproj_phase(&A, &r, 0);
        int first = A.hitq.np;
        bt_eproj_phase(&A, &r, 0);
        check(first >= 1 && A.hitq.np == first, "still overlapping: no second report");
        float hp0 = A.hp;
        A.e_dmg_pct[0] = 50.0f;
        bt_player_hitq_apply(&A, &r);
        float want = bt_enemy_final_damage(&A, A.prdmg[b], 50.0f);
        check(A.pralive[b], "the bullet survives the hit");
        check(hp0 - A.hp >= 1.0f && hp0 - A.hp <= want, "the hit deals the percent-adjusted damage");
    }

    printf("[3] predator state 0 speeds the pivot up; death frees the bullets\n");
    {
        reset_arena(33u);
        bt_spawn_kind_at(&A, 0, pred, 1000.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        int b3 = -1;
        for (int i = 0; i < (int)A.pr_used; i++)
            if (A.pralive[i] && A.prshape[i] == BT_SHAPE_ORBIT) { b3 = i; break; }
        float w0 = A.pr_data[b3].orbit.w;
        bt_enemy_enter_state(&A, 0, pred, 0);
        check_near(A.pr_data[b3].orbit.w, w0 * 1.25f, 1e-6f, "rotation_speed *= 1.25");
        bt_mark_enemy_dead(&A, 0, 1, 0);
        check(orbit_count(0) == 0, "die() frees the pivot and its bullets");
    }

    printf("[4] giant: the root's pick overrides both pivots\n");
    {
        check(BT_KIND_ORBIT_N[giant] == 2, "giant.tscn: two pivots");
        int same = 0;
        for (unsigned seed = 40; seed < 60; seed++) {
            reset_arena(seed);
            bt_spawn_kind_at(&A, 0, giant, 1000.0f, 700.0f, 0);
            same += A.e_pivot_dir[0][0] == A.e_pivot_dir[0][1];
        }
        check(same == 20, "specific_direction sets both");
    }

    printf("[5] eel: on_state_changed(1) instances its pivots scene\n");
    {
        int eel = find_kind("eel");
        check(BT_KIND_LATE_ORBIT[eel].state == 1 && BT_KIND_LATE_ORBIT[eel].n == 16,
              "eel_pivots.tscn: sixteen pivots at state 1");
        reset_arena(61u);
        bt_spawn_kind_at(&A, 0, eel, 1000.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        check(orbit_count(0) == 0, "no bullets before the state");
        BtRng r0 = A.rng;
        bt_orbit_spawn_late(&A, 0);
        int words = 0;
        for (BtRng t = r0; !(t.state == A.rng.state) && words < 512; words++) (void)bt_rng_next(&t);
        check(words == 16 * 3 + 17, "16 target ranges, 16 pivot picks and the shared pick");
        check(orbit_count(0) == 16, "sixteen bullets join the eel");
        int dir = 0, same = 1;
        for (int i = 0; i < (int)A.pr_used; i++) {
            if (!A.pralive[i] || A.prshape[i] != BT_SHAPE_ORBIT) continue;
            if (dir == 0) dir = A.pr_data[i].orbit.dir;
            same &= A.pr_data[i].orbit.dir == dir;
        }
        check(same && (dir == 1 || dir == -1), "EelPivots._ready gives every pivot one direction");
        bt_mark_enemy_dead(&A, 0, 1, 0);
        check(orbit_count(0) == 0, "die() frees the late pivots");
    }

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
