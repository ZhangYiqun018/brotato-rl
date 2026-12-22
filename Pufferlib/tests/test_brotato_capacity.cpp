/* tests/test_brotato_capacity.cpp
 *
 * Regression test for the implementation-capacity fail-closed contract
 * (ocean/brotato/brotato_capacity.h + brotato_capacity_host.h):
 *
 *   [1] a clean init/reset reports mask 0
 *   [2] a REAL forced overflow (the ordinary-enemy spawn queue) is detected by
 *       bt_capacity_mask, with the specific class bits set
 *   [3] bt_capacity_require_clean FAILS CLOSED: in a forked child it aborts
 *       (SIGABRT) rather than returning, so a trainer can never carry on with a
 *       truncated environment
 *   [4] the host diagnostic names the pool and the seed/wave/tick
 *   [5] resident overflow before/after the validated horizon
 *
 * Build and run:
 *   g++ -std=c++17 -O2 -Wno-narrowing -ffp-contract=off -I. -Iocean/brotato \
 *       tests/test_brotato_capacity.cpp -o /tmp/t_capacity -lm && /tmp/t_capacity
 */

#include "../ocean/brotato/brotato_core.h"
#include "../ocean/brotato/brotato_capacity_host.h"

#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int g_checks = 0, g_fail = 0;

static void check(int cond, const char* what) {
    g_checks++;
    if (!cond) { g_fail++; printf("  FAIL: %s\n", what); }
}

static int first_kind(void) {
    for (int k = 0; k < BT_NKINDS; k++) {
        if (BT_KIND_CLASS[k] == 0) return k;
    }
    return -1;
}

