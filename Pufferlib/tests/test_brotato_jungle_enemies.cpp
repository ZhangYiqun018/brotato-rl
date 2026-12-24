/* tests/test_brotato_jungle_enemies.cpp
 *
 * Jungle (zone 2) enemy scripts against the generated tables.
 *
 *   movement_behaviors/detect_evolution_attack_behavior.gd
 *       the root AttackBehavior wraps AttackBehaviorNormal/Mutant/Meca; each
 *       child's _ready draws get_cd() once; force_evolution picks Normal while
 *       evolution is off; a fresh node runs the wrapper on its first frame, and
 *       reset() never resets the children, so a pooled respawn draws nothing.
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
    bt_core_init(&A, seed, 2, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    A.n_live_groups = 0;
    for (int i = 0; i < BT_MAX; i++) bt_enemy_set_alive(&A, i, 0);
    A.ecount = 0;
}

static void kill_slot(int slot) {
    if (A.e_instance[slot] != BT_POOL_NO_INST) bt_enemy_pool_release(&A, A.e_instance[slot]);
    A.e_instance[slot] = (unsigned short)BT_POOL_NO_INST;
    bt_enemy_set_alive(&A, slot, 0);
    if (A.ecount > 0) A.ecount--;
    A.phys.bodies[slot].active = 0;
}

static int count_ops(int kind, int fresh, int site, int dest) {
    int first = fresh ? (int)BT_KIND_INIT_FRESH_FIRST[kind] : (int)BT_KIND_INIT_REUSE_FIRST[kind];
    int n = fresh ? (int)BT_KIND_INIT_FRESH_N[kind] : (int)BT_KIND_INIT_REUSE_N[kind];
    int c = 0;
    for (int i = 0; i < n; i++) {
        BT_CONST_PTR(BtEnemyInitOp) op = &BT_ENEMY_INIT_OPS[first + i];
        if ((int)op->site == site && (dest < 0 || (int)op->dest == dest)) c++;
    }
    return c;
}

int main(void) {
    printf("[1] DetectEvolutionAttackBehavior: Normal variant, draws, first-frame delay\n");
    {
        const char* wrapped[] = { "dilophosaurus", "hesperosaurus", "stegosaurus", "triceratops",
                                  "enigmacursor", "giant_dragonfly", "pterosaur", "ankylosaurus" };
        for (int k = 0; k < 8; k++) {
            int kind = find_kind(wrapped[k]);
            char msg[128];
            snprintf(msg, sizeof msg, "%s: wrapper kind with a runnable attack", wrapped[k]);
            check(kind >= 0 && BT_KIND_ATK_EVO[kind] &&
                  (BT_ATTACKS[kind].beh == BT_BEH_SHOOT || BT_ATTACKS[kind].beh == BT_BEH_CHARGE), msg);
            if (kind < 0) continue;
            snprintf(msg, sizeof msg, "%s: one Normal _ready draw feeds the cooldown", wrapped[k]);
            check(count_ops(kind, 1, BT_INITSITE_ATK_READY, BT_INITDEST_ATK_CD) == 1, msg);
            snprintf(msg, sizeof msg, "%s: the variant draws land apart from it", wrapped[k]);
            check(count_ops(kind, 1, BT_INITSITE_ATK_READY, -1) ==
                  1 + count_ops(kind, 1, BT_INITSITE_ATK_READY, BT_INITDEST_ATK_CD_MUTANT) +
                      count_ops(kind, 1, BT_INITSITE_ATK_READY, BT_INITDEST_ATK_CD_MECA), msg);
            snprintf(msg, sizeof msg, "%s: a pooled respawn draws no cooldown", wrapped[k]);
            check(count_ops(kind, 0, BT_INITSITE_ATK_RESET, -1) == 0, msg);
        }
        int dilo = find_kind("dilophosaurus");
        check(count_ops(dilo, 1, BT_INITSITE_ATK_READY, BT_INITDEST_ATK_CD_MUTANT) == 1 &&
              count_ops(dilo, 1, BT_INITSITE_ATK_READY, BT_INITDEST_ATK_CD_MECA) == 1,
              "dilophosaurus carries Mutant and Meca variants");
        check(!BT_KIND_ATK_EVO[find_kind("gallimimus")], "gallimimus keeps a plain AttackBehavior");

        reset_arena(41u);
        bt_spawn_kind_at(&A, 0, dilo, 300.0f, 300.0f, 0);
        bt_u64 bits;
        check(bt_enemy_init_find(&A, 0, BT_INITDEST_ATK_CD, BT_INIT_ROOT_STATE, &bits), "Normal cooldown retained");
        float drawn = bt_rng_f64_to_float_bits(bits);
        check_near(A.eatk[0], (float)BT_ATTACKS[dilo].initial_cd_f + drawn + 1.0f, 1e-4f,
                   "fresh: initial cooldown + the Normal draw + the wrapper frame");
        unsigned short id0 = A.e_instance[0];
        kill_slot(0);
        for (int i = 0; i < 60; i++) bt_enemy_pool_step(&A);   /* the node returns to the pool */
        bt_spawn_kind_at(&A, 0, dilo, 300.0f, 300.0f, 0);
        check(A.e_instance[0] == id0, "the same pool instance came back");
        check_near(A.eatk[0], (float)BT_ATTACKS[dilo].initial_cd_f, 0.0f,
                   "pooled respawn: no reset draw and no wrapper frame");
    }

    printf("[2] v1.2 ChargingAttackBehavior: range_Y, straight charge, cone, recovery, long cooldown\n");
    {
        int tri = find_kind("triceratops");
        BT_CONST_PTR(BtAttack) T = &BT_ATTACKS[tri];
        check(T->beh == BT_BEH_CHARGE && T->range_y == 15 && T->charge_target == 3,
              "triceratops: range_Y 15, STRAIGHT_TO_PLAYER");
        check(bt_charge_in_range(T, 1500.0f, 10.0f), "level with the player at any distance starts it");
        check(!bt_charge_in_range(T, 50.0f, 20.0f), "15 px off in y never starts it, even close");
        reset_arena(42u);
        A.ex[0] = 500.0f; A.ey[0] = 500.0f;
        float ddx, ddy;
        bt_charge_target_dir(&A, 0, *T, -900.0f, 3.0f, &ddx, &ddy);
        check(ddx == -100.0f && ddy == 0.0f, "the dash is horizontal toward the player's side");
        bt_charge_target_dir(&A, 0, *T, 0.0f, 3.0f, &ddx, &ddy);
        check(ddx == 100.0f, "sign(0) dashes right");

        BtAttack R = *T;
        R.range_x = -1; R.range_y = -1; R.min_range = 100; R.max_range = 300;
        check(!bt_charge_in_range(&R, 99.9f, 0.0f), "int(distance) below min_range");
        check(bt_charge_in_range(&R, 300.9f, 0.0f), "int(300.9) = 300 is inside max_range");
        check(!bt_charge_in_range(&R, 301.0f, 0.0f), "301 is outside");

        int ank = find_kind("ankylosaurus");
        BT_CONST_PTR(BtAttack) K = &BT_ATTACKS[ank];
        check(K->charge_dir_lock && K->charge_target == 1, "ankylosaurus charges into the player's heading");
        int ahead = 0;
        for (int t = 0; t < 64; t++) {
            reset_arena(600u + (bt_u64)t);
            A.ex[0] = 1000.0f; A.ey[0] = 300.0f; A.px = 1000.0f; A.py = 800.0f;
            A.p_cmd_vx = 450.0f; A.p_cmd_vy = 0.0f;
            bt_charge_target_dir(&A, 0, *K, 0.0f, 500.0f, &ddx, &ddy);
            float rs = K->rand_target_size == -1 ? bt_floorf((float)K->max_range / 5.0f)
                                                 : (float)K->rand_target_size;
            /* target = player + toward-player * rs + cone point; cone x >= 0 */
            float cone_x = (A.ex[0] + ddx) - A.px;
            if (cone_x >= -1e-3f && cone_x <= rs + 1e-3f) ahead++;
        }
        check(ahead == 64, "every cone point lies on the side the player moves to");

        int fly = find_kind("giant_dragonfly");
        BT_CONST_PTR(BtAttack) F = &BT_ATTACKS[fly];
        check(F->beh == BT_BEH_CHARGE && F->long_cd_every == 3, "giant_dragonfly: long cooldown every 3 dashes");
        reset_arena(43u);
        A.invulnerable = 1;
        A.px = 1000.0f; A.py = 700.0f;
        bt_spawn_kind_at(&A, 0, fly, 1000.0f, 550.0f, 0);
        A.e_hold_tick[0] = -1;
        float obs[BT_OBS_SIZE], rew, term;
        int dashes = 0, recover_frames = -1, still_during_recovery = 1, frames = 0;
        float cd_after_third = -1.0f;
        int was_charging = 0;
        while (dashes < 3 && frames < 6000) {
            A.px = A.ex[0]; A.py = A.ey[0] + 150.0f;   /* keep the player in range */
            bt_core_step(&A, 0, obs, &rew, &term);
            frames++;
            int charging = A.echarge[0] > 0.0f;
            if (charging && !was_charging) {
                dashes++;
                if (dashes == 3) cd_after_third = A.eatk[0];
            }
            if (was_charging && !charging && recover_frames < 0) {
                recover_frames = 0;
                while (A.erecover[0] > 0 && frames < 6000) {
                    A.px = A.ex[0]; A.py = A.ey[0] + 150.0f;
                    bt_core_step(&A, 0, obs, &rew, &term);
                    frames++;
                    recover_frames++;
                    if (A.e_cmdvx[0] != 0.0f || A.e_cmdvy[0] != 0.0f) still_during_recovery = 0;
                }
            }
            was_charging = charging;
        }
        check(dashes == 3, "three dashes happen");
        check(recover_frames == (int)bt_timer_frames(F->recovery_duration),
              "the recovery Timer holds the unit for its frames");
        check(still_during_recovery, "no movement command while recovering");
        check_near(cd_after_third, (float)F->long_cooldown + F->charge_duration * 60.0f, 1.0f,
                   "the third dash arms long_cooldown + charge_duration * 60");
    }

    printf("[3] v1.2 ShootingAttackBehavior: transform offset, scaling, parallel, aim origin, recovery\n");
    {
        int dilo = find_kind("dilophosaurus");
        BtAttack D = BT_ATTACKS[dilo];
        check(D.use_transform_offset && D.node_x == 20.0f && D.node_y == -30.0f &&
              D.scale_with_count && D.nproj == 3, "dilophosaurus: offset (20,-30), 3 scaled shots");
        reset_arena(51u);
        bt_spawn_kind_at(&A, 0, dilo, 1000.0f, 800.0f, 0);
        A.ex[0] = 1000.0f; A.ey[0] = 800.0f;
        A.px = 1500.0f; A.py = 800.0f;
        for (int q = 0; q < BT_MAX_PROJ; q++) A.pralive[q] = 0;
        A.pr_used = 0;
        bt_fire_shot(&A, 0, D, 0.0f, 0.0f);
        int shots[3], n = 0;
        for (int q = 0; q < (int)A.pr_used && n < 3; q++) if (A.pralive[q]) shots[n++] = q;
        check(n == 3, "three shots");
        float rad, hx, hy, ox, oy;
        bt_proj_shape_geom((int)D.proj_shape, D.proj_radius, D.proj_half_x, D.proj_half_y, &rad, &hx, &hy, &ox, &oy);
        for (int k = 0; k < n; k++) {
            check_near(A.prx[shots[k]], 1020.0f, 0.0f, "target on the right: x + node.x");
            check_near(A.pry[shots[k]], 770.0f, 0.0f, "y + node.y");
            float want = (k == 1) ? rad : rad * D.min_scale;
            check_near(A.prrad[shots[k]], want, 1e-5f, "outer shots shrink to min_projectile_scale");
            float base = bt_atan2f(800.0f - 770.0f, 1500.0f - 1020.0f);
            check(bt_fabsf(A.prrot[shots[k]] - base) <= D.spread + D.base_dir_rand + 1e-5f,
                  "the base angle starts at the spawn point, not the unit");
        }
        A.px = 500.0f;
        for (int q = 0; q < BT_MAX_PROJ; q++) A.pralive[q] = 0;
        A.pr_used = 0;
        bt_fire_shot(&A, 0, D, 0.0f, 0.0f);
        check_near(A.prx[0], 980.0f, 0.0f, "target on the left mirrors node.x");

        int pachy = find_kind("pachyrhinosaurus");
        BtAttack P = BT_ATTACKS[pachy];
        check(P.parallel && P.par_spacing == 60.0f, "pachyrhinosaurus fires parallel slashes 60 apart");
        reset_arena(52u);
        bt_spawn_kind_at(&A, 0, pachy, 1000.0f, 800.0f, 0);
        A.ex[0] = 1000.0f; A.ey[0] = 800.0f;
        A.px = 1600.0f; A.py = 800.0f;
        for (int q = 0; q < BT_MAX_PROJ; q++) A.pralive[q] = 0;
        A.pr_used = 0;
        bt_fire_shot(&A, 0, P, 0.0f, 0.0f);
        check(A.pralive[0] && A.pralive[1], "two slashes");
        check_near(bt_fabsf(A.pry[0] - A.pry[1]), 60.0f, 1e-3f, "lanes 60 px apart across the aim");
        check_near(A.prx[0], A.prx[1], 1e-3f, "side by side along the aim");

        int mantis = find_kind("mantis");
        BtAttack M = BT_ATTACKS[mantis];
        check(M.aim_from_unit && M.spawn_spread > 0, "mantis aims from the unit");
        reset_arena(53u);
        bt_spawn_kind_at(&A, 0, mantis, 1000.0f, 800.0f, 0);
        A.ex[0] = 1000.0f; A.ey[0] = 800.0f;
        A.px = 1000.0f; A.py = 200.0f;
        for (int q = 0; q < BT_MAX_PROJ; q++) A.pralive[q] = 0;
        A.pr_used = 0;
        bt_fire_shot(&A, 0, M, 0.0f, 0.0f);
        float unit_base = bt_atan2f(200.0f - 800.0f, 0.0f);
        int ok = 1;
        for (int q = 0; q < (int)A.pr_used; q++)
            if (A.pralive[q] && bt_fabsf(A.prrot[q] - unit_base) > M.spread + M.base_dir_rand + 1e-4f) ok = 0;
        check(ok, "every mantis shot aims within its spread of the unit's line");

        int bary = find_kind("baryonyx_neutral");
        BT_CONST_PTR(BtAttack) B = &BT_ATTACKS[bary];
        check(B->move_locked && B->recovery_cd == 35, "baryonyx: move_locked, recovery_cooldown 35");
        reset_arena(54u);
        A.invulnerable = 1;
        A.px = 1000.0f; A.py = 700.0f;
        bt_spawn_kind_at(&A, 0, bary, 1000.0f, 400.0f, 0);
        A.e_hold_tick[0] = -1;
        float obs[BT_OBS_SIZE], rew, term;
        int frames = 0, recovering = 0, moved = 0, restarted = 0;
        while (frames < 4000 && A.erecover[0] == 0) {
            A.px = A.ex[0]; A.py = A.ey[0] + 300.0f;
            bt_core_step(&A, 0, obs, &rew, &term);
            frames++;
        }
        check(A.erecover[0] > 0, "the shot animation ends into the recovery cooldown");
        while (A.erecover[0] > 0 && frames < 4000) {
            A.px = A.ex[0]; A.py = A.ey[0] + 300.0f;
            bt_core_step(&A, 0, obs, &rew, &term);
            frames++;
            if (A.erecover[0] > 0) {
                recovering++;
                if (A.e_cmdvx[0] != 0.0f || A.e_cmdvy[0] != 0.0f) moved = 1;
                if (A.ewind[0] != 0) restarted = 1;
            }
        }
        check(recovering == (int)B->recovery_cd - 1, "locked for recovery_cooldown - 1 frames after the one that armed it");
        check(!moved, "no movement command while move_locked");
        check(!restarted, "no new shot before the recovery ends");
    }

    printf("[4] pterosaur reaction, baby_trex pursuer + speed cap, _on_hurt overrides\n");
    {
        check(BT_KIND_PROJ_CHANCE[find_kind("pterosaur")] == 0.0f,
              "pterosaur's unused proj_chance never fires a reaction");
        check(BT_KIND_PROJ_CHANCE[find_kind("fly")] == 0.5f, "fly keeps its 0.5 reaction");

        int trex = find_kind("baby_trex");
        BT_CONST_PTR(BtSelfBoost) SB = &BT_KIND_SELFBOOST[trex];
        check(SB->max_boosts == 2 && SB->change_after == 2 && SB->speed == 20.0f,
              "baby_trex inherits the Pursuer self-boost (2 boosts, switch after 2)");
        check_near(BT_KIND_SPEED_CAP[trex], 0.95f, 0.0f, "baby_trex caps at 0.95 player speed");
        check(BT_KIND_SPEED_CAP[find_kind("pursuer")] == 0.0f, "the base pursuer is uncapped");
        reset_arena(61u);
        A.invulnerable = 1;
        A.px = 1800.0f; A.py = 700.0f;
        bt_spawn_kind_at(&A, 0, trex, 300.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        A.espd[0] = 1000.0f;
        float obs[BT_OBS_SIZE], rew, term;
        bt_core_step(&A, 0, obs, &rew, &term);
        float v = bt_sqrtf(A.e_cmdvx[0] * A.e_cmdvx[0] + A.e_cmdvy[0] * A.e_cmdvy[0]);
        check_near(v, bt_player_move_speed(&A) * 0.95f, 0.05f, "a fast baby_trex runs at 0.95 player speed");

        int skip = 0;
        for (int k = 0; k < BT_NKINDS; k++) skip += BT_KIND_SKIP_ON_HURT[k];
        check(skip == 2 && BT_KIND_SKIP_ON_HURT[find_kind("ankylosaurus")] &&
              BT_KIND_SKIP_ON_HURT[find_kind("pachycephalosaurus")],
              "only ankylosaurus and pachycephalosaurus skip Enemy._on_hurt");
    }

    printf("[5] v1.2 stuck detection (unit.gd:301-332)\n");
    {
        int kind = -1;
        for (int k = 0; k < BT_NKINDS && kind < 0; k++)
            if (BT_MOV_ROOT[k].beh == BT_INITBEH_MOV_TARGET_RAND_POS && BT_NKIND_STATES[k] == 0) kind = k;
        check(kind >= 0, "a target_rand_pos kind exists");
        reset_arena(71u);
        bt_spawn_kind_at(&A, 0, kind, 700.0f, 700.0f, 0);
        A.ehx[0] = A.ex[0] = 700.0f; A.ehy[0] = A.ey[0] = 700.0f;
        unsigned short inst = A.e_instance[0];
        *bt_pool_mvtx(&A, inst, BT_MAX_STATES) = 1500.0f;
        *bt_pool_mvty(&A, inst, BT_MAX_STATES) = 300.0f;
        int changed_at = -1;
        for (int f = 1; f <= 40 && changed_at < 0; f++) {
            bt_enemy_check_stuck(&A, 0, 1);
            if (*bt_pool_mvtx(&A, inst, BT_MAX_STATES) != 1500.0f) changed_at = f;
        }
        check(changed_at == 30, "a blocked unit redraws its target after the second 0.25 s window");
        float t0x = *bt_pool_mvtx(&A, inst, BT_MAX_STATES);
        for (int f = 0; f < 40; f++) bt_enemy_check_stuck(&A, 0, 0);
        check(*bt_pool_mvtx(&A, inst, BT_MAX_STATES) == t0x && A.e_stuck_t[0] == 0.0,
              "an immobile unit only resets its window");
        *bt_pool_mvtx(&A, inst, BT_MAX_STATES) = 700.5f;
        *bt_pool_mvty(&A, inst, BT_MAX_STATES) = 700.0f;
        for (int f = 0; f < 40; f++) bt_enemy_check_stuck(&A, 0, 1);
        check(*bt_pool_mvtx(&A, inst, BT_MAX_STATES) == 700.5f, "a unit on its target is never stuck");
        int follow = find_kind("chaser");
        reset_arena(72u);
        bt_spawn_kind_at(&A, 0, follow, 700.0f, 700.0f, 0);
        for (int f = 0; f < 40; f++) bt_enemy_check_stuck(&A, 0, 1);
        check(A.e_stuck_t[0] == 0.0, "follow_target never picks random targets");
    }

    printf("[6] JumpAttackBehavior (dimetrodon): delay, arc, landing shot, landing lock\n");
    {
        int dim = find_kind("dimetrodon");
        BT_CONST_PTR(BtAttack) J = &BT_ATTACKS[dim];
        check(J->beh == BT_BEH_JUMP && J->jump_cd == 2.0f && J->jump_dur == 1.5f &&
              J->jump_height == 250.0f && J->jump_delay == 0.5f &&
              J->min_range == 200 && J->max_range == 1000, "dimetrodon jump exports");
        short ls = BT_KIND_LAND_SHOT[dim];
        check(ls >= 0 && BT_LAND_SHOTS[ls].beh == BT_BEH_SHOOT && BT_LAND_SHOTS[ls].nproj == 8,
              "Land_shoot_behavior: an 8-shot ring");

        reset_arena(81u);
        A.invulnerable = 1;
        bt_spawn_kind_at(&A, 0, dim, 500.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        A.px = 1000.0f; A.py = 700.0f;
        float obs[BT_OBS_SIZE], rew, term;
        bt_core_step(&A, 0, obs, &rew, &term);
        check((A.e_jump_flags[0] & 1u) != 0, "a fresh unit (timer 0) jumps on its first frame in range");
        check(A.phys.bodies[0].layer == 0u, "the body collision is off for the jump");
        float sx = A.e_jump_sx[0], sy = A.e_jump_sy[0];
        float tx = A.e_jump_tx[0], ty = A.e_jump_ty[0];
        int delay_frames = 0, frames = 1, max_h = 0, shots_before = 0;
        while ((A.e_jump_flags[0] & 1u) && frames < 400) {
            int before = 0;
            for (int q = 0; q < (int)A.pr_used; q++) before += A.pralive[q] && !A.prfriendly[q];
            shots_before = before;
            bt_core_step(&A, 0, obs, &rew, &term);
            frames++;
            if (A.e_jump_t[0] < (double)J->jump_delay) {
                delay_frames++;
                if (A.ex[0] != sx || A.ey[0] != sy) max_h = -1000;
            } else if (A.e_jump_flags[0] & 1u) {
                double p = (A.e_jump_t[0] - (double)J->jump_delay) / (double)J->jump_dur;
                float ground = sy + (ty - sy) * (float)p;
                int h = (int)(ground - A.ey[0]);
                if (h > max_h) max_h = h;
            }
        }
        check(delay_frames > 0 && max_h >= 0, "the unit stays put through jump_delay");
        check(max_h > 200 && max_h <= 250, "the arc peaks near jump_height above the ground line");
        check(A.ex[0] == tx && A.ey[0] == ty, "it lands exactly on the captured target");
        int after = 0;
        for (int q = 0; q < (int)A.pr_used; q++) after += A.pralive[q] && !A.prfriendly[q];
        check(after - shots_before == 8, "landing fires the 8-shot ring");
        check(A.e_jump_flags[0] == 2u && A.phys.bodies[0].layer != 0u, "landed: collision back on");
        bt_core_step(&A, 0, obs, &rew, &term);
        check(A.e_jump_flags[0] == 0u, "a fresh unit's _landing_timer starts at 0: one frame of lock");
        check_near((float)A.e_land_timer[0], J->landing_cd, 1e-6f, "the landing timer rearms to landing_cooldown");

        reset_arena(82u);
        bt_spawn_kind_at(&A, 0, dim, 500.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        A.px = 650.0f; A.py = 700.0f;
        bt_core_step(&A, 0, obs, &rew, &term);
        check(!(A.e_jump_flags[0] & 1u), "no jump inside min_range");
    }

    printf("[7] ChargingAttackDeflectBulletBehavior (pachycephalosaurus)\n");
    {
        int pachy = find_kind("pachycephalosaurus");
        BT_CONST_PTR(BtAttack) P = &BT_ATTACKS[pachy];
        check(P->beh == BT_BEH_CHARGE && P->deflect_stop == 80.0f && P->recovery_duration == 2.0f,
              "Normal variant: a charge with deflect_stop_before_CD 80, recovery 2.0 s");
        check(BT_ATTACKS[find_kind("triceratops")].deflect_stop == 0.0f, "plain charges never deflect");

        reset_arena(91u);
        bt_spawn_kind_at(&A, 0, pachy, 800.0f, 700.0f, 0);
        bt_spawn_kind_at(&A, 1, find_kind("chaser"), 1500.0f, 300.0f, 0);
        A.e_hold_tick[0] = A.e_hold_tick[1] = -1;
        bt_wproj_reset(&A);
        BT_CONST_PTR(BtBodyPhysics) G = bt_kgeom(&A, 0);
        BtWProjArgs a;
        memset(&a, 0, sizeof a);
        a.x = A.ex[0] + G->hurt_x - 30.0f; a.y = A.ey[0] + G->hurt_y;
        a.rot = 0.0f; a.speed = 600.0f; a.dmg = 20.0f; a.crit_dmg = 1.5f;
        a.max_range = 400.0f; a.shape = BT_SHAPE_CIRCLE; a.rad = 10.0f;
        a.flags = BT_WPROJ_F_LEAVE; a.child.shape = BT_SHAPE_CIRCLE;
        A.e_deflect[0] = 1;
        int i = bt_wproj_spawn(&A, a);
        check(i >= 0 && A.hitq.n == 0, "a deflecting unit queues no hurt for a RangedWeapon shot");
        float want = bt_atan2f(A.ey[1] - A.wproj.p[i].y, A.ex[1] - A.wproj.p[i].x);
        check_near(bt_atan2f(A.wproj.p[i].vy, A.wproj.p[i].vx), want, 1e-4f,
                   "the shot bounces toward another enemy");
        check(A.wproj.p[i].range_timer > 10.0f, "a bounced shot's range becomes infinite");
        A.e_deflect[0] = 0;
        bt_wproj_reset(&A);
        i = bt_wproj_spawn(&A, a);
        check(i >= 0 && A.hitq.n == 1, "outside the deflect window the shot hurts");

        int ank = find_kind("ankylosaurus");
        reset_arena(93u);
        bt_spawn_kind_at(&A, 0, ank, 800.0f, 700.0f, 0);
        bt_spawn_kind_at(&A, 1, find_kind("chaser"), 1500.0f, 300.0f, 0);
        A.e_hold_tick[0] = A.e_hold_tick[1] = -1;
        bt_wproj_reset(&A);
        BtWProjArgs d;
        memset(&d, 0, sizeof d);
        d.x = A.ex[0] + bt_kgeom(&A, 0)->hurt_x - 30.0f; d.y = A.ey[0] + bt_kgeom(&A, 0)->hurt_y;
        d.rot = 0.0f; d.speed = 600.0f; d.dmg = 20.0f; d.max_range = 400.0f;
        d.shape = BT_SHAPE_CIRCLE; d.rad = 10.0f; d.flags = BT_WPROJ_F_LEAVE; d.child.shape = BT_SHAPE_CIRCLE;
        A.e_deflect[0] = 1;
        int ai = bt_wproj_spawn(&A, d);
        check(ai >= 0 && A.hitq.n == 1, "ankylosaurus runs base hit handling before deflecting");
        check_near(bt_fabsf(bt_atan2f(A.wproj.p[ai].vy, A.wproj.p[ai].vx)), BT_PI / 4.0f, 1e-4f,
                   "ankylosaurus rotates the projectile by 45 degrees");
        float hp_before = A.ehp[0], rr = 0.0f;
        bt_wproj_step(&A, &rr);
        check(A.ehp[0] == hp_before && A.wproj.p[ai].n_hits == 1,
              "ankylosaurus deflect hit is counted without damage");
    }

    printf("[8] death volley: dimetrodon.gd / pufferfish.gd / bloated_pufferfish.gd die()\n");
    {
        int dim = find_kind("dimetrodon"), puff = find_kind("pufferfish");
        int bloated = find_kind("bloated_pufferfish");
        short dd = BT_KIND_DEATH_SHOT[dim], pd = BT_KIND_DEATH_SHOT[puff];
        check(dd >= 0 && pd >= 0 && BT_KIND_DEATH_SHOT[bloated] >= 0 &&
              BT_KIND_DEATH_SHOT[find_kind("chaser")] < 0, "death rows: dimetrodon, pufferfish, bloated_pufferfish");
        BT_CONST_PTR(BtAttack) D = &BT_DEATH_SHOTS[dd];
        check(D->beh == BT_BEH_SHOOT && D->nproj == 8 && D->pspeed == 300 && D->spawn_spread == 25 &&
              D->spawn_only_borders && D->spread_const && D->shoot_away_from_unit,
              "dimetrodon: AttackBehaviorNormal, 8 shots at 300, spawn spread 25 on the border");
        check(BT_DEATH_SHOTS[pd].nproj == 8, "pufferfish: die() sets number_projectiles = 8");
        check(count_ops(dim, 1, BT_INITSITE_ATK_READY, BT_INITDEST_DISCARD) >= 4,
              "the wrapper children's _ready draws are discarded with the land shot's");

        struct { int from; int cleaning; double left; int want; const char* msg; } cases[] = {
            { -1,                      0, 30.0, 8, "a fresh unit fires on death" },
            { BT_HIT_FROM_MELEE,       0, 30.0, 0, "a MeleeWeapon entry clears shoot_projs_on_death" },
            { BT_HIT_FROM_RANGED,      0, 30.0, 8, "a RangedWeapon entry sets it" },
            { BT_HIT_FROM_PET_SHOOTER, 0, 30.0, 8, "a shooting Pet entry sets it" },
            { BT_HIT_FROM_OTHER,       0, 30.0, 8, "any other source leaves it" },
            { -1,                      1, 30.0, 0, "cleaning_up fires nothing" },
            { -1,                      0, 0.4,  0, "nothing with <= 0.5 s on the wave timer" },
        };
        for (int c = 0; c < (int)(sizeof cases / sizeof cases[0]); c++) {
            for (int k = 0; k < 2; k++) {
                reset_arena(100u + (bt_u64)c);
                A.time_left = cases[c].left;
                bt_spawn_kind_at(&A, 0, k ? puff : dim, 800.0f, 700.0f, 0);
                if (cases[c].from == BT_HIT_FROM_OTHER) bt_enemy_hurtbox_entered(&A, 0, BT_HIT_FROM_MELEE);
                if (cases[c].from == BT_HIT_FROM_OTHER) bt_enemy_hurtbox_entered(&A, 0, BT_HIT_FROM_RANGED);
                if (cases[c].from >= 0) bt_enemy_hurtbox_entered(&A, 0, cases[c].from);
                unsigned char shots = A.eshots[0];
                bt_mark_enemy_dead(&A, 0, 1, cases[c].cleaning);
                int n = 0;
                for (int q = 0; q < (int)A.pr_used; q++) n += A.pralive[q] && !A.prfriendly[q];
                check(n == cases[c].want, cases[c].msg);
                check(A.eshots[0] == shots, "the volley keeps the unit's own shot count");
            }
        }

        reset_arena(120u);
        A.time_left = 30.0;
        bt_spawn_kind_at(&A, 0, dim, 800.0f, 700.0f, 0);
        bt_enemy_hurtbox_entered(&A, 0, BT_HIT_FROM_MELEE);
        float dx = A.ex[0], dy = A.ey[0];
        kill_slot(0);
        bt_spawn_kind_at(&A, 0, dim, dx, dy, 0);
        check(A.e_death_shot[0] == 1, "respawn sets shoot_projs_on_death again");
        bt_mark_enemy_dead(&A, 0, 1, 0);
        float min_d = 1e9f, max_d = 0.0f;
        for (int q = 0; q < (int)A.pr_used; q++) {
            if (!A.pralive[q] || A.prfriendly[q]) continue;
            float d = bt_sqrtf((A.prx[q] - dx) * (A.prx[q] - dx) + (A.pry[q] - dy) * (A.pry[q] - dy));
            if (d < min_d) min_d = d;
            if (d > max_d) max_d = d;
            float out = (A.prx[q] - dx) * A.prvx[q] + (A.pry[q] - dy) * A.prvy[q];
            check(out > 0.0f, "each shot flies away from the unit");
        }
        check_near(min_d, 12.0f, 0.01f, "the shots spawn on the int(25 / 2) px border (near)");
        check_near(max_d, 12.0f, 0.01f, "the shots spawn on the int(25 / 2) px border (far)");

        short b0 = BT_KIND_DEATH_SHOT[bloated];
        short b1 = BT_KIND_DEATH_CROSS_SHOT[bloated];
        short b2 = BT_KIND_DEATH_DELAYED_SHOT[bloated];
        check(b1 >= 0 && b2 >= 0 && BT_KIND_DEATH_DELAY_FRAMES[bloated] == 30,
              "bloated_pufferfish.gd:11,62: cross row and 0.5 s delay become 30 frames");
        check(BT_DEATH_SHOTS[b0].nproj == 8 && BT_DEATH_SHOTS[b1].nproj == 4 &&
              BT_DEATH_SHOTS[b2].nproj == 3,
              "bloated_pufferfish.gd:45,51,78: death rounds have 8, 4 and 3 projectiles");

        reset_arena(121u);
        A.time_left = 30.0;
        bt_spawn_kind_at(&A, 0, bloated, 800.0f, 700.0f, 0);
        bt_enemy_hurtbox_entered(&A, 0, BT_HIT_FROM_RANGED);
        float bx = A.ex[0], by = A.ey[0];
        bt_mark_enemy_dead(&A, 0, 1, 0);
        check(A.pr_used == 8, "bloated_pufferfish.gd:45: first ranged death volley fires on the death frame");
        float obs[BT_OBS_SIZE], rew = 0.0f, term = 0.0f;
        for (int frame = 0; frame < 29; frame++) bt_core_step(&A, 0, obs, &rew, &term);
        check(A.pr_used == 8, "bloated_pufferfish.gd:62: delayed volley waits through the first 29 frames");
        bt_core_step(&A, 0, obs, &rew, &term);
        check(A.pr_used == 11, "bloated_pufferfish.gd:78: second volley fires at death + 30 frames");
        for (int q = 8; q < 11; q++)
            check_near((A.prx[q] - A.prvx[q] * BT_DT - bx) *
                       (A.prx[q] - A.prvx[q] * BT_DT - bx) +
                       (A.pry[q] - A.prvy[q] * BT_DT - by) *
                       (A.pry[q] - A.prvy[q] * BT_DT - by), 144.0f, 0.01f,
                       "delayed volley starts from the captured death position");

        reset_arena(122u);
        A.time_left = 30.0;
        bt_spawn_kind_at(&A, 0, bloated, 800.0f, 700.0f, 0);
        bt_enemy_hurtbox_entered(&A, 0, BT_HIT_FROM_MELEE);
        bt_mark_enemy_dead(&A, 0, 1, 0);
        check(A.pr_used == 4 && A.e_death_shot_delay[0] == 0,
              "bloated_pufferfish.gd:48-52: melee death uses the 4-shot cross volley without queuing round two");

        reset_arena(123u);
        A.time_left = 0.5;
        bt_spawn_kind_at(&A, 0, bloated, 800.0f, 700.0f, 0);
        bt_enemy_hurtbox_entered(&A, 0, BT_HIT_FROM_RANGED);
        bt_mark_enemy_dead(&A, 0, 1, 0);
        check(A.pr_used == 0,
              "bloated_pufferfish.gd:39-42: death shooting is gated by more than 0.5 s remaining");
    }

    printf("[9] lock volley: _physics_process shoot() while _move_locked\n");
    {
        int spino = find_kind("spinosaurus"), quetz = find_kind("quetzalcoatlus");
        int narw = find_kind("narwhal"), crab = find_kind("crab");
        int whale = find_kind("dead_whale");
        int eel = find_kind("eel");
        BT_CONST_PTR(BtLockShot) SP = &BT_KIND_LOCKSHOT[spino];
        check(SP->mode == BT_LOCKSHOT_PERIODIC && SP->switch_state == 0 && SP->row[1] >= 0 &&
              SP->cd[0] == 20.0f && SP->cd[1] == 20.0f, "spinosaurus: two behaviours, 20 frames, switch at state 0");
        check(BT_LOCK_SHOTS[SP->row[1]].nproj == 12, "spinosaurus behaviour 2: the 12-shot ring");
        check(BT_KIND_LOCKSHOT[quetz].mode == BT_LOCKSHOT_PERIODIC && BT_KIND_LOCKSHOT[quetz].cd[0] == 15.0f &&
              BT_KIND_LOCKSHOT[quetz].switch_state == -1, "quetzalcoatlus: CHARGING_PROJECTILES_COOLDOWN 15");
        check(BT_KIND_LOCKSHOT[crab].cd[0] == 60.0f, "crab: the behaviour's default cooldown 60");
        check(BT_KIND_LOCKSHOT[narw].mode == BT_LOCKSHOT_ONCE, "narwhal: once per lock");
        check(BT_KIND_LOCKSHOT[find_kind("walrus")].mode == 0, "walrus never fires its node");

        float obs[BT_OBS_SIZE], rew, term;
        struct { int kind; int state; float lock; int want; const char* msg; } cases[] = {
            { spino, -1, 45.0f, 3,  "every 20 frames from the first locked frame" },
            { spino,  0, 45.0f, 36, "State1 fires behaviour 2" },
            { narw,  -1, 45.0f, 1,  "narwhal fires once per lock" },
        };
        for (int c = 0; c < (int)(sizeof cases / sizeof cases[0]); c++) {
            reset_arena(130u + (bt_u64)c);
            A.invulnerable = 1;
            bt_spawn_kind_at(&A, 0, cases[c].kind, 600.0f, 700.0f, 0);
            A.e_hold_tick[0] = -1;
            A.px = 1500.0f; A.py = 700.0f;
            if (cases[c].state >= 0) A.estate[0] = (unsigned char)cases[c].state;
            A.eatk[0] = 1.0e6f;
            A.echarge[0] = cases[c].lock;
            A.echarge_dx[0] = 1.0f; A.echarge_dy[0] = 0.0f;
            unsigned char shots = A.eshots[0];
            int fired = 0;
            for (int f = 0; f < 60; f++) {
                int before = 0;
                for (int q = 0; q < (int)A.pr_used; q++) before += A.pralive[q] && !A.prfriendly[q];
                bt_core_step(&A, 0, obs, &rew, &term);
                A.eatk[0] = 1.0e6f;
                int after = 0;
                for (int q = 0; q < (int)A.pr_used; q++) after += A.pralive[q] && !A.prfriendly[q];
                if (after > before) fired += after - before;
            }
            check(fired == cases[c].want, cases[c].msg);
            check(A.eshots[0] == shots, "the charge's shot count is untouched");
        }

        reset_arena(140u);
        A.invulnerable = 1;
        bt_spawn_kind_at(&A, 0, narw, 600.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        A.echarge[0] = 3.0f; A.echarge_dx[0] = 1.0f; A.echarge_dy[0] = 0.0f;
        A.eatk[0] = 1.0e6f;
        for (int f = 0; f < 5; f++) { bt_core_step(&A, 0, obs, &rew, &term); A.eatk[0] = 1.0e6f; }
        check(A.e_lockshot_done[0] == 0, "narwhal: `shot` clears once the lock ends");

        reset_arena(145u);
        A.invulnerable = 1;
        bt_spawn_kind_at(&A, 0, whale, 600.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        A.px = 1500.0f; A.py = 700.0f;
        A.eatk[0] = 1.0e6f;
        A.echarge[0] = 45.0f;
        A.echarge_dx[0] = 1.0f; A.echarge_dy[0] = 0.0f;
        int locked_fired = 0;
        for (int f = 0; f < 46; f++) {
            int before = 0;
            for (int q = 0; q < (int)A.pr_used; q++) before += A.pralive[q] && !A.prfriendly[q];
            bt_core_step(&A, 0, obs, &rew, &term);
            A.eatk[0] = 1.0e6f;
            int after = 0;
            for (int q = 0; q < (int)A.pr_used; q++) after += A.pralive[q] && !A.prfriendly[q];
            locked_fired += after - before;
        }
        check(locked_fired == 24, "dead_whale: locked volley repeats at 45 frames (dead_whale.gd:27-29)");

        reset_arena(146u);
        A.invulnerable = 1;
        bt_spawn_kind_at(&A, 0, whale, 600.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        A.px = 1500.0f; A.py = 700.0f;
        A.eatk[0] = 1.0e6f;
        bt_enemy_enter_state(&A, 0, whale, 0);
        check_near(A.e_lockshot_cd[0], 30.0f, 1e-5f,
                   "dead_whale: State1 entry arms 30-frame cooldown (dead_whale.gd:35-36)");
        check(A.e_lockshot_phase[0] == 0,
              "dead_whale: State1 entry keeps the last-phase flag clear (dead_whale.gd:35-38)");
        bt_enemy_enter_state(&A, 0, whale, 1);
        check_near(A.e_lockshot_cd[0], 30.0f, 1e-5f,
                   "dead_whale: last phase resets cooldown to 30 (dead_whale.gd:35-40)");
        int phase_fired = 0;
        for (int f = 0; f < 30; f++) {
            int before = 0;
            for (int q = 0; q < (int)A.pr_used; q++) before += A.pralive[q] && !A.prfriendly[q];
            bt_core_step(&A, 0, obs, &rew, &term);
            A.eatk[0] = 1.0e6f;
            int after = 0;
            for (int q = 0; q < (int)A.pr_used; q++) after += A.pralive[q] && !A.prfriendly[q];
            phase_fired += after - before;
        }
        check(phase_fired == 24, "dead_whale: last phase fires while unlocked at 75 frames (dead_whale.gd:27,35-40)");
        int phase_second_frame = -1;
        for (int f = 0; f < 75; f++) {
            float cooldown_before = A.e_lockshot_cd[0];
            bt_core_step(&A, 0, obs, &rew, &term);
            A.eatk[0] = 1.0e6f;
            if (cooldown_before <= 1.0f && A.e_lockshot_cd[0] > 70.0f && phase_second_frame < 0)
                phase_second_frame = f;
        }
        check(phase_second_frame == 74,
              "dead_whale: second last-phase volley is 75 frames later (dead_whale.gd:27-29)");

        reset_arena(147u);
        A.invulnerable = 1;
        bt_spawn_kind_at(&A, 0, eel, 600.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        A.px = 1500.0f; A.py = 700.0f;
        A.eatk[0] = 1.0e6f;
        A.echarge[0] = 60.0f;
        A.echarge_dx[0] = 1.0f; A.echarge_dy[0] = 0.0f;
        int eel_fired = 0;
        for (int f = 0; f < 60; f++) {
            int before = 0;
            for (int q = 0; q < (int)A.pr_used; q++) before += A.pralive[q] && !A.prfriendly[q];
            bt_core_step(&A, 0, obs, &rew, &term);
            A.eatk[0] = 1.0e6f;
            int after = 0;
            for (int q = 0; q < (int)A.pr_used; q++) after += A.pralive[q] && !A.prfriendly[q];
            eel_fired += after - before;
        }
        check(eel_fired == 12, "eel: charging lock volley fires 12 projectiles at its 60-frame cooldown (eel.tscn:95-107, eel.gd:31-34)");

        reset_arena(148u);
        A.invulnerable = 1;
        bt_spawn_kind_at(&A, 0, eel, 600.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        float eel_base = (float)bt_kunit(&A, 0)->speed + A.espeed_rand[0];
        bt_enemy_enter_state(&A, 0, eel, 0);
        check_near(A.espd[0], bt_enemy_final_speed(&A, eel_base, 50.0f), 1e-4f,
                   "eel: State1 reset_speed_stat(50) (eel.gd:47-49)");
        check_near(A.e_change_phase_cd[0], 30.0f, 1e-5f,
                   "eel: State1 arms phase-change shooting at 30 frames (eel.gd:47-49)");
        A.eatk[0] = 1.0e6f;
        int phase_change_before = 0;
        for (int q = 0; q < (int)A.pr_used; q++) phase_change_before += A.pralive[q] && !A.prfriendly[q];
        for (int f = 0; f < 30; f++) {
            float obs[BT_OBS_SIZE], rew, term;
            bt_core_step(&A, 0, obs, &rew, &term);
            A.eatk[0] = 1.0e6f;
        }
        int phase_change_after = 0;
        for (int q = 0; q < (int)A.pr_used; q++) phase_change_after += A.pralive[q] && !A.prfriendly[q];
        check(phase_change_after > phase_change_before && A.e_change_phase_cd[0] == 99999999.0f,
              "eel: phase-change behavior fires once and resets to LARGE_NUMBER (eel.gd:35-37, singletons/utils.gd:40)");

        reset_arena(149u);
        A.invulnerable = 1;
        bt_spawn_kind_at(&A, 0, eel, 600.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        eel_base = (float)bt_kunit(&A, 0)->speed + A.espeed_rand[0];
        bt_enemy_enter_state(&A, 0, eel, 1);
        check_near(A.espd[0], bt_enemy_final_speed(&A, eel_base, 0.0f), 1e-4f,
                   "eel: State2 reset_speed_stat(0) (eel.gd:50-51)");
        check_near(A.e_change_phase_cd[0], 30.0f, 1e-5f,
                   "eel: State2 arms phase-change shooting at 30 frames (eel.gd:50-56)");
        check(A.eatk[0] == 75.0f,
              "eel: State2 overrides current attack cooldown to 75 (eel.gd:56-57)");
        int eel_orbit_count = 0;
        for (int q = 0; q < (int)A.pr_used; q++)
            eel_orbit_count += A.pralive[q] && A.prshape[q] == BT_SHAPE_ORBIT && A.prsrc[q] == 0;
        check(eel_orbit_count == 16,
              "eel: State2 adds all 16 pivots as additional projectiles (eel.gd:52-55, eel_pivots.tscn)");
    }

    printf("[10] on_state_changed -> reset_speed_stat(percent)\n");
    {
        int sile = find_kind("silesaurus"), garg = find_kind("gargoyle");
        check(BT_KIND_STATE_SPEED[sile][0] == BT_STATE_SPEED_KEEP && BT_KIND_STATE_SPEED[sile][1] == 75,
              "silesaurus: only state 1 resets the speed (+75%)");
        check(BT_KIND_STATE_SPEED[garg][0] == -25 && BT_KIND_STATE_SPEED[garg][1] == -40,
              "gargoyle: -25% then -40%");
        check(BT_KIND_STATE_SPEED[find_kind("tyranosaurus")][1] == BT_STATE_SPEED_KEEP,
              "tyranosaurus: the state-1 branch has no BossState and never runs");
        check(BT_KIND_STATE_SPEED[find_kind("butcher")][0] == BT_STATE_SPEED_KEEP, "boss.gd keeps the speed");

        float obs[BT_OBS_SIZE], rew, term;
        int kinds[2] = { garg, sile };
        for (int c = 0; c < 2; c++) {
            int k = kinds[c];
            reset_arena(150u + (bt_u64)c);
            A.invulnerable = 1;
            bt_spawn_kind_at(&A, 0, k, 600.0f, 700.0f, 0);
            A.e_hold_tick[0] = -1;
            float base = (float)bt_kunit(&A, 0)->speed + A.espeed_rand[0];
            float spd0 = A.espd[0];
            check_near(spd0, bt_enemy_final_speed(&A, base, 0.0f), 1e-4f, "spawn speed has no percent");
            for (int st = 0; st < (int)BT_NKIND_STATES[k]; st++) {
                A.eelapsed[0] = BT_ATTACK_STATES[k][st].timer_start - 0.5f;
                A.estate_timer[0] = 1.0f - 1.0f / 120.0f;
                int guard = 0;
                while ((A.estate[0] == 0xFF || (int)A.estate[0] < st) && guard++ < 4)
                    bt_core_step(&A, 0, obs, &rew, &term);
                check((int)A.estate[0] == st, "the state timer enters the next BossState");
                short pct = BT_KIND_STATE_SPEED[k][st];
                float want = pct == BT_STATE_SPEED_KEEP ? spd0 : bt_enemy_final_speed(&A, base, (float)pct);
                check_near(A.espd[0], want, 1e-4f, "the speed follows the state's percent");
                spd0 = A.espd[0];
            }
        }
    }

    {
        int jelly = find_kind("jellyfish");
        float obs[BT_OBS_SIZE], rew, term;
        reset_arena(153u);
        A.invulnerable = 1;
        bt_spawn_kind_at(&A, 0, jelly, 600.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        check(A.e_pivot_dir[0][0] == A.e_pivot_dir[0][1] &&
              A.e_pivot_dir[0][1] == A.e_pivot_dir[0][2] &&
              A.e_pivot_dir[0][2] == A.e_pivot_dir[0][3],
              "jellyfish: all four pivots share one random direction (jellyfish.gd:13-22)");
        float jelly_base = (float)bt_kunit(&A, 0)->speed + A.espeed_rand[0];
        bt_enemy_enter_state(&A, 0, jelly, 0);
        check_near(A.espd[0], bt_enemy_final_speed(&A, jelly_base, -50.0f), 1e-4f,
                   "jellyfish: State1 resets speed by -50% (jellyfish.gd:42-43)");
        A.eatk[0] = 0.0f; A.ewind[0] = 1;
        int jelly_before = 0;
        for (int q = 0; q < (int)A.pr_used; q++) jelly_before += A.pralive[q] && !A.prfriendly[q];
        bt_core_step(&A, 0, obs, &rew, &term);
        int jelly_after = 0;
        for (int q = 0; q < (int)A.pr_used; q++) jelly_after += A.pralive[q] && !A.prfriendly[q];
        check(jelly_after - jelly_before >= 4,
              "jellyfish: finished State1 shooting triggers second-phase volley (jellyfish.gd:20-22)");
    }

    {
        int bat = find_kind("bat");
        float obs[BT_OBS_SIZE], rew, term;
        reset_arena(154u);
        A.invulnerable = 1;
        bt_spawn_kind_at(&A, 0, bat, 600.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        float bat_base = (float)bt_kunit(&A, 0)->speed + A.espeed_rand[0];
        bt_enemy_enter_state(&A, 0, bat, 0);
        check_near(A.espd[0], bt_enemy_final_speed(&A, bat_base, 30.0f), 1e-4f,
                   "bat: entering state 0 resets speed to 30% (bat.gd:18-23)");
        A.eatk[0] = 0.0f; A.ewind[0] = 1; A.eshots[0] = 3;
        for (int f = 0; f < 25; f++) {
            bt_core_step(&A, 0, obs, &rew, &term);
        }
        check_near(A.espd[0], bt_enemy_final_speed(&A, bat_base, -35.0f), 1e-4f,
                   "bat: entered_long_cooldown resets speed to -35% (bat.gd:26-27)");
        A.eatk[0] = 0.0f; A.ewind[0] = 1;
        bt_core_step(&A, 0, obs, &rew, &term);
        check_near(A.espd[0], bt_enemy_final_speed(&A, bat_base, 30.0f), 1e-4f,
                   "bat: on_shot restores state speed 30% (bat.gd:31-35)");
    }

    printf("[11] carnotaurus.gd: 20 s request, State1 on a landed frame, carried _move_locked\n");
    {
        int carno = find_kind("carnotaurus_neutral");
        check(BT_KIND_STATE_TIMER[carno].mode == BT_STATE_TIMER_LANDING &&
              BT_KIND_STATE_TIMER[carno].wait == 20.0f, "CheckStateTimer 20 s, landing handler");
        check(BT_KIND_STATE_TIMER[find_kind("gargoyle")].mode == BT_STATE_TIMER_BOSS &&
              BT_KIND_STATE_TIMER[find_kind("gargoyle")].wait == 1.0f, "boss.gd: 1 s, elapsed handler");
        BT_CONST_PTR(BtAttack) S1 = &BT_ATTACK_STATES[carno][0].atk;
        check(S1->beh == BT_BEH_SHOOT && S1->move_locked && S1->recovery_cd == 45, "State1: move_locked shooting");

        float obs[BT_OBS_SIZE], rew, term;
        reset_arena(160u);
        A.invulnerable = 1;
        bt_spawn_kind_at(&A, 0, carno, 500.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        A.px = 1000.0f; A.py = 700.0f;
        A.estate_timer[0] = 20.0f - 1.0f / 120.0f;
        bt_core_step(&A, 0, obs, &rew, &term);
        check(A.e_state_req[0] == 1 && A.estate[0] == BT_INIT_ROOT_STATE && A.eelapsed[0] == 0.0f,
              "the timeout only raises the request");
        int ok_switch = 0, frames = 0;
        while (A.estate[0] == BT_INIT_ROOT_STATE && frames++ < 600) {
            unsigned char before = A.e_jump_flags[0];
            bt_core_step(&A, 0, obs, &rew, &term);
            if (A.estate[0] == 0) ok_switch = (before & 2u) && !(before & 1u);
        }
        check(A.estate[0] == 0 && ok_switch, "State1 starts on a frame the jump had landed");
        check(A.e_move_locked[0] == 1 && A.e_state_req[0] == 0, "the landing lock carries over");
        int still = 1, shots = 0;
        frames = 0;
        while (A.e_move_locked[0] && frames++ < 600) {
            int before = 0;
            for (int q = 0; q < (int)A.pr_used; q++) before += A.pralive[q] && !A.prfriendly[q];
            bt_core_step(&A, 0, obs, &rew, &term);
            int after = 0;
            for (int q = 0; q < (int)A.pr_used; q++) after += A.pralive[q] && !A.prfriendly[q];
            shots += after > before;
            if (A.e_move_locked[0] && (A.e_cmdvx[0] != 0.0f || A.e_cmdvy[0] != 0.0f)) still = 0;
        }
        check(still, "no movement while the carried lock holds");
        check(A.e_move_locked[0] == 0 && shots == 1, "the first State1 volley's recovery releases it");
    }

    printf("[12] v1.2 SpawningAttackBehavior: spawn_random_pos_area, Boss number_of_enemies scaling\n");
    {
        int alamo = find_kind("alamosaurus"), dip = find_kind("diplodocus");
        check(BT_ATTACKS[alamo].spawn_area == 100 && BT_ATTACKS[alamo].boss_scale_spawns == 1,
              "alamosaurus: spawn_random_pos_area 100");
        float obs[BT_OBS_SIZE], rew, term;
        int kinds[2] = { dip, alamo };
        for (int c = 0; c < 2; c++) {
            int k = kinds[c];
            BT_CONST_PTR(BtAttack) S = &BT_ATTACKS[k];
            reset_arena(170u + (bt_u64)c);
            A.invulnerable = 1;
            A.scalar_effect[BT_ISTR_NUMBER_OF_ENEMIES] = 50.0f;
            bt_spawn_kind_at(&A, 0, k, 900.0f, 700.0f, 0);
            A.e_hold_tick[0] = -1;
            A.eatk[0] = 0.0f;
            int frames = 0;
            while (A.espawn_n[0] == 0 && frames++ < 400) bt_core_step(&A, 0, obs, &rew, &term);
            int want = c == 0 ? (int)bt_maxf(1.0f, bt_roundf((float)S->nproj * 1.5f)) : (int)S->nproj;
            check(S->beh == BT_BEH_SPAWN && (int)A.espawn_n[0] == want,
                  c == 0 ? "a Boss spawns round(nb * 1.5) at +50% enemies" : "a plain spawner keeps nb_to_spawn");
        }
    }

    printf("[13] enemy lasers: 0.5 s charge, 0.4 s beam, glued / centred / tracking\n");
    {
        int trex = find_kind("tyranosaurus"), bary = find_kind("baryonyx_meca");
        check(BT_ATTACKS[trex].proj_shape == BT_SHAPE_LASER, "tyranosaurus laser: enemy_laser.tscn");
        check(BT_ATTACK_STATES[bary][0].atk.proj_shape == BT_SHAPE_LASER_CENTER,
              "baryonyx_meca State1: enemy_laser_infinite.tscn");
        float r = 0.0f;
        int shapes[3] = { BT_SHAPE_LASER, BT_SHAPE_LASER_CENTER, BT_SHAPE_LASER_FOLLOW };
        for (int c = 0; c < 3; c++) {
            reset_arena(180u + (bt_u64)c);
            bt_spawn_kind_at(&A, 0, trex, 400.0f, 700.0f, 0);
            A.px = 1400.0f; A.py = 700.0f - BT_PLAYER_HURT_Y;
            A.hitq.np = 0;
            int pj = bt_spawn_projectile(&A, 400.0f, 700.0f, 0.0f, 0.0f, 7.0f, shapes[c], 2000.0f,
                                         2000.0f, 15.0f, 0.0f, 0);
            A.prsrc[pj] = 0; A.pr_data[pj].laser.x = 0.0f; A.pr_data[pj].laser.y = 0.0f;
            int first = -1;
            for (int k = 1; k <= 60 && first < 0; k++) {
                if (c == 0) A.ex[0] += 1.0f;
                bt_eproj_phase(&A, &r, 0);
                if (A.hitq.np > 0) first = k;
            }
            check(first == BT_LASER_ON_FRAMES, "the beam first tests the player on frame 30");
            if (c == 0) check(A.prx[pj] == A.ex[0], "enemy_laser.gd follows its shooter");
        }
        /* nothing in the beam: it ends on frame 53 */
        reset_arena(190u);
        bt_spawn_kind_at(&A, 0, trex, 400.0f, 700.0f, 0);
        A.px = 400.0f; A.py = 200.0f;
        A.hitq.np = 0;
        int pj = bt_spawn_projectile(&A, 400.0f, 700.0f, 0.0f, 0.0f, 7.0f, BT_SHAPE_LASER, 2000.0f,
                                     2000.0f, 15.0f, 0.0f, 0);
        A.prsrc[pj] = 0; A.pr_data[pj].laser.x = 0.0f; A.pr_data[pj].laser.y = 0.0f;
        int gone = -1;
        for (int k = 1; k <= 60 && gone < 0; k++) {
            bt_eproj_phase(&A, &r, 0);
            if (!A.pralive[pj]) gone = k;
        }
        check(gone == BT_LASER_STOP_FRAMES && A.hitq.np == 0, "an unobstructed beam stops on frame 53");
        /* the centred rectangle reaches behind its origin, the forward one does not */
        for (int c = 0; c < 2; c++) {
            reset_arena(195u + (bt_u64)c);
            bt_spawn_kind_at(&A, 0, trex, 1400.0f, 700.0f, 0);
            A.px = 600.0f; A.py = 700.0f - BT_PLAYER_HURT_Y;
            A.hitq.np = 0;
            pj = bt_spawn_projectile(&A, 1400.0f, 700.0f, 0.0f, 0.0f, 7.0f,
                                     c ? BT_SHAPE_LASER_CENTER : BT_SHAPE_LASER, 2000.0f, 2000.0f, 15.0f, 0.0f, 0);
            A.prsrc[pj] = 0; A.pr_data[pj].laser.x = 0.0f; A.pr_data[pj].laser.y = 0.0f;
            for (int k = 1; k <= 31; k++) bt_eproj_phase(&A, &r, 0);
            check((A.hitq.np > 0) == (c == 1), c ? "the centred beam hits behind" : "the forward beam misses behind");
        }
        /* tracking: lerp_angle(cur, want, 1.5 / 60) per frame */
        reset_arena(197u);
        bt_spawn_kind_at(&A, 0, trex, 400.0f, 700.0f, 0);
        A.px = 400.0f; A.py = 1700.0f;
        pj = bt_spawn_projectile(&A, 400.0f, 700.0f, 0.0f, 0.0f, 7.0f, BT_SHAPE_LASER_FOLLOW, 2000.0f,
                                 2000.0f, 15.0f, 0.0f, 0);
        A.prsrc[pj] = 0;
        bt_eproj_phase(&A, &r, 0);
        check_near(A.prrot[pj], (BT_PI / 2.0f) * (1.5f / 60.0f), 1e-5f, "one lerp_angle step toward the target");
        check(A.prx[pj] == 400.0f && A.pry[pj] == 700.0f, "the tracking beam keeps its origin");
    }

    printf("[14] tyranosaurus.gd: change-phase cycle, last-phase switch, frozen clocks\n");
    {
        int trex = find_kind("tyranosaurus");
        short tr = BT_KIND_TREX[trex];
        check(tr >= 0 && BT_TREX_ROWS[tr][0].nproj == 2 && BT_TREX_ROWS[tr][1].nproj == 4 &&
              BT_TREX_ROWS[tr][1].parallel && BT_TREX_ROWS[tr][2].proj_shape == BT_SHAPE_LASER_FOLLOW,
              "ChangePhase 2 shots, Phase2 4 parallel slashes, ChargeLast a tracking laser");
        check(BT_TREX_MAX_COUNT == 2 && BT_TREX_LAST_CD0 == 2700.0f, "script counters");
        float obs[BT_OBS_SIZE], rew, term;
        reset_arena(200u);
        A.invulnerable = 1;
        A.wave = 20;
        bt_spawn_kind_at(&A, 0, trex, 600.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        A.px = 1100.0f; A.py = 700.0f;
        check(A.e_cur_beh[0] == BT_TREX_ROOT && A.e_trex_change[0] == BT_TREX_CHANGE_CD0, "spawn: the laser is current");
        A.eelapsed[0] = 14.0f;
        A.estate_timer[0] = 1.0f - 1.0f / 120.0f;
        bt_core_step(&A, 0, obs, &rew, &term);
        check(A.estate[0] == 0 && A.e_cur_beh[0] == BT_TREX_STATE && A.e_trex_change[0] == 29.0f,
              "15 s: State1 is current and on_state_changed arms 30 frames");
        int frames = 0;
        while (A.e_cur_beh[0] != BT_TREX_CHANGE && frames++ < 100) bt_core_step(&A, 0, obs, &rew, &term);
        check(frames == 24 && A.e_trex_lock[0] == 1, "ChangePhase becomes current at cd <= 5");
        check(A.e_bank_shots[0][BT_TREX_CHANGE] == 0 && A.eshots[0] == 1, "its direct shoot() counts its shot");
        int volleys = 0;
        frames = 0;
        unsigned char count_prev = 0;
        while (A.e_cur_beh[0] != BT_TREX_ROOT && frames++ < 400) {
            bt_core_step(&A, 0, obs, &rew, &term);
            if (A.e_trex_count[0] != count_prev || A.e_cur_beh[0] == BT_TREX_ROOT) {
                volleys++;
                count_prev = A.e_trex_count[0];
            }
        }
        check(volleys == 3 && A.e_cur_beh[0] == BT_TREX_ROOT && A.e_trex_change[0] == 250.0f &&
              A.e_trex_count[0] == 0, "three Phase2 volleys, then 250 frames and the laser again");

        reset_arena(201u);
        A.invulnerable = 1;
        bt_spawn_kind_at(&A, 0, trex, 600.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        A.px = 1100.0f; A.py = 700.0f;
        A.ehp[0] = A.emax[0] * 0.4f;
        float laser_cd = A.eatk[0];
        bt_core_step(&A, 0, obs, &rew, &term);
        check(A.e_cur_beh[0] == BT_TREX_ROOT, "no last-phase switch without _move_locked");
        A.e_move_locked[0] = 1;
        bt_core_step(&A, 0, obs, &rew, &term);
        check(A.e_cur_beh[0] == BT_TREX_LAST && A.e_trex_lock[0] == 1, "half health while locked: ChargeLast");
        check_near(A.e_bank_cd[0][BT_TREX_ROOT], laser_cd - 2.0f, 1e-3f, "the laser's clock freezes when it is left");
    }

    printf("[15] velociraptor BoostTimer disconnected vs connected Pursuer enemies\n");
    {
        /* velociraptor.tscn:74 defines BoostTimer(autostart=true) with no timeout
         * connection, whereas pursuer.tscn:113, baby_trex.tscn:56, viperfish.tscn:58
         * connect timeout -> _on_BoostTimer_timeout and anglerfish.gd:60 drives
         * boost_self() from _physics_process. */
        int velo = find_kind("velociraptor");
        int purs = find_kind("pursuer");
        int trex = find_kind("baby_trex");
        int vipe = find_kind("viperfish");
        int angl = find_kind("anglerfish");
        check(velo >= 0 && BT_KIND_SELFBOOST[velo].max_boosts == 0 && BT_KIND_SELFBOOST[velo].speed == 0.0f,
              "velociraptor.tscn has no BoostTimer timeout connection: self-boost disabled");
        check(purs >= 0 && BT_KIND_SELFBOOST[purs].max_boosts == 10 && BT_KIND_SELFBOOST[purs].speed == 45.0f,
              "pursuer.tscn keeps self-boost (max_boosts=10, speed=45)");
        check(trex >= 0 && BT_KIND_SELFBOOST[trex].max_boosts == 2 && BT_KIND_SELFBOOST[trex].speed == 20.0f,
              "baby_trex.tscn keeps self-boost (max_boosts=2, speed=20)");
        check(vipe >= 0 && BT_KIND_SELFBOOST[vipe].max_boosts == 3 && BT_KIND_SELFBOOST[vipe].speed == 30.0f,
              "viperfish.tscn keeps self-boost (max_boosts=3, speed=30)");
        check(angl >= 0 && BT_KIND_SELFBOOST[angl].max_boosts == 10 && BT_KIND_SELFBOOST[angl].speed == 20.0f,
              "anglerfish.gd keeps self-boost exports for its own state machine");

        float obs[BT_OBS_SIZE], rew = 0.0f, term = 0.0f;
        reset_arena(210u);
        A.invulnerable = 1;
        A.px = 1800.0f; A.py = 700.0f;
        bt_spawn_kind_at(&A, 0, velo, 300.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        for (int f = 0; f < 180; f++) bt_core_step(&A, 0, obs, &rew, &term);
        check(A.enboost[0] == 0 && A.ebonus[0] == 0.0f,
              "velociraptor never self-boosts over 3 s of combat");

        reset_arena(211u);
        A.invulnerable = 1;
        A.px = 1800.0f; A.py = 700.0f;
        bt_spawn_kind_at(&A, 0, purs, 300.0f, 700.0f, 0);
        A.e_hold_tick[0] = -1;
        for (int f = 0; f < 180; f++) bt_core_step(&A, 0, obs, &rew, &term);
        check(A.enboost[0] >= 2 && A.ebonus[0] >= 90.0f,
              "pursuer still self-boosts over 3 s of combat");
    }

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
