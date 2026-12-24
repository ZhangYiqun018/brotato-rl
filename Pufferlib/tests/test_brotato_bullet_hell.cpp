/* tests/test_brotato_bullet_hell.cpp
 *
 * The Danger-6 BulletHell against the generated scene tables:
 *   bullets_generator.gd:44-55   spawner duplication along the zone axis
 *   bullet_hell.gd:19-26         spawn_rate - w/20, speed + 2w, damage at -50%
 *   bullets_generator.gd:73-113  interval clock, int speed, set_damage(int)
 *   projectile.gd:58-62          sinusoidal velocity offset
 *   bullet_hell_projectile.gd    MARGIN past the far border stops a shot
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
static void check_near(double got, double want, double tol, const char* msg) {
    g_checks++;
    if (!(got - want <= tol && want - got <= tol)) {
        g_failures++;
        printf("  FAIL: %s (got %.6f want %.6f)\n", msg, got, want);
    }
}

static BtState A;

static int find_hell(const char* name) {
    for (int i = 0; i < BT_NBULLET_HELLS; i++)
        if (strcmp(BT_BULLET_HELL_NAME[i], name) == 0) return i;
    return -1;
}

/* A Danger-6 wave with no projectiles in flight. */
static void wave_at(int wave) {
    bt_core_init(&A, 321u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    A.difficulty = 6;
    bt_core_reset(&A);
    A.wave = wave;
    for (int i = 0; i < BT_ELITE_EVENTS; i++) A.elite_wave[i] = 0;
    A.oe_n = 0;
    for (int i = 0; i < BT_MAX_PROJ; i++) A.pralive[i] = 0;
}

/* Start one named scene and place its spawners. */
static void start_scene(int scene) {
    bt_bullet_hell_configure(&A, scene);
    A.bh_wait = 0;
    bt_bullet_hell_build(&A);
}

static int live_shots(void) {
    int n = 0;
    for (int i = 0; i < (int)A.pr_used; i++) if (A.pralive[i] && A.pr_bhgen[i] != BT_BH_NOT_HELL) n++;
    return n;
}

int main(void) {
    printf("[1] spawner duplication per scene\n");
    {
        const char* names[] = { "BulletHell_Top", "BulletHell_Top_2", "BulletHell_Top_3",
                                "BulletHell_Bottom_3", "BulletHell_Left", "BulletHell_Left_2",
                                "BulletHell_Left_3", "BulletHell_Right_3" };
        const int want[] = { 7, 7, 34, 34, 5, 6, 26, 26 };
        check(BT_NBULLET_HELLS == 12, "zone_service.tscn lists 12 bullet hells");
        for (int k = 0; k < 8; k++) {
            int h = find_hell(names[k]);
            check(h >= 0, names[k]);
            wave_at(20);
            start_scene(h);
            char msg[96];
            snprintf(msg, sizeof msg, "%s places %d spawners", names[k], want[k]);
            check((int)A.bh_n == want[k], msg);
        }
        int top = find_hell("BulletHell_Top");
        wave_at(20);
        start_scene(top);
        check_near(A.bh_x[0], 0.0, 0.0, "Top spawner 0 at the top-left anchor x");
        check_near(A.bh_y[0], -64.0, 0.0, "Top spawners sit 64 px above the map");
        check_near(A.bh_x[1], 640.0, 0.0, "Top spawners step 640 px");
        check_near(A.bh_x[4], 320.0, 0.0, "second generator starts at x 320");
    }

    printf("[2] wave parameters (D6, wave 20)\n");
    {
        int top = find_hell("BulletHell_Top");
        wave_at(20);
        start_scene(top);
        check_near(A.bh_spawn_rate, 2.2 - 1.0, 1e-6, "spawn_rate = 2.2 - 20/20");
        check_near(A.bh_speed, 240.0, 0.0, "projectile_speed = 200 + 2*20");
        check_near(A.bh_damage, 16.0, 0.0, "projectile_damage = round(20 * 1.6 * 0.5)");
        check_near(bt_bh_interval(&A, (int)A.bh_gen[0]), 2.4, 1e-6, "Top interval 1.2 * spawn_rate_factor 2");
        A.elite_wave[0] = 20; A.elite_type[0] = 0;
        bt_bullet_hell_configure(&A, top);
        check_near(A.bh_spawn_rate, 2.2 - 0.5, 1e-6, "an elite wave halves w");
        check_near(A.bh_speed, 220.0, 0.0, "elite wave speed = 200 + 2*10");
    }

    printf("[3] shot clock, damage, motion and bounds\n");
    {
        int top = find_hell("BulletHell_Top");
        wave_at(20);
        start_scene(top);
        double interval = bt_bh_interval(&A, (int)A.bh_gen[0]);
        int frames = 0;
        while (live_shots() == 0 && frames < 400) { bt_bullet_hell_step(&A); frames++; }
        int want = 0;
        double t = interval * 0.5;
        while (!(t > interval)) { t += (double)BT_DT; want++; }
        check(frames == want, "start_cool_down 0.5 pre-advances the clock by half an interval");
        check(live_shots() == 3, "the second generator's three spawners fire first, together");
        while (live_shots() == 3 && frames < 400) { bt_bullet_hell_step(&A); frames++; }
        int want0 = 0;
        t = 0.0;
        while (!(t > interval)) { t += (double)BT_DT; want0++; }
        check(frames == want0, "a start_cool_down 0 spawner fires once the clock strictly exceeds the interval");
        check(live_shots() == 7, "then the first generator's four spawners");
        int p = -1;
        for (int i = 0; i < (int)A.pr_used; i++) if (A.pralive[i] && A.pr_bhgen[i] != BT_BH_NOT_HELL) { p = i; break; }
        check(p >= 0, "a bullet-hell shot exists");
        check_near(A.prdmg[p], 16.0 + 19.0, 0.0, "shot damage = int(16 + 1.0 * 19) = 35");
        check_near(A.prvy[p], 240.0, 1e-3, "Top shots fly down at int(240)");
        check_near(A.prrad[p], BT_BH_PROJ_RADIUS, 0.0, "bullet_hell_projectile hitbox radius");
        float x0 = A.prx[p], y0 = A.pry[p];
        float r = 0.0f;
        bt_eproj_phase(&A, &r, 0);
        BT_CONST_PTR(BtBulletGen) G = &BT_BULLET_GENS[A.pr_bhgen[p]];
        float off = bt_sinf(BT_DT * G->sin_sx) * G->sin_ax * 0.5f;
        check_near(A.prx[p] - x0, (double)((A.prvx[p] + off) * BT_DT), 1e-5, "x moves by the sinusoidal offset");
        check_near(A.pry[p] - y0, (double)(A.prvy[p] * BT_DT), 1e-5, "y moves by the velocity");
        A.pry[p] = BT_ARENA_H + BT_BH_MARGIN - 0.5f;
        bt_eproj_phase(&A, &r, 0);
        check(A.pralive[p], "inside the margin the shot keeps flying, off camera");
        bt_eproj_phase(&A, &r, 0);
        check(!A.pralive[p], "past H + MARGIN the shot stops");
    }

    printf("[4] wave start wiring\n");
    {
        wave_at(5);
        A.nm_origin = 0; A.nm_fog_mask = 0u; A.nm_bh_mask = 1u << 5;
        bt_nightmare_wave_start(&A);
        check(A.wave_bullet_hell && A.bh_active && A.bh_wait == 1, "a bullet-hell wave starts a scene");
        bt_bullet_hell_step(&A);
        check(A.bh_n > 0, "spawners appear one frame later");
        bt_enemy_clean_up_room(&A);
        check(!A.bh_active, "clean_up_room ends the bullet hell");
        A.nm_bh_mask = 0u;
        bt_nightmare_wave_start(&A);
        check(!A.bh_active, "a plain wave starts none");
    }

    printf("[5] cross-wave cleanup (main.gd:1226 clean_up_room / bt_end_wave / bt_enter_wave)\n");
    {
        float obs[BT_OBS_SIZE], rew = 0.0f, term = 0.0f;
        bt_core_init(&A, 901u, 2, 1, BT_CHARACTER_DEMON, BT_WEAPON_NONE);
        A.difficulty = 6;
        A.endless = 1;
        A.invulnerable = 1;
        A.wave_ovr = 3.0f;
        bt_core_reset(&A);
        /* Force W1 to run a BulletHell and W2 to be a plain wave. */
        A.nm_origin = 0;
        A.nm_fog_mask = 0u;
        A.nm_bh_mask = 1u << 1;
        bt_enter_wave(&A, 1);
        check(A.wave_bullet_hell && A.bh_active, "W1 starts BulletHell under D6");
        int saw_bh_shots = 0;
        int guard = 0;
        while (!A.end_wave_active && guard++ < 400) {
            bt_core_step(&A, 0, obs, &rew, &term);
            if (A.pr_used > 0 && live_shots() > 0) saw_bh_shots = 1;
        }
        check(saw_bh_shots, "W1 spawned live BulletHell projectiles before wave end");
        check(A.end_wave_active == 1, "W1 entered end_wave_active window");
        check(A.pr_used == 0 && live_shots() == 0 && A.bh_active == 0 && A.bh_n == 0 && A.bh_wait == 0,
              "bt_end_wave clears enemy projectiles and BulletHell state (main.gd:1226)");
        check(obs[BT_OBS_V8_PROJ_BASE + 45] == 0.0f &&
              obs[BT_OBS_V8_PROJ_BASE + 46] == 0.0f &&
              obs[BT_OBS_V8_PROJ_BASE + 47] == 0.0f,
              "obs[851..853] report zero BH active / enemy proj / BH proj on wave end");
        /* During the 2 s end_wave_active window no enemy projectiles or BH ticks advance. */
        int leaked_during_end = 0;
        guard = 0;
        while (A.phase == 0 && guard++ < 200) {
            bt_core_step(&A, 0, obs, &rew, &term);
            if (A.phase == 0 && (A.pr_used != 0 || A.bh_active != 0 || live_shots() != 0))
                leaked_during_end = 1;
        }
        check(!leaked_during_end, "no enemy projectile or BulletHell spawns/steps during end_wave_active");
        /* Skip level-up/shop to reach W2 combat frame 1. */
        guard = 0;
        while (A.phase != 0 && guard++ < 64) {
            int act = (A.phase == 2 && A.crate_kind != BT_SHOP_NONE) ? BT_ACT_CRATE_TAKE :
                      (A.phase == 2) ? 0 : BT_ACT_SKIP;
            bt_core_step(&A, act, obs, &rew, &term);
        }
        check(A.phase == 0 && A.wave == 2, "transitioned cleanly to W2 combat");
        bt_core_step(&A, 0, obs, &rew, &term);
        check(A.pr_used == 0 && A.bh_active == 0 && live_shots() == 0,
              "W2 first combat frame has zero leaked projectiles and bh_active == 0");
        check(obs[BT_OBS_V8_PROJ_BASE + 46] == 0.0f && obs[BT_OBS_V8_PROJ_BASE + 47] == 0.0f,
              "W2 first combat frame obs[852] == 0 and obs[853] == 0");

        /* Direct bt_enter_wave safeguard: clears stale projectile/BH state. */
        start_scene(find_hell("BulletHell_Top"));
        int pj = bt_spawn_projectile(&A, 500.0f, 500.0f, 0.0f, 100.0f, 5.0,
                                     BT_SHAPE_CIRCLE, 10.0f, 0.0f, 0.0f, 0.0f, 0);
        check(pj >= 0 && A.pr_used > 0 && A.bh_active == 1, "seeded stale projectile and BH before bt_enter_wave");
        A.nm_bh_mask = 0u;
        bt_enter_wave(&A, 2);
        check(A.pr_used == 0 && A.pralive[pj] == 0 && A.bh_active == 0 && A.bh_n == 0 && A.bh_wait == 0,
              "bt_enter_wave clears stale enemy projectiles and BulletHell emitters");
    }

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