int main(void) {
    static BtState S;

    printf("[1] a clean init/reset reports no implementation-capacity loss\n");
    {
        static float obs[BT_OBS_SIZE];
        float rew = 0.0f, term = 0.0f;
        bt_core_init(&S, 1u, 0, 1, BT_CHARACTER_DEMON, BT_WEAPON_NONE);
        check(bt_capacity_mask(&S) == 0ull, "clean after init");
        bt_core_step(&S, 0, obs, &rew, &term);
        check(bt_capacity_mask(&S) == 0ull, "clean after one step");
    }

    printf("[2] a forced spawn-queue overflow is detected, with its class bits\n");
    {
        int ch = first_kind();
        bt_core_init(&S, 2u, 0, 1, BT_CHARACTER_DEMON, BT_WEAPON_NONE);
        S.n_pend_enemy = 0; S.pend_overflow = 0; S.pend_drop_enemy = 0;
        if (ch >= 0) {
            for (int i = 0; i < BT_MAX_PEND_ENEMY + 3; i++) bt_queue_enemy(&S, ch, 1.0f, 1.0f);
            unsigned long long m = bt_capacity_mask(&S);
            check(S.n_pend_enemy == BT_MAX_PEND_ENEMY, "queue stops at BT_MAX_PEND_ENEMY");
            check(S.pend_drop_enemy == 3, "every rejected push is counted");
            check((m & (1ull << BT_CAP_PEND)) != 0ull, "PEND class bit set");
            check((m & (1ull << BT_CAP_DROP_ENEMY)) != 0ull, "DROP_ENEMY class bit set");
            check(m != 0ull, "mask is nonzero");

            /* STICKY LATCH: a loss must survive the flags being cleared by the
             * episode reset that bt_core_step performs on `done` (and by a
             * same-tick death that zeroes a per-entity flag). */
            /* step WHILE the loss is live: bt_core_step latches it before its
             * end-of-episode reset can zero the per-episode flags. */
            { float o[BT_OBS_SIZE]; float rw = 0.0f, tm = 0.0f; bt_core_step(&S, 0, o, &rw, &tm); }
            S.n_pend_enemy = 0; S.pend_overflow = 0; S.pend_drop_enemy = 0;  /* reset-like */
            check(bt_capacity_mask(&S) != 0ull,
                  "the loss survives an episode reset (sticky latch)");
            check((bt_capacity_mask(&S) & (1ull << BT_CAP_DROP_ENEMY)) != 0ull,
                  "the latched class is still named");
            bt_capacity_clear(&S);
            check(bt_capacity_mask(&S) == 0ull, "bt_capacity_clear() acknowledges it");
        }
    }

    printf("[2b] a loss is reported even when it outlives nothing (same-tick death)\n");
    {
        static BtState D;
        bt_core_init(&D, 21u, 0, 1, BT_CHARACTER_DEMON, BT_WEAPON_NONE);
        /* simulate a shot whose identity set overflowed and which then died in
         * the same tick: the live scan cannot see it, the latch must. */
        D.wproj.p[0].alive = 1; D.wproj.p[0].ign_overflow = 1;
        D.wproj.used = 1;
        check((bt_capacity_mask(&D) & (1ull << BT_CAP_WPROJ_SET)) != 0ull,
              "live shot's set overflow is reported");
        D.wproj.p[0].alive = 0;   /* died in the same tick */
        check(bt_capacity_mask(&D) == 0ull, "the live scan alone loses it (expected)");
        bt_capacity_scan(&D);     /* what bt_core_step does before its reset */
        BT_CAP_LATCH(&D, BT_CAP_WPROJ_SET);
        D.wproj.p[0].ign_overflow = 0;
        check((bt_capacity_mask(&D) & (1ull << BT_CAP_WPROJ_SET)) != 0ull,
              "the latch reports it after the entity is gone");
    }

    printf("[3] bt_capacity_require_clean fails closed (SIGABRT), never returns\n");
    {
        int ch = first_kind();
        bt_core_init(&S, 3u, 0, 1, BT_CHARACTER_DEMON, BT_WEAPON_NONE);
        S.n_pend_enemy = 0; S.pend_overflow = 0;
        if (ch >= 0) for (int i = 0; i < BT_MAX_PEND_ENEMY + 3; i++) bt_queue_enemy(&S, ch, 1.0f, 1.0f);
        /* Prove the clean path DOES return, then that the dirty path cannot. */
        {
            static BtState C;
            bt_core_init(&C, 4u, 0, 1, BT_CHARACTER_DEMON, BT_WEAPON_NONE);
            bt_capacity_require_clean(&C, "clean-control");
            check(1, "clean state returns from require_clean");
        }
        fflush(stdout);
        pid_t pid = fork();
        if (pid == 0) {
            /* child: must abort here */
            freopen("/dev/null", "w", stderr);
            bt_capacity_require_clean(&S, "forced-overflow");
            _exit(0);   /* reached only if the check failed to fail closed */
        }
        int st = 0;
        waitpid(pid, &st, 0);
        check(WIFSIGNALED(st) && WTERMSIG(st) == SIGABRT,
              "a dirty state aborts (SIGABRT) instead of returning");
    }

    printf("[4] the host diagnostic names the pool and the seed/wave/tick\n");
    {
        char buf[192];
        bt_capacity_describe(&S, buf, (int)sizeof(buf));
        check(strstr(buf, "DROP_ENEMY") != NULL || strstr(buf, "PEND") != NULL,
              "diagnostic names a spawn-queue class");
        check(strstr(buf, "seed=") != NULL && strstr(buf, "wave=") != NULL &&
              strstr(buf, "tick=") != NULL, "diagnostic carries seed/wave/tick");
    }

    printf("[5] resident slots and episode counters\n");
    int ch = -1, elite = -1, buffer = -1;
    for (int i = 0; i < BT_NKINDS; i++) {
        if (!strcmp(BT_KIND_NAME[i], "chaser")) ch = i;
        if (!strcmp(BT_KIND_NAME[i], "butcher")) elite = i;
        if (!strcmp(BT_KIND_NAME[i], "buffer")) buffer = i;
    }
    if (ch < 0 || elite < 0 || buffer < 0) return 1;
    // buffer.gd:26-28,82-83, unit.gd:344-356
    bt_core_init(&S, 7u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    for (int i = 0; i < 2; i++) bt_spawn_kind(&S, buffer, 500, 500);
    for (int i = 2; i < 260; i++) bt_spawn_kind(&S, ch, 510, 500);
    bt_zone_update(&S, 0);
    bt_zone_update(&S, 1);
    check(S.zone_n[0] == 258 && S.zone_n[1] == 258, "both boost lists exceed one byte");
    bt_queue_kill(&S, 259);
    bt_queue_burn_kill(&S, 258);
    bt_drain_kill_q(&S);
    bt_zone_update(&S, 0);
    check(!S.ealive[258] && !S.ealive[259] && S.ealive[2] && S.ealive[3],
          "deferred kills preserve high slot indices");
    check(S.zone_n[0] == 256 && bt_zone_find(&S, 1, 259) == 257,
          "shrinking one boost list preserves the other");
    bt_mark_enemy_dead(&S, 0, 0, 0);
    bt_zone_update(&S, 1);
    check(S.zone_used == 256 && bt_zone_find(&S, 1, 257) == 255,
          "removing the first buffer preserves the second list");
    // enemy_laser.gd:31-33, charm_enemy_effect_behavior.gd:88-91
    int beam = bt_spawn_projectile(&S, 500, 500, 0, 0, 1, BT_SHAPE_LASER, 10, 10, 10, 0, 1);
    S.prsrc[beam] = 1;
    S.pr_data[beam].laser.x = 5;
    S.pr_data[beam].laser.y = 7;
    float reward = 0;
    bt_eproj_phase(&S, &reward, 0);
    check(S.prx[beam] == 505 && S.pry[beam] == 507 && bt_projectile_effects(&S, beam).burn_chance == 0,
          "friendly laser offsets do not alter burning data");
    for (int wave = 200; wave <= 201; wave++) {
        bt_core_init(&S, 5u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
        S.wave = wave;
        for (int i = 0; i < BT_MAX; i++) bt_spawn_kind(&S, ch, 50, 50);
        check(S.ecount == BT_MAX && !S.entity_truncations, "last resident fits");
        bt_spawn_kind(&S, ch, 50, 50);
        bt_spawn_kind(&S, elite, 50, 50);
        bt_spawn_kind(&S, elite, 50, 50);
        check(S.pool_cull_fallback == 1 && S.elite_slot_pressure == 2,
              "plain pressure does not mask either elite");
        unsigned long long slots = (1ull << BT_CAP_ENTITY_SLOTS) | (1ull << BT_CAP_ELITE_SLOTS);
        check((bt_capacity_mask(&S) & slots) == (wave == 200 ? slots : 0ull),
              "both losses fail closed through wave 200");
        bt_core_add_log(&S);
        bt_core_reset(&S);
        check(S.log.entity_truncations == 3 && S.log.elite_slot_warnings == 2,
              "logged episode totals survive reset");
        check(!S.entity_truncations && !S.elite_slot_warnings, "new episode starts clean");
    }
    bt_core_init(&S, 11u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    S.wave = 201;
    for (int i = 0; i < BT_MAX; i++) bt_spawn_neutral(&S, 0, 50, 50);
    check(!bt_spawn_kind(&S, elite, 50, 50) && S.elite_slot_pressure == 1 && S.ecount == BT_MAX,
          "no plain victim: preserve every neutral and count the rejected elite");
    for (int i = 0; i < BT_MAX; i++) bt_mark_enemy_dead(&S, i, 0, 0);
    check(S.ndly_count == BT_MAX && !S.object_uid_overflow, "all neutral identities retained");
    for (int i = 0; i < 60; ++i) {  // entity.gd:68-100
        bt_enemy_pool_step(&S);
        bt_neutral_uid_step(&S);
    }
    check(S.ndly_count == 0 && S.neutral_uid_n[0] == BT_MAX, "return after one second");
    bt_core_init(&S, 19u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    int brachio = -1;
    for (int kind = 0; kind < BT_NKINDS; kind++) {
        if (!strcmp(BT_KIND_NAME[kind], "brachiosaurus")) brachio = kind;
        int fresh = 0;
        check(bt_enemy_pool_acquire(&S, kind, &fresh) != BT_POOL_NO_INST,
              "all current enemy scripts fit their initialization storage");
    }
    if (brachio < 0) return 1;
    int fresh = 0;
    while (S.pool_alloc < BT_POOL_ID_CAP - 2)
        if (bt_enemy_pool_acquire(&S, ch, &fresh) == BT_POOL_NO_INST) return 1;
    bt_spawn_kind(&S, brachio, 500, 500);
    bt_spawn_kind(&S, brachio, 600, 500);
    check(!S.pool_val_overflow && !S.pool_overflow && S.ecount == 2, "last two descriptors hold bosses");
    check(bt_pool_val(&S, S.e_instance[0], 11) != bt_pool_val(&S, S.e_instance[1], 11),
          "the last initialization values of different bosses are distinct");
    check(bt_enemy_pool_acquire(&S, ch, &fresh) == BT_POOL_NO_INST && S.pool_overflow,
          "descriptor exhaustion is reported");

    printf("%d checks, %d failures\n", g_checks, g_fail);
    return g_fail == 0 ? 0 : 1;
}
