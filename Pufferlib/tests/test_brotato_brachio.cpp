/* tests/test_brotato_brachio.cpp
 *
 * brachiosaurus and its foot.
 *   brachiosaurus.gd:44-117                    first shoot, laser_cd, the 20 s timer
 *   stay_edges_of_map_movement_behavior.gd     edge point, appear / leave Tweens
 *   brachiosaurus_foot.gd:27-211               chase, landing volley, stomp, Hole
 *   brachiosaurus_foot.gd:74-82                prevent_damage, forwarded damage
 *   gpe_spawner.gd:164-167, hole.gd            the stomp's forbidden circle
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
static float obs[BT_OBS_SIZE], rew, term;

static int find_kind(const char* name) {
    for (int i = 0; i < BT_NKINDS; i++)
        if (BT_KIND_NAME[i] && strcmp(BT_KIND_NAME[i], name) == 0) return i;
    return -1;
}

static void reset_arena(bt_u64 seed) {
    bt_core_init(&A, seed, 2, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    A.n_live_groups = 0;
    for (int i = 0; i < BT_MAX; i++) bt_enemy_set_alive(&A, i, 0);
    for (int i = 0; i < BT_MAX_PROJ; i++) A.pralive[i] = 0;
    A.ecount = 0;
    A.invulnerable = 1;
}

static int find_live(int kind) {
    for (int i = 0; i < (int)A.e_used; i++)
        if (A.ealive[i] && !A.eneutral[i] && (int)A.ekind[i] == kind) return i;
    return -1;
}

static int live_shots(void) {
    int n = 0;
    for (int i = 0; i < (int)A.pr_used; i++) n += A.pralive[i] != 0;
    return n;
}

static void step(int n) {
    for (int t = 0; t < n; t++) bt_core_step(&A, 0, obs, &rew, &term);
}

static void test_brachio_capsule_circle(void) {
    /* brachiosaurus.tscn:40-50 defines r=60, h=440 and hit r=50, h=337.44.
     * CapsuleShape2D uses a +/-height/2 centre segment with rounded radius.
     * rotation=1.5708 at lines 298, 306 and 311 turns that segment horizontal. */
    const BtVec2 center = bt_v2(0.0f, 65.0f);
    const float rotation = 1.5708f;
    float separation = 0.0f;
    check(bt_phys_shape_overlap(bt_v2(-300.0f, 65.0f), 20.0f, 0.0f, 0.0f,
                                BT_PHYS_SHAPE_CIRCLE, center, 60.0f, 440.0f, rotation,
                                BT_PHYS_SHAPE_CAPSULE, &separation) == 1,
          "long-axis endpoint at 80 px touches");
    check_near(separation, 0.0f, 1e-3f, "endpoint contact distance");
    check(bt_phys_shape_overlap(bt_v2(0.0f, 135.0f), 20.0f, 0.0f, 0.0f,
                                BT_PHYS_SHAPE_CIRCLE, center, 60.0f, 440.0f, rotation,
                                BT_PHYS_SHAPE_CAPSULE, &separation) == 1,
          "side contact at 70 px touches the capsule");
    check_near(separation, 10.0f, 1e-3f, "side contact penetration");
    check(bt_phys_shape_overlap(bt_v2(-280.0f, 65.0f), 20.0f, 0.0f, 0.0f,
                                BT_PHYS_SHAPE_CIRCLE, center, 60.0f, 440.0f, rotation,
                                BT_PHYS_SHAPE_CAPSULE, &separation) == 1,
          "circle inside the endpoint semicircle contacts");
    check_near(separation, 20.0f, 1e-3f, "endpoint semicircle penetration");
    {
        BtPhysPointPair points[BT_PHYS_MAX_CONTACTS];
        int collided = 0;
        int count = bt_phys_narrowphase(BT_PHYS_SHAPE_CIRCLE, bt_v2(0.0f, 135.0f), 20.0f,
                                        0.0f, 0.0f, BT_PHYS_SHAPE_CAPSULE, center, 60.0f,
                                        440.0f, rotation, bt_v2zero(), 0, 1, 0, 0.0f, 0.0f,
                                        0, &collided, points);
        check(collided && count == 1, "narrowphase reports the side contact");
        check_near(bt_v2len(bt_v2sub(points[0].a, points[0].b)), 10.0f, 1e-2f,
                   "narrowphase side separation vector");
    }
    check(bt_phys_shape_overlap(bt_v2(-301.0f, 65.0f), 20.0f, 0.0f, 0.0f,
                                BT_PHYS_SHAPE_CIRCLE, center, 60.0f, 440.0f, rotation,
                                BT_PHYS_SHAPE_CAPSULE, &separation) == 0,
          "circle one pixel beyond endpoint is separated");
}

int main(void) {
    int brachio = find_kind("brachiosaurus"), foot = find_kind("brachiosaurus_foot");
    check(brachio >= 0 && foot >= 0, "both kinds exist");
    test_brachio_capsule_circle();

    printf("[1] extracted tables\n");
    {
        BT_CONST_PTR(BtBodyPhysics) geometry = &BT_PHYSICS[bt_geom_index(brachio)];
        check(geometry->body_shape && geometry->hurt_shape && geometry->hit_shape,
              "brachiosaurus body, hitbox and hurtbox are capsules");
        check_near(geometry->body_radius, 60.0f, 1e-4f, "body radius from brachiosaurus.tscn:41");
        check_near(geometry->body_height, 440.0f, 1e-4f, "body height from brachiosaurus.tscn:42");
        check_near(geometry->hit_height, 337.44f, 1e-4f, "hit height from brachiosaurus.tscn:50");
        check_near(geometry->body_rotation, 1.5708f, 1e-6f, "body rotation from brachiosaurus.tscn:298");
        check(BT_KIND_BRACHIO[brachio] >= 0 && BT_KIND_FOOT[foot] >= 0, "script rows present");
        check(BT_KIND_STATE_TIMER[brachio].mode == BT_STATE_TIMER_BRACHIO &&
              BT_KIND_STATE_TIMER[brachio].wait == 20.0f, "CheckStateTimer 20 s, brachiosaurus handler");
        BT_CONST_PTR(BtAttack) L = &BT_BRACHIO_ROWS[BT_KIND_BRACHIO[brachio]][0];
        check(L->beh == BT_BEH_SHOOT && L->nproj == 10 && L->use_transform_offset,
              "laser phase: ten shots from the (270, 75) offset");
        BT_CONST_PTR(BtAttack) C = &BT_BRACHIO_ROWS[BT_KIND_BRACHIO[brachio]][1];
        check(C->beh == BT_BEH_SPAWN && C->spawn_kind == foot && C->spawn_at_player &&
              C->spawn_player_radius == 200, "charging behaviour spawns a foot near the target");
        int zero = 1;
        for (int v = 0; v < 3; v++)
            zero &= BT_FOOT_ROWS[BT_KIND_FOOT[foot]][v].damage == 0.0f &&
                    BT_FOOT_ROWS[BT_KIND_FOOT[foot]][v].damage_grow == 0.0f;
        check(zero, "no landing behaviour is registered: projectile_damage 0");
        check(BT_MOV_ROOT[brachio].beh == BT_INITBEH_MOV_STAY_EDGES, "StayEdgesOfMap movement");
    }

    printf("[2] spawn: hidden, locked, the first frame drops a foot by the player\n");
    int b = 0;
    {
        reset_arena(71u);
        A.px = 600.0f; A.py = 500.0f;
        bt_spawn_kind_at(&A, b, brachio, 1200.0f, 600.0f, 0);
        A.e_hold_tick[b] = -1;
        check(bt_enemy_hidden(&A, b) && A.e_move_locked[b], "init(): hidden and _move_locked");
        check(A.e_cur_beh[b] == BT_BRACHIO_ROOT, "the root spawner is current");
        // spawning_attack_behavior.gd:55-62，entity_birth.gd:83-106。玩家离开落点，避免出生倒计时重置。
        step(1);
        check(A.n_pend_summons == 1 && A.pend_summons[0].kind == foot, "首帧请求生成腕龙足部");
        if (!A.n_pend_summons) return 1;
        float x = A.pend_summons[0].x, y = A.pend_summons[0].y;
        float dx = x - A.px, dy = y - A.py;
        check(dx * dx + dy * dy <= 200.0f * 200.0f, "生成请求位于玩家周围 200 像素内");
        A.px += 450.0f;
        int f = -1, t = 1;
        for (; t < 120 && f < 0; t++) { step(1); f = find_live(foot); }
        check(f >= 0, "a foot is born");
        if (f < 0) return 1;
        check(A.e_ft_mom[f] == b && A.e_ft_mom_uid[f] == bt_object_uid(&A, b), "dino_mom is the brachiosaurus");
        check(A.ex[f] == x && A.ey[f] == y, "玩家离开后在请求位置生成");
        check((A.e_edge_flags[b] & BT_EDGE_DISAPPEARING) != 0, "the fresh foot's _ready sent its mom away");
        float bx = A.ex[b];
        step(BT_EDGE_DISAPPEAR_FRAMES);
        check(A.ex[b] == bx + BT_EDGE_DISAPPEAR_DIST && !(A.e_edge_flags[b] & BT_EDGE_DISAPPEARING),
              "800 px rightwards (not spawned on the left), then idle");
        check(A.e_box[f] == (BT_EBOX_NO_BODY | BT_EBOX_NO_HIT | BT_EBOX_NO_DAMAGE) || A.e_ft_timer[f] <= 0.25,
              "chasing: no body, no hitbox, prevent_damage");
        check(A.phys.bodies[f].layer == 0u, "no body layer while the collision is disabled");
    }

    printf("[3] foot: chase, volley at 0.1 s, stomp and Hole at 0 s, despawn 1.5 s later\n");
    {
        reset_arena(72u);
        A.px = 1000.0f; A.py = 600.0f;
        bt_spawn_kind_at(&A, b, brachio, -415.0f, 600.0f, 0);
        A.e_hold_tick[b] = -1;
        A.e_br_flags[b] |= BT_BR_FIRST;
        int f = 1;
        bt_spawn_kind_at(&A, f, foot, 700.0f, 600.0f, 0);
        A.e_hold_tick[f] = -1;
        check(A.e_ft_mom[f] == b, "the foot found its mom");
        float x0 = A.ex[f];
        step(1);
        check(A.ex[f] - x0 >= BT_FOOT_FOLLOW_SPEED / 60.0f - 1e-3f, "move_toward adds at least 350/60 px");
        int frames = 1, volley_at = -1, stomp_at = -1, shots0 = live_shots();
        int hole0 = A.hole_n;
        while (frames < 400 && A.ealive[f]) {
            step(1);
            frames++;
            if (volley_at < 0 && live_shots() >= shots0 + 8) {
                volley_at = frames;
                int n = 0, one = 1;
                for (int i = 0; i < (int)A.pr_used; i++)
                    if (A.pralive[i] && (int)A.prsrc[i] == f) { n++; one &= A.prdmg[i] == 1.0f; }
                check(n == 8 && one, "eight shots, unregistered: the 1-damage floor");
            }
            if (stomp_at < 0 && A.e_ft_state[f] == BT_FOOT_STOMP) {
                stomp_at = frames;
                check(A.hole_n == hole0 + 1, "the stomp adds one Hole");
                check(bt_in_forbidden(&A, A.e_ft_fx[f], A.e_ft_fy[f]), "the foot stands in its own circle");
                check(A.e_box[f] == 0 && A.phys.bodies[f].layer != 0u, "body, hitbox and damage back on");
                check((int)A.phys.body_count == BT_MAX + 4 + (int)A.hole_n, "the Hole's body joins the world");
            }
        }
        check(volley_at >= 125 && volley_at <= 127, "the landing volley fires at timer <= 0.1 (frame 126)");
        check(stomp_at >= 131 && stomp_at <= 133, "the stomp lands at timer <= 0 (frame 132)");
        check(!A.ealive[f] && frames >= stomp_at + 89 && frames <= stomp_at + 91,
              "despawned when delay_after_shot runs out (90 frames)");
    }

    printf("[4] prevent_damage, then the hit forwarded to the mom\n");
    {
        reset_arena(73u);
        A.px = 1000.0f; A.py = 600.0f;
        bt_spawn_kind_at(&A, b, brachio, -415.0f, 600.0f, 0);
        int f = 1;
        bt_spawn_kind_at(&A, f, foot, 700.0f, 600.0f, 0);
        A.e_hold_tick[b] = -1; A.e_hold_tick[f] = -1;
        float fh = A.ehp[f], mh = A.ehp[b];
        BtRng r0 = A.rng;
        int k = 0;
        float got = bt_item_expl_hit_enemy(&A, f, 100.0f, 0, 1.5f, 0, 0, 0, 0, 0, 0, 1, &k, 0);
        check(got == 0.0f && A.ehp[f] == fh && A.ehp[b] == mh, "prevent_damage: nothing taken");
        check(A.rng.state == r0.state, "and nothing rolled");
        A.e_box[f] = 0;
        got = bt_item_expl_hit_enemy(&A, f, 100.0f, 0, 1.5f, 0, 0, 0, 0, 0, 0, 1, &k, 0);
        check(got > 0.0f && A.ehp[f] == fh - got, "the foot takes the hit");
        check(A.ehp[b] < mh && mh - A.ehp[b] >= got - 20.0f, "the mom takes the same value");
        bt_mark_enemy_dead(&A, b, 1, 0);
        check(bt_foot_mom(&A, f) < 0, "a dead mom is no longer valid");
        step(1);
        check(!A.ealive[f], "and the foot despawns");
    }

    printf("[5] the edge point nearest the target, and the appear / leave Tweens\n");
    {
        reset_arena(74u);
        bt_spawn_kind_at(&A, b, brachio, 1000.0f, 600.0f, 0);
        float lx = bt_mov_min_x(brachio) + BT_EDGE_BORDER_OFFSET;
        float rx = bt_mov_max_x(&A, brachio) - BT_EDGE_BORDER_OFFSET;
        float x, y;
        A.px = 500.0f; A.py = 30.0f;
        int left = bt_brachio_edge_near_player(&A, b, &x, &y);
        check(left && x == lx && y == bt_mov_min_y(brachio) + BT_EDGE_CORNER_MARGIN, "left, y kept off the corner");
        A.px = 1500.0f; A.py = 700.0f;
        left = bt_brachio_edge_near_player(&A, b, &x, &y);
        check(!left && x == rx && y == 700.0f, "right edge");
        bt_brachio_move_to_new_edge(&A, b);
        check(A.ex[b] == rx + BT_EDGE_APPEAR_DIST && (A.e_edge_flags[b] & BT_EDGE_APPEARING),
              "jumps appear_distance outside, appearing");
        for (int t = 1; t < BT_EDGE_APPEAR_FRAMES; t++) bt_brachio_tween_step(&A, b);
        check(!(A.e_edge_flags[b] & BT_EDGE_AT_EDGE), "still tweening one step short");
        /* enemy_motion.gd 的 edge 场景在第 45 帧到达边界，第 46 帧结束补间。 */
        check_near(A.ex[b], rx, 1e-2f, "linear");
        bt_brachio_tween_step(&A, b);
        check(A.ex[b] == rx && A.ey[b] == 700.0f && (A.e_edge_flags[b] & BT_EDGE_AT_EDGE) &&
              !(A.e_edge_flags[b] & BT_EDGE_APPEARING), "_on_tween_finished at the edge");
        A.px = 300.0f;
        bt_brachio_move_to_new_edge(&A, b);
        check((A.e_edge_flags[b] & BT_EDGE_RESPAWN) && (A.e_edge_flags[b] & BT_EDGE_DISAPPEARING),
              "at the edge it leaves first");
        for (int t = 0; t < BT_EDGE_DISAPPEAR_FRAMES; t++) bt_brachio_tween_step(&A, b);
        check(A.ex[b] == lx - BT_EDGE_APPEAR_DIST && (A.e_edge_flags[b] & BT_EDGE_APPEARING) &&
              (A.e_edge_flags[b] & BT_EDGE_LEFT), "gone right, should_respawn brings it in on the left");
    }

    printf("[6] on_state_changed 0: the laser phase; 1: pivots and _current_cd 75\n");
    {
        reset_arena(75u);
        A.px = 500.0f; A.py = 600.0f;
        bt_spawn_kind_at(&A, b, brachio, -415.0f, 600.0f, 0);
        A.e_hold_tick[b] = -1;
        A.e_br_flags[b] |= BT_BR_FIRST;
        int shots0 = live_shots();
        bt_brachio_state_changed(&A, b);
        check(A.e_cur_beh[b] == BT_BRACHIO_LASER && (A.e_br_flags[b] & BT_BR_LASER), "laser behaviour current");
        check(live_shots() == shots0 + 10, "and it shoots at once");
        check(A.e_br_state_n[b] == 1 && A.e_br_laser_cd[b] == BT_BRACHIO_LASER_CD0, "current_state 1, laser_cd 200");
        A.ewind[b] = 0;
        int feet = 0, forced = 0;
        for (int t = 0; t < 600; t++) {
            int before = live_shots();
            float cd = A.e_br_laser_cd[b];
            bt_brachio_script(&A, b, brachio);
            if (cd == 1.0f && live_shots() >= before + 10) forced++;
            feet += A.n_pend_summons;
            A.n_pend_summons = 0;
        }
        check(forced == 3, "a forced laser every 200 frames");
        check(feet == 1, "the charging spawner every third cycle");
        A.ewind[b] = 0;
        bt_brachio_state_changed(&A, b);
        int orb = 0;
        for (int i = 0; i < (int)A.pr_used; i++) orb += A.pralive[i] && A.prshape[i] == BT_SHAPE_ORBIT;
        check(orb == 16, "the pivots scene's sixteen bullets");
        check(A.eatk[b] == 75.0f && !(A.e_br_flags[b] & BT_BR_LASER), "_current_cd 75, laser phase over");
    }

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
