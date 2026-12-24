/* Brotato Bull/Danger-5 numerical core - device-portable.
 *
 * This is the ONLY implementation of the simulation. The host wrapper in
 * brotato.h, the CUDA kernels and the Metal kernels all include this header and
 * call these functions on the shared BtState (see brotato_state.h). Nothing
 * here allocates, touches the filesystem, or uses libc: BtState is passed by
 * pointer, observations are written into a caller-provided array, and reset
 * loops replace memset.
 *
 * SOURCE STATUS (brotato_recovered v1.1.14.6 + brotato_abyss):
 *   source-exact: arena 2048x1536, cap 100 + kill-excess (no loot), player
 *   base 10 + Bull 20 = 30, enemy stat scaling on (wave-1) with round(),
 *   absolute speed jitter (unit.gd:81), all D0..D5 wave groups + repeating
 *   acceleration/chance/placement (wave_group_data.gd, entity_spawner.gd),
 *   entity_spawner.gd category queues (pop_back LIFO, SPAWN_DELAY 3-frame drain,
 *   QUEUE_LIMIT flood rule) + entity_birth.gd 60-frame birth countdown with the
 *   player-overlap restart, elite/horde schedule (waves 11-12/14-15/17-18, 40%
 *   horde, per-zone rosters), boss HP factors + HP/elapsed state transitions
 *   (boss.gd), explosion on ANY damage (player.gd:443) with radius 147.34 and
 *   damage 30 + 3*stat, item prices/rerolls (item_service.gd), XP=materials 1:1
 *   with curve (level+4)^2, item box = heal + deferred item, harvesting at wave
 *   end, DLC curse transform (dlc_1_data.gd:48-379) for every item branch whose
 *   target this core simulates, stat ids 0..18 (0..12 + curse + the five source
 *   upgrade stats), weapon/burning scaling from BT_ITEM_SCALING, PhysicsMath
 *   knockback, GodotPhysics contact solver (brotato_physics.h), and the
 *   structure/pet lifecycle: items only REGISTER their StructureEffect/
 *   TurretEffect/BuilderTurretEffect (Keys.structures_hash) and PetEffect
 *   (Keys.stat_pets_hash) instances, and _on_StructureTimer_timeout (1 Hz
 *   main.tscn StructureTimer, per-wave _base_*_spawned flags, MAX_STRUCTURES
 *   100 eviction, EntityService._restrict_turret_count ordering,
 *   WeaponService.apply_structure_attack_speed_effects cadence) queues
 *   spawn_cooldown-copies into the structure/pet queues that the same 3-frame
 *   poll drains into 60-frame EntityBirths. Every curse-transformed summon
 *   field is carried per owned instance (spawn_cooldown, boost_zone_scale,
 *   double_chance, revive_duration, health_boost). Structure/pet damage applies
 *   the source's percent-damage bonus at spawn (structure_percent_damage IN
 *   PLACE OF stat_percent_damage for a structure, on top of it for a
 *   structure-pet) plus the exploding_dmg_bonus of a row whose nested effects[]
 *   holds an ExplodingEffect, the range add is structure_range for a structure
 *   (stat_range for a ranged pet, half of it for a melee pet, all clamped to
 *   MIN_RANGE 25), structures take the player's stat_crit_chance only while
 *   structures_can_crit is owned and every pet/structure shot rolls crit per
 *   target hit before armor, the dlc_1_data.gd:71-97 curse branch order is exact
 *   (spawn_cooldown / weapon stats / nested BurningEffect scaling / own
 *   cooldown), a structure's or pet's own burning_data (turret_flame,
 *   Blazemander) rides its shots and burns the enemy hit on the unit.tscn
 *   BurningTimer cadence (0.5 s scaled by the reduce/increase buckets, one
 *   damage tick per timeout), and the Bull explosion's multiplier is
 *   stat_percent_damage + explosion_damage (weapon_service.gd:245-249,281-286).
 *
 * TARGET: one fully-unlocked, weaponless Bull at Danger 5, campaign or Abyss,
 * through wave 20. Shop actions buy slots 0..3, reroll (4), or leave (8);
 * recycling, locking, stealing, other characters, endless and coop are outside
 * that action/run contract.
 *
 * Enemy projectiles retain their source shapes and lifetime windows. Neutrals
 * have a separate geometry domain, hit-count death rules and tree-turret events.
 * Pets have their source movement/zones and an independent contact world.
 * Loot keeps its push-back/idle/attraction lifecycle; item explosions retain a
 * deferred, hit-once collision window. Effect consumers include temporal stats,
 * burning-kill thresholds/caps, enemy modifiers and consumed shop replacements.
 *
 * RNG: independent global and Utils PCG streams. Global rand_range preserves
 * the pinned engine's binary64 arithmetic (integer emulation on Metal).
 * Matching primitives does not establish whole-game seeded replay agreement:
 * draw ordering, source engine contact ordering and native transcendental
 * rounding remain separate differential checks. Do not claim transfer parity
 * from CPU/Metal agreement alone.
 *
 * ADDRESS SPACES: BtState lives in a device buffer (BT_DEVICE). The physics
 * world is a member of it; a backend that embeds the world this way must NOT
 * define BT_AS_WORLD/BT_AS_PAIRS (the enclosing object already carries the
 * address space).
 */
#pragma once

#include "brotato_state.h"
#include "brotato_terrain.h"

/* Implementation-capacity (port bound) status: see brotato_capacity.h.  Included
 * here, right after BtState is complete, so every later header in this TU (item
 * explosions, weapon projectiles, ...) can record a loss with BT_CAP_LATCH. */
#include "brotato_capacity.h"
#include "brotato_enemy_pool.h"
/* The structure/pet half of the same source pool: a per-scene LIFO over the
 * s->pet_* slot table (bt_spawn_summon_row / bt_enforce_structure_cap /
 * bt_clear_wave_summons / the landmine death / bt_core_step's pool tick). */
#include "brotato_structure_pool.h"
/* ---------------------------------------------------------------------------
 * Generated-op-list completion: scene-script `_init` repeats and the
 * non-behavior child `_ready` draws.
 *
 * Godot's GDScript constructor runs an Enemy-derived class chain's member
 * initializers once per SCRIPT LEVEL, so a kind whose scene root overrides the
 * script draws enemy.gd:25's `rand_range(1, 3)` once per level: a bare scene
 * (baby_alien.tscn: no script) once, a scripted kind (pursuer.tscn ->
 * enemy.tscn) twice, and a boss scene (kind.tscn -> boss.tscn -> enemy.tscn)
 * three times.  The generated op list carries that initializer exactly once
 * (the BT_INITSITE_MEMBER row of every fresh op span), so the extra repeats
 * are replayed by bt_enemy_init_scene_extra below, which the fresh branch of
 * bt_enemy_init_run calls in the member row's place (the LAST repeat wins the
 * stored value, exactly as the source's last constructor level does).
 *
 * A scene can also hold plain children whose own scripts draw while the node
 * tree enters it (`_ready`).  Those are not movement/attack behaviors, so the
 * generated list has no row for them: predator.tscn's `Pivot` carries nine
 * EnemyProjectileRotating children, each rolling
 * `rand_range(min_target_distance, max_target_distance)` in
 * EnemyProjectile._ready -> shoot (enemy_projectile.gd:5-6,
 * enemy_projectile_rotating.gd:11-14), and pivot.gd's `_ready` spends one
 * `Utils.get_rand_element([-1, 1])`; all ten draws land between the boss's
 * attack-behavior `_ready` cooldowns and its `Unit.init` speed jitter.
 * BT_KIND_SCENE_READY + BT_KIND_SCENE_READY_N replay them in that order.
 *
 * BT_KIND_INIT_REPEAT, BT_KIND_SCENE_READY, BT_KIND_SCENE_READY_FIRST and
 * BT_KIND_SCENE_READY_N are generated into brotato_waves.h by
 * extract_gameplay.py (kind_init_repeat / kind_scene_ready): the repeat count
 * walks BT_KIND_SCENE's root `instance=` chain down to enemy.tscn counting root
 * `script` overrides, and the scene-ready rows list the EnemyProjectileRotating
 * and Pivot children of each kind in bottom-up `_ready` order.
 * ------------------------------------------------------------------------- */
/* Replay one `_init` or `_ready` row's draws: `member` repeats a member-bound
 * rand_range, `speed` (the fresh Unit.init jitter row) runs the kind's scene
 * child draws first, exactly where the post-order `_ready` walk puts them. */
BT_HD static void bt_enemy_init_scene_extra(BT_DEVICE BtState* s, int slot, int kind,
        unsigned char site, unsigned char dest, unsigned char state,
        bt_u64 lo, bt_u64 hi) {
    if (site == (unsigned char)BT_INITSITE_MEMBER && state == (unsigned char)BT_INIT_ROOT_STATE) {
        for (int q = (int)BT_KIND_INIT_REPEAT[kind]; q > 0; q--)
            (void)bt_rng_global_range_bits(&s->rng, lo, hi);
    } else if (site == (unsigned char)BT_INITSITE_SPEED && dest == (unsigned char)BT_INITDEST_SPEED_RAND) {
        int first = (int)BT_KIND_SCENE_READY_FIRST[kind];
        int n = (int)BT_KIND_SCENE_READY_N[kind];
        for (int q = first; q < first + n; q++) {
            float op = BT_KIND_SCENE_READY[q][0];
            if (op == 0.0f) { (void)bt_rng_global_range_float(&s->rng, BT_KIND_SCENE_READY[q][1],
                                                             BT_KIND_SCENE_READY[q][2]);
                continue; }
            /* pivot.gd:11 / giant.gd:8: get_rand_element([-1, 1]) */
            int pick = (int)bt_rng_bounded(&s->rng, (unsigned int)BT_KIND_SCENE_READY[q][1]);
            int piv = (int)BT_KIND_SCENE_READY[q][3];
            for (int k = 0; k < (int)BT_KIND_ORBIT_N[kind]; k++)
                if (piv == BT_PIVOT_ALL || piv == k) s->e_pivot_dir[slot][k] = (signed char)(pick ? 1 : -1);
        }
    }
}

#include "brotato_enemy_init.h"
#include "brotato_birth_audio.h"
#include "brotato_player_visual.h"
#include "brotato_combat_audio.h"
/* Endless-mode run-level scaling helpers (bt_endless_*).  Needs only
 * brotato_state.h / brotato_waves.h + a forward decl of bt_loot_endless_factor,
 * so it is safe to pull in before the body (bt_spawn_wave_extras / bt_enter_wave
 * / the wave-end continuation hook use it). */
#include "brotato_endless.h"

#if defined(__METAL_VERSION__)
#include <metal_stdlib>
using namespace metal;
/* MSL `precise::` overloads are the correctly-rounded ones (Metal's default
 * sqrt/sin/cos/atan2 are not bit-comparable with libm). Match
 * brotato_physics_math.h's BT_SQRTF (metal::precise::sqrt). */
#define bt_sqrtf(x)    metal::precise::sqrt(x)
#define bt_fabsf(x)    fabs(x)
#define bt_roundf(x)   metal::precise::round(x)
#define bt_ceilf(x)    metal::precise::ceil(x)
#define bt_floorf(x)   metal::precise::floor(x)
#define bt_atan2f(y, x) metal::precise::atan2((y), (x))
#define bt_cosf(x)     metal::precise::cos(x)
#define bt_sinf(x)     metal::precise::sin(x)
#define bt_fmodf(x, y) metal::fmod((x), (y))
#elif defined(__CUDACC__) || defined(__CUDA_ARCH__) || defined(BT_CUDA)
#include <math.h>
/* Included in BOTH passes, not just the device one: brotato_math_cuda.h defines
 * its tables as `static __device__ const` in the device pass, and cudafe1's
 * entity-registration stub (cudafe1.stub.c) references those symbols from the
 * host pass, which otherwise has no declaration to shadow
 * ("'::bt_mc_sincos_table' has not been declared"). The header's host branch
 * defines the same symbols as plain host consts. */
#include "brotato_math_cuda.h"
#if defined(__CUDA_ARCH__)
/* Device pass: the CUDA math library's sinf/cosf/atan2f are NOT bit-identical
 * to the host libm the CPU build links (glibc's sinf is the __sinf_fma variant,
 * 0.5607 ulp worst case, so even a correctly rounded device sinf would differ
 * in 0.16% of arguments). brotato_math_cuda.h cargo-cults glibc's own
 * algorithms onto the device so that both passes produce the same bits, sqrtf
 * included (its non-NaN result is the same correctly rounded value either way,
 * but glibc and __fsqrt_rn disagree about the NaN bits); the remaining four are
 * exact operations and stay intrinsic. See that header for the measurements and
 * the verification. */
#define bt_sqrtf(x)    bt_mc_sqrtf(x)  /* correctly rounded + glibc's NaN rules */
#define bt_fabsf(x)    fabsf(x)        /* exact */
#define bt_roundf(x)   roundf(x)       /* exact (result always representable) */
#define bt_ceilf(x)    ceilf(x)        /* exact */
#define bt_floorf(x)   floorf(x)       /* exact */
#define bt_atan2f(y, x) bt_mc_atan2f((y), (x))
#define bt_cosf(x)     bt_mc_cosf(x)
#define bt_sinf(x)     bt_mc_sinf(x)
#define bt_fmodf(x, y) fmodf((x), (y))   /* exact */
#else
/* Host pass of a .cu: the same arithmetic the CPU build uses, so the host half
 * of a CPU-vs-CUDA comparison is the CPU environment's own arithmetic. */
#define bt_sqrtf(x)    sqrtf(x)
#define bt_fabsf(x)    fabsf(x)
#define bt_roundf(x)   roundf(x)
#define bt_ceilf(x)    ceilf(x)
#define bt_floorf(x)   floorf(x)
#define bt_atan2f(y, x) bt_mc_atan2f((y), (x))
#define bt_cosf(x)     cosf(x)
#define bt_sinf(x)     sinf(x)
#define bt_fmodf(x, y) fmodf((x), (y))   /* exact */
#endif
#else
#include <math.h>
/* atan2f is the portable CORE-MATH transcription on every backend: glibc only
 * adopted the correctly rounded atan2f in 2.43, so libm's result depends on the
 * host (Ubuntu 24.04's glibc 2.39 differs from it by 1 ulp in ~23% of
 * arguments) while the device pass always uses bt_mc_atan2f. */
#include "brotato_math_cuda.h"
#define bt_sqrtf(x)    sqrtf(x)
#define bt_fabsf(x)    fabsf(x)
#define bt_roundf(x)   roundf(x)
#define bt_ceilf(x)    ceilf(x)
#define bt_floorf(x)   floorf(x)
#define bt_atan2f(y, x) bt_mc_atan2f((y), (x))
#define bt_cosf(x)     cosf(x)
#define bt_sinf(x)     sinf(x)
#define bt_fmodf(x, y) fmodf((x), (y))   /* exact */
#endif

/* BT_HAS_F64 (FP64 availability: 0 on Metal, 1 elsewhere) is defined by
 * brotato_physics_math.h, the lowest-level numeric-switch header: BtState's
 * bt_decay_t edecay field width (brotato_state.h) depends on it, so it has to
 * exist before the struct.  Every guard below therefore also covers the
 * binary64 forms of the engine expressions this core transcribes. */

/* 8-way movement table; diagonals pre-normalised by 1/sqrt(2). */
BT_TABLE float BT_MOVE_X[BT_ACTIONS] = {0.0f, 0.0f, 0.70710678f, 1.0f, 0.70710678f, 0.0f, -0.70710678f, -1.0f, -0.70710678f};
BT_TABLE float BT_MOVE_Y[BT_ACTIONS] = {0.0f, -1.0f, -0.70710678f, 0.0f, 0.70710678f, 1.0f, 0.70710678f, 0.0f, -0.70710678f};

/* run_data.gd:30-48 primary_stats_list mapped to core stat ids, used by
 * "gain N random primary stats" effects (uniform pick over all 16). */
BT_TABLE unsigned char BT_PRIMARY_STATS[16] = {0, 2, 9, 10, 15, 8, 1, 17, 6, 5, 4, 16, 18, 7, 3, 12};

/* run_data.gd:1351-1358 get_armor_coef -- the PLAYER's damage taken multiplier
 * (player.gd:310-311 overrides unit.gd:502's flat subtraction), not a flat
 * subtraction.  Negative armor inverts the coefficient:
 *   p = 10 / (10 + |armor| / 1.5)
 *   if armor < 0: p = (1 - p) + 1        (more than 100% damage taken) */
BT_HD static double bt_armor_mult(float armor) {
    double p = 10.0 / (10.0 + (double)bt_fabsf(armor) / 1.5);
    if (armor < 0.0f) p = (1.0f - p) + 1.0f;
    return p;
}

/* run_data.gd:1364 get_hp_regeneration_timer. */
BT_HD static float bt_regen_period(float regen) {
    int whole = (int)regen;
    if (whole <= 0) return 99.0f;
    return (float)(5.0 / (1.0 + (whole - 1) / 2.25));
}

/* player.gd:565-573 get_iframes -- MIN_IFRAMES 0.2, MAX_IFRAMES 0.4, each
 * DIVIDED by max(1, RunData.get_endless_factor()) (the run's current wave), so
 * post-wave-20 endless shrinks the invincibility window with the endless
 * scaling.  get_endless_factor is 0 for waves <= nb_of_waves, so waves 1..20
 * keep the plain 0.2..0.4 clamp. */
BT_HD static double bt_loot_endless_factor(int wave);   /* brotato_loot.h */
BT_HD static short bt_character_next_level_xp_pct(unsigned short character);  /* brotato_character_runtime.h */
BT_HD static double bt_endless_factor_precise(int wave);
BT_HD static float bt_iframes(BT_DEVICE BtState* s, float dmg, float max_hp) {
    double ef = bt_endless_factor_precise(s->wave);
    if (ef < 1.0) ef = 1.0;
    double lo = 0.2 / ef;
    double hi = 0.4 / ef;
    double wait = ((double)dmg / max_hp * hi) / 0.15;
    return (float)(wait < lo ? lo : wait > hi ? hi : wait);
}

/* player.gd:438 `_invincibility_timer.start(get_iframes(dmg_taken))` -- the
 * Player's InvincibilityTimer, converted to the number of RUNNING states the
 * core must report.
 *
 * Godot's Timer holds `double time_left` (scene/main/timer.h:45) while its
 * internal physics notification subtracts the float32 physics delta
 * (scene/main/timer.cpp:65-78; SceneTree::physics_process_time is a float), and
 * that notification precedes this iteration's script callbacks.  In binary64 the
 * 0.2f window goes negative on the 12th decrement (0.2f - 11*BT_DT =
 * +1.6666660085320473e-02, the 12th = -7.4505805969238282e-09), whereas a
 * float32 accumulator stays positive (+1.1175871e-08) and would need a 13th --
 * so the value stored here is binary64-derived, not a float32 countdown.
 *
 * The trace oracle (migration/game/rl_trace.contact161_normal.jsonl, first
 * player damage on tick 278) reads the timer as running on ticks 278..288 (11
 * rows) and stopped from 289.  The core's state for tick N corresponds to the
 * game's sample one iteration after the damage (the deferred
 * hurt_area_entered_deferred runs in the MessageQueue flush, after this frame's
 * snapshots), so the count kept here is one less than the decrements until
 * time_left <= 0. Timer::is_stopped observes zero as stopped even though the
 * timeout signal waits for < 0 (timer.cpp:54,136-141). The distinction matters
 * for exact multiples of BT_DT. A tick count is exact in float32. */
BT_HD static float bt_iframe_frames(float wait_time) {
    double t = (double)wait_time;
    const double d = (double)BT_DT;
    int n = 0;
    while (t > 0.0 && n < 4096) { t -= d; n++; }
    return (float)(n > 1 ? n - 1 : n);
}

/* Godot's Timer (scene/main/timer.h:45 `double time_left`, timer.cpp:65-78
 * internal physics notification) subtracts the FLOAT32 physics delta from a
 * BINARY64 time_left and fires when it goes negative; a repeating timer then
 * does `time_left += wait_time`.  N = the number of decrements until that first
 * happens, i.e. the frame count the sim must run the countdown for.  A float32
 * seconds accumulator is one frame late for the scene wait_times in use
 * (measured: 61 ticks for 1.0 s and 241 for 4.0 s vs the engine's 60/240, and
 * the engine probe's autostart Timer with wait_time 1.0 fires at physics frame
 * 60), so the timers count FRAMES exactly like the invincibility Timer. */
BT_HD static float bt_timer_frames(float wait_time) {
    if (wait_time <= 0.0f) return 0.0f;
    double t = (double)wait_time;
    const double d = (double)BT_DT;
    int n = 0;
    while (t >= 0.0 && n < 65535) { t -= d; n++; }
    return (float)n;
}

BT_HD static void bt_zero_u8(BT_DEVICE unsigned char* p, int n) {
    for (int i = 0; i < n; i++) p[i] = 0;
}

/* Global GDScript rand_range evaluates its three-draw expression in binary64. */
BT_HD static float bt_rand_range(BT_DEVICE BtState* s, float lo, float hi) {
    return bt_rng_global_range_float(&s->rng, lo, hi);
}

/* utils.gd:397-403: only zero short-circuits; even certainty consumes a draw. */
BT_HD static int bt_chance(BT_DEVICE BtState* s, float chance) {
    return chance == 0.0f ? 0 : bt_math_randf(&s->rng) <= chance;
}

/* The same source helper where the CALLER builds the threshold as an integer
 * percent in GDScript binary64 (`Utils.get_chance_success(float(chance) / 100)`,
 * main.gd:254-260; `effect.value / 100.0`, unit.gd:292).  GDScript's floats are
 * binary64, so `randf() <= chance` compares the float32 draw against a binary64
 * quotient; dividing in float32 instead moves the threshold by up to 1 ulp and
 * flips the outcome when the draw lands exactly on it.  MSL has no FP64, so the
 * equivalence holds on every backend that reproduces the engine and the float32
 * form is the documented approximation there (BT_HAS_F64). */
BT_HD static int bt_chance_pct(BT_DEVICE BtState* s, int percent) {
    if (percent == 0) return 0;
    float r = bt_math_randf(&s->rng);
#if BT_HAS_F64
    return (double)r <= (double)percent / 100.0 ? 1 : 0;
#else
    return r <= (float)percent / 100.0f ? 1 : 0;
#endif
}

/* Unit stat table for a slot: BT_KINDS for enemies, BT_NEUTRALS for trees. */
BT_HD static BT_CONST_PTR(BtUnitKind) bt_kunit(BT_DEVICE BtState* s, int slot) {
    return s->eneutral[slot] ? &BT_NEUTRALS[s->ekind[slot]] : &BT_KINDS[s->ekind[slot]];
}

BT_HD static float bt_enemy_armor(BT_CONST_PTR(BtUnitKind) kind, int wave) {
    return bt_roundf(kind->armor + kind->armor_grow * (float)(wave - 1));
}

BT_HD static BT_CONST_PTR(BtBodyPhysics) bt_kgeom(BT_DEVICE BtState* s, int slot) {
    /* The per-slot row exists ONLY for a live self-boosted size: eboost_n > 0
     * means bt_egeom_refresh wrote this life's scaled row (it is zeroed by
     * every spawn and by bt_core_reset), and only the kinds whose scene sets
     * size_on_boost can ever have a scaled row.  Everything else -- neutral
     * trees, every other kind, and any slot that was never spawned this life
     * (fixtures that fill ekind/ealive by hand) -- resolves to the SAME
     * constant table row as before, so an uninitialised egeom entry can never
     * be read and the pointer identity of the kind rows is preserved. */
    if (!s->eneutral[slot] && s->eboost_n[slot] > 0 &&
        BT_KIND_SELFBOOST[s->ekind[slot]].size > 0.0f &&
        s->egeom_kind[slot] == s->ekind[slot] && s->egeom_n[slot] == s->eboost_n[slot])
        return &s->egeom[slot];
    return s->eneutral[slot] ? &BT_NEUTRAL_PHYSICS[s->ekind[slot]]
                            : &BT_PHYSICS[bt_geom_index(s->ekind[slot])];
}

/* pursuer.gd:75-83 set_size(p_size_boost): hitbox_scaling = size_boost * 0.25
 * is ADDED to the Collision (body), Hurtbox and Hitbox shape scales, so the
 * effective radii grow by (1 + 0.25 * size_on_boost * boosts_ever).  The
 * sprite's own scale/position are visual only.  Called at spawn and after every
 * self-boost; the kind's constant row is the base for every other kind. */
BT_HD static void bt_egeom_refresh(BT_DEVICE BtState* s, int slot) {
    BT_CONST_PTR(BtBodyPhysics) K = s->eneutral[slot]
        ? &BT_NEUTRAL_PHYSICS[s->ekind[slot]] : &BT_PHYSICS[bt_geom_index(s->ekind[slot])];
    float scale = 1.0f;
    if (!s->eneutral[slot] && BT_KIND_SELFBOOST[s->ekind[slot]].size > 0.0f)
        scale += 0.25f * BT_KIND_SELFBOOST[s->ekind[slot]].size * (float)s->eboost_n[slot];
    BtBodyPhysics R = *K;
    if (scale != 1.0f) {
        R.body_radius = K->body_radius * scale;
        R.body_height = K->body_height * scale;
        R.hurt_radius = K->hurt_radius * scale;
        R.hurt_height = K->hurt_height * scale;
        R.hit_radius = K->hit_radius * scale;
        R.hit_height = K->hit_height * scale;
    }
    s->egeom[slot] = R;
    s->egeom_kind[slot] = s->ekind[slot];
    s->egeom_n[slot] = s->eboost_n[slot];
}

BT_HD static void bt_pet_world_init(BT_DEVICE BtState* s);
/* defined later (brotato_enemy_motion.h); resets a spawned instance's movement
 * node state on a fresh spawn and Unit.bonus_speed on every spawn */
BT_HD static void bt_enemy_motion_spawn(BT_DEVICE BtState* s, int slot, int fresh);
BT_HD static void bt_anglerfish_spawn(BT_DEVICE BtState* s, int slot, int kind);
BT_HD static void bt_anglerfish_on_detected_player(BT_DEVICE BtState* s, int slot, int kind);
/* defined later (brotato_enemy_motion.h): links a freshly spawned iron_lung to
 * the stargazer whose source_spawner emitted it (stargazer.gd:46-54) */
BT_HD static void bt_enemy_motion_link_spawner(BT_DEVICE BtState* s, int spawned);
/* defined later (brotato_enemy_motion.h): the active MovementBehavior's vector,
 * read by the flying reaction volley's shoot_in_unit_direction */
BT_HD static BtVec2 bt_enemy_move(BT_DEVICE BtState* s, int slot);
/* defined later (brotato_enemy_lifecycle.h): the per-death linkage/release hook
 * and the per-frame lifecycle tick */
BT_HD static void bt_enemy_lifecycle_on_death(BT_DEVICE BtState* s, int slot);
BT_HD static float bt_enemy_death_gold_value(BT_DEVICE BtState* s, int slot, float base);

/* defined later; used by the wave-start bucket consumer */
BT_HD static void bt_core_stat_add(BT_DEVICE BtState* s, int id, float v);
/* defined later; temporary (TempStats) add/remove + re-derive the observable
 * stat fields from the raw/temp/link/gain layers */
BT_HD static void bt_core_stat_add_temp(BT_DEVICE BtState* s, int id, float v);
BT_HD static void bt_core_stat_sync(BT_DEVICE BtState* s);
BT_HD static void bt_core_stat_reset_temp(BT_DEVICE BtState* s);
/* defined later; deferred player LiveStats refresh + fresh-player reset
 * (player.gd:349-368 update_player_stats), used by bt_core_reset/bt_core_init */
BT_HD static void bt_player_stats_refresh(BT_DEVICE BtState* s);
BT_HD static void bt_player_stats_reset(BT_DEVICE BtState* s);
BT_HD static void bt_character_apply(BT_DEVICE BtState* s);
BT_HD static void bt_character_generation_apply(BT_DEVICE BtState* s);
BT_HD static void bt_character_query_links(BT_DEVICE BtState* s);
BT_HD static void bt_character_starting_apply(BT_DEVICE BtState* s);
BT_HD static void bt_recompute_links(BT_DEVICE BtState* s);
BT_HD static float bt_player_damage(BT_DEVICE BtState* s, double raw_dmg, int dodgeable,
                                    int attacker_slot, BT_THREAD float* reward);
BT_HD static void bt_reward_anchor_reset(BT_DEVICE BtState* s);
BT_HD static int bt_character_explode_on_hit(unsigned short character);
BT_HD static float bt_character_explode_chance(unsigned short character);
BT_HD static unsigned short bt_character_ban_group_mask(unsigned short character);
BT_HD static int bt_character_item_banned(unsigned short character, unsigned short item);
BT_HD static void bt_weapon_reset(BT_DEVICE BtState* s);
BT_HD static void bt_melee_reset(BT_DEVICE BtState* s);
BT_HD static void bt_ranged_reset(BT_DEVICE BtState* s);
BT_HD static void bt_wproj_reset(BT_DEVICE BtState* s);
BT_HD static void bt_wfx_reset(BT_DEVICE BtWeaponFxState* fx);
BT_HD static void bt_wfx_reset_wave(BT_DEVICE BtWeaponFxState* fx);
/* Wave boundary: a fresh game scene re-creates every player Weapon node, so each
 * copy gets a fresh wave-begin cooldown draw in slot order (brotato_weapon_
 * inventory.h dispatches bt_weapon_melee_wave_begin_slot / bt_ranged_wave_
 * begin_slot).  `player.gd reset_weapons_cd` has no caller in the recovered
 * sources and is not modelled. */
BT_HD static void bt_weapon_wave_begin(BT_DEVICE BtState* s);
BT_HD int bt_weapon_observe_append(BT_DEVICE BtState* s, BT_DEVICE float* o, int b);
/* defined later; wave start clears the structure/pet entities and restarts the
 * entity_spawner StructureTimer lifecycle flags */
BT_HD static void bt_clear_wave_summons(BT_DEVICE BtState* s);
BT_HD static void bt_clear_enemy_projectiles(BT_DEVICE BtState* s);
BT_HD static void bt_restrict_turret_count(BT_DEVICE BtState* s);
/* curse helpers (defined with the curse block, used earlier by pets/burning) */
BT_HD static float bt_curse_modifier(BT_DEVICE BtState* s);
BT_HD static int bt_curse_stat(float value, float mod);
BT_HD static float bt_curse_value_f(float value, int eff_sign, float mod, int override_sign, int overridden_sign);
/* meca_power boosts (brotato_weapon_meca.h, dlc_2_data.gd:1228-1252) */
BT_HD static float bt_meca_power_mod(int power);
BT_HD static int bt_meca_boost_damage(int damage, int power);
BT_HD static float bt_meca_boost_crit(float crit_damage, int power);
/* evolution puddles (brotato_puddles.h) */
BT_HD static void bt_puddle_reset(BT_DEVICE BtState* s);
BT_HD static void bt_puddle_projectile(BT_DEVICE BtState* s, int i);
BT_HD static void bt_puddle_enemy_spawn(BT_DEVICE BtState* s, int slot, int small);
BT_HD static void bt_puddle_step(BT_DEVICE BtState* s, BT_THREAD float* r);
BT_HD static void bt_item_fire_puddle_reset(BT_DEVICE BtState* s);
BT_HD static void bt_item_fire_puddle_step(BT_DEVICE BtState* s);
BT_HD static void bt_item_fire_puddle_spawn(BT_DEVICE BtState* s, float x, float y,
                                            unsigned short burning_row, float scale_x,
                                            float scale_y);
/* stats with no core stat id: scalar_effect buckets under their emitted keys
 * (defined with the summon/burning block, used earlier by bt_explode) */
BT_HD static float bt_structure_percent_damage(BT_DEVICE BtState* s);
BT_HD static float bt_structure_range(BT_DEVICE BtState* s);
BT_HD static float bt_explosion_damage(BT_DEVICE BtState* s);
BT_HD static int bt_structures_can_crit(BT_DEVICE BtState* s);
/* brotato_scalar_events.h consumers (included by this header after
 * brotato_progression.h, before bt_core_step; ScalarEvents owns them and
 * bt_explode uses them instead of duplicating the math) */
BT_HD static float bt_scalar_explosion_damage_mult(BT_DEVICE BtState* s);
BT_HD static void bt_drain_death_events(BT_DEVICE BtState* s);
BT_HD static void bt_scalar_bucket_register(BT_DEVICE BtState* s, int row, int value, int modifier);
BT_HD static int bt_scalar_gold_spawn_attract(BT_DEVICE BtState* s);
/* brotato_scalar_events.h is included AFTER brotato_pet_motion.h, which reads
 * the player's pickup_range scaled attract radius for its pet-owned gold. */
BT_HD static float bt_scalar_attract_radius(BT_DEVICE BtState* s);
BT_HD static void bt_loot_attract_on_damage(BT_DEVICE BtState* s);
BT_HD static void bt_scalar_on_dodge(BT_DEVICE BtState* s, int enemy_slot);
BT_HD static int bt_apply_atk_spd_mod_cd(int base_cd, float mod);
BT_HD static int bt_apply_structure_attack_speed(BT_DEVICE BtState* s, int base_cooldown);
BT_HD static int bt_scaling_damage(BT_DEVICE BtState* s, int damage, unsigned short first,
                                    unsigned short count, float mod, int is_pet);
BT_HD static void bt_row_variant_add(BT_DEVICE BtState* s, int row, int value, int value2);
BT_HD static float bt_row_sum_v(BT_DEVICE BtState* s, int row, BT_CONST_PTR(BtItemEff) E);
BT_HD static float bt_row_max_v2(BT_DEVICE BtState* s, int row, BT_CONST_PTR(BtItemEff) E);
BT_HD static int bt_row_dominant(BT_DEVICE BtState* s, int row, BT_CONST_PTR(BtItemEff) E, BT_THREAD int* v2_out);
BT_HD static int bt_row_owned(BT_DEVICE BtState* s, int row);
BT_HD static int bt_row_get(BT_DEVICE BtState* s, int row, BT_CONST_PTR(BtItemEff) E, int i,
                            BT_THREAD int* value, BT_THREAD int* value2);

BT_HD static double bt_loot_item_chance(BT_DEVICE BtState* s, BT_CONST_PTR(BtUnitKind) K,
                                      int items_spawned_this_wave, int wave);
BT_HD static int bt_loot_consumable_for_tier(BT_DEVICE BtState* s, int tier);
BT_HD static int bt_loot_roll_consumable(BT_DEVICE BtState* s, BT_CONST_PTR(BtUnitKind) K,
                                        double item_chance, int is_boss, int wave);
BT_HD static int bt_loot_counts_toward_wave(int kind);
BT_HD static int bt_loot_gold_drop(BT_DEVICE BtState* s, BT_CONST_PTR(BtUnitKind) K,
                                  int neutral, int wave, int horde);
BT_HD static double bt_loot_gold_value(BT_DEVICE BtState* s, int neutral, float base_value);
BT_HD static int bt_loot_gold_spread(BT_CONST_PTR(BtUnitKind) K, float value);
BT_HD static void bt_loot_item_place(BT_DEVICE float* arc, float dest_x, float dest_y);
BT_HD static void bt_loot_consumable_arc(BT_DEVICE BtState* s, float x, float y,
                                        int gold_spread, BT_DEVICE float* arc);
BT_HD static int bt_loot_item_step(BT_DEVICE float* x, BT_DEVICE float* y, BT_DEVICE float* arc,
                                   BT_DEVICE unsigned char* attracted, int attractor_dead,
                                   float tx, float ty, float delta);
BT_HD static void bt_loot_spawn_gold(BT_DEVICE BtState* s, double value, float x, float y, int spread);
/* brotato_enemy_modifiers.h (EnemyModifiers slice, G1 + the enemy final-stat
 * factors). Forward-declared here so brotato_pet_motion.h -- included BEFORE
 * that header -- can apply the G1 multiplier in its own melee/hurt handlers. */
BT_HD static double bt_enemy_incoming_damage(BT_DEVICE BtState* s, int slot, double value);
BT_HD static int bt_weapon_class_bonus_cursed(BT_DEVICE BtState* s, int enemy_slot,
                                               unsigned short weapon_id);
/* brotato_enemy_hit_effects.h (EnemyHitEffects): the enemy_percent_damage_taken
 * lifecycle helpers bt_spawn_kind_at / bt_core_reset call before that header is
 * included (brotato_core.h pulls it in beside brotato_enemy_modifiers.h). */
BT_HD static void bt_enemy_hit_reset(BT_DEVICE BtState* s);
BT_HD static void bt_enemy_hit_respawn(BT_DEVICE BtState* s, int j);
BT_HD static double bt_enemy_final_damage(BT_DEVICE BtState* s, double from_value, float percent_modifier);
BT_HD static double bt_enemy_final_health(BT_DEVICE BtState* s, double from_value, float percent_modifier);
BT_HD static float bt_enemy_final_speed(BT_DEVICE BtState* s, float from_value, float percent_modifier);
BT_HD static float bt_enemy_slot_speed(BT_DEVICE BtState* s, int slot, float base, float modifier);
/* entity_spawner.gd:150-165 per-group-event perf cull (defined with the enemy
 * death machinery far below). */
BT_HD static void bt_mark_enemy_dead(BT_DEVICE BtState* s, int j, int allow_loot, int cleaning_up);
BT_HD static void bt_credit_kill(BT_DEVICE BtState* s, int j, int allow_loot);
BT_HD static void bt_orbit_spawn(BT_DEVICE BtState* s, int slot);
/* brachiosaurus.gd's current attack behaviour, and brachiosaurus_foot.gd's
 * State enum; a fresh foot calls its mom's move_away from _ready. */
#define BT_BRACHIO_ROOT  0   /* the root AttackBehavior (the foot spawner) */
#define BT_BRACHIO_LASER 1   /* LaserPhaseBehavior's Normal child */
#define BT_FOOT_CHASE  0
#define BT_FOOT_LOCKED 1
#define BT_FOOT_STOMP  2
BT_HD static void bt_brachio_move_away(BT_DEVICE BtState* s, int i);
/* brotato_enemy_motion.h is included after this point; the live enemy pass and
 * the kill path both need the movement target. */
BT_HD static int bt_enemy_force_target(BT_DEVICE BtState* s, int slot, BT_THREAD BtVec2* target);
/* brotato_enemy_curse.h (DLC cursed enemies); included after that header, but
 * bt_spawn_kind_at / bt_mark_enemy_dead / bt_enter_wave are defined above it.
 * bt_enemy_cursed is the published accessor the weapon kill hooks use. */
BT_HD static int bt_enemy_cursed(BT_DEVICE BtState* s, int slot);
BT_HD static void bt_enemy_curse_roll(BT_DEVICE BtState* s, int slot, int kind);
/* brotato_enemy_evolution.h, included after the curse slice. */
BT_HD static void bt_enemy_evo_roll(BT_DEVICE BtState* s, int slot, int kind, int inherited);
BT_HD static float bt_enemy_evo_gold_modifier(BT_DEVICE BtState* s, int slot);
BT_HD static void bt_evo_loot(BT_DEVICE BtState* s, int j, float x, float y, int gold_spread);
BT_HD static int bt_evo_dual(BT_DEVICE BtState* s);
BT_HD static float bt_enemy_curse_gold_value_mult(BT_DEVICE BtState* s, int slot);
/* brotato_item_explosions.h (included after the other slices): the shared
 * enemy-hit primitive and the position-based triggers. Forward-declared here
 * because bt_explode / bt_mark_enemy_dead / bt_enter_wave / bt_core_reset are
 * defined above the include. */
BT_HD static float bt_item_expl_hit_enemy(BT_DEVICE BtState* s, int j, double base, int is_crit,
                                          float crit_dmg, float burn_chance, float burn_dmg,
                                          float burn_dur, float proc_chance, float proc_dmg,
                                          int from_player_index, int has_from,
                                          BT_THREAD int* killed, BT_THREAD BtEnemyHitContext* ctx);
/* The CHARACTER's own explode_on_hit row, spawned into that same deferred pool
 * (items/characters/bull/bull_effect_4.tres).  Forward-declared because
 * bt_explode is defined above the include. */
BT_HD static int bt_item_expl_char_explode(BT_DEVICE BtState* s);
BT_HD static float bt_wfx_hit_bonus_pct(BT_DEVICE BtState* s, int slot,
        BT_CONST_PTR(unsigned short) rows, int count, int elemental, int burning);
/* brotato_weapon_effects.h: the burning-enemy COUNT source for
 * GainStatForEveryStat rows whose aux_key is BT_ISTR_BURNING_ENEMY
 * (fried_rice), consumed by bt_recompute_links below the include. */
BT_HD static int bt_wfx_burning_enemies(BT_DEVICE BtState* s);
BT_HD static float bt_wfx_burning_enemy_link_bonus(BT_DEVICE BtState* s, unsigned short row);
BT_HD static int bt_wfx_force_crit_when_burning(
        BT_CONST_PTR(unsigned short) rows, int count, int burning);
/* entity.gd:68-100: a killed node plays its 1.0 s death animation and only then
 * free_entity -> add_node_to_pool, so a neutral's node identity returns to its
 * kind's LIFO BT_POOL_DEATH_FRAMES frames after death -- the SAME ring cursor and
 * delay the enemy pool uses (bt_neutral_uid_step runs beside bt_enemy_pool_step).
 * A dying neutral owns its slot for this entire delay (entity.gd:68-100). */
BT_HD static void bt_neutral_uid_retire(BT_DEVICE BtState* s, int slot) {
    int nk = (int)s->ekind[slot];
    if (nk < BT_NNEUTRALS && s->ndly_count < BT_MAX) {
        int tail = (s->ndly_head + s->ndly_count) % BT_MAX;
        s->ndly_uid[tail] = s->e_object_uid[slot];
        s->ndly_kind[tail] = (unsigned char)nk;
        s->ndly_n[s->pool_pos]++;
        s->ndly_count++;
    } else if (nk < BT_NNEUTRALS) {
        s->object_uid_overflow = 1;
    }
    s->e_object_uid[slot] = 0u;
}
BT_HD static void bt_neutral_uid_step(BT_DEVICE BtState* s) {
    int r = s->pool_pos;
    for (int q = 0; q < (int)s->ndly_n[r]; q++) {
        int head = s->ndly_head;
        int nk = s->ndly_kind[head];
        if (s->neutral_uid_n[nk] < BT_MAX)
            s->neutral_uid_pool[nk][s->neutral_uid_n[nk]++] = s->ndly_uid[head];
        else s->object_uid_overflow = 1;
        s->ndly_head = (unsigned short)((head + 1) % BT_MAX);
        s->ndly_count--;
    }
    s->ndly_n[r] = 0;
}
BT_HD static int bt_enemy_charmed(BT_DEVICE BtState* s, int slot);
/* The per-wave source-object UID of the unit in `slot`, 1..BT_OBJECT_UID_MAX
 * (0 = no identity, object_uid_overflow set).  Use THIS as the
 * Hitbox.ignored_objects / hit-once-per-target key instead of e_instance: a fresh
 * boss/elite descriptor recycles its pool id but is a NEW node, a pooled enemy or
 * neutral respawn keeps its uid.  Key a per-projectile bitset of
 * ((BT_OBJECT_UID_MAX + 32) / 32) words by it. */
BT_HD static unsigned int bt_object_uid(BT_DEVICE BtState* s, int slot) {
    return s->e_object_uid[slot];
}
// area_2d_sw.h:70–80、rid.h:70–72，同帧回调按 RID 地址排序。用实例编号置换近似，保留游戏随机流。
BT_HD static unsigned int bt_physics_rid_rank(unsigned int uid, unsigned int salt) {
    unsigned int x = uid ^ salt;
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    return x ^ (x >> 16);
}
/* Mint one new uid, or 0 with object_uid_overflow when the per-wave space is
 * exhausted (never an aliased id and never a slot fallback). */
BT_HD static unsigned int bt_object_uid_mint(BT_DEVICE BtState* s) {
    if (s->object_uid_next >= (unsigned int)BT_OBJECT_UID_MAX) {
        s->object_uid_overflow = 1;
        return 0u;
    }
    return ++s->object_uid_next;
}
BT_HD static int bt_enemy_charm_absorb(BT_DEVICE BtState* s, int slot);
BT_HD static int bt_enemy_can_boost(BT_DEVICE BtState* s, int slot);
BT_HD static void bt_zone_remove(BT_DEVICE BtState* s, int b, int at, int count);
BT_HD static int bt_enemy_hits_enemies(BT_DEVICE BtState* s, int slot);
BT_HD static int bt_enemy_hurtbox_enabled(BT_DEVICE BtState* s, int slot);
BT_HD static unsigned int bt_enemy_body_layer(BT_DEVICE BtState* s, int slot);
BT_HD static unsigned int bt_enemy_body_mask(BT_DEVICE BtState* s, int slot);
BT_HD static int bt_enemy_boost_retargets(BT_DEVICE BtState* s, int slot);
BT_HD static unsigned int bt_enemy_boost_zone_mask(BT_DEVICE BtState* s, int slot);
BT_HD static int bt_enemy_lifecycle_charmed_by(BT_DEVICE BtState* s, int slot);
BT_HD static void bt_enemy_lifecycle_charm_spawn(BT_DEVICE BtState* s, int slot, int charmed_by);
BT_HD static void bt_enemy_lifecycle_charmed_boost(BT_DEVICE BtState* s, int buffer_slot);
BT_HD static void bt_enemy_lifecycle_heal_step(BT_DEVICE BtState* s);
BT_HD static float bt_enemy_lifecycle_charmed_bonus(BT_DEVICE BtState* s, int player_index);
BT_HD static void bt_item_expl_reset(BT_DEVICE BtState* s);
BT_HD static int bt_item_expl_on_key(BT_DEVICE BtState* s, unsigned short key, float x, float y);
BT_HD static int bt_item_expl_player_nb(BT_DEVICE BtState* s);
BT_HD static int bt_item_expl_player_hit(BT_DEVICE BtState* s, int nb_explosions);
BT_HD static void bt_temporal_bucket_register(BT_DEVICE BtState* s, int row, int nv, int mod_pct);
BT_HD static float bt_temporal_on_hit(BT_DEVICE BtState* s);
BT_HD static float bt_temporal_on_dodge(BT_DEVICE BtState* s);
BT_HD static void bt_temporal_apply_stats_next_wave(BT_DEVICE BtState* s);
BT_HD static float bt_temporal_scalar_effective(BT_DEVICE BtState* s, unsigned short key);
BT_HD static void bt_temporal_reset(BT_DEVICE BtState* s);

/* The run profile this simulator models: Danger 5 single-player campaign
 * (items/difficulties/5/difficulty_5.tres: danger_enemy_health +40,
 * danger_enemy_damage +40, double_boss = 1 via difficulty_5_effect_4).  It is
 * the default of BtState.difficulty (the RunData.current_difficulty parameter a
 * harness may override) and the switch the boss.gd:38-49 hp-factor chain reads:
 * the double_boss clause is live exactly while difficulty >= this value, so the
 * third (`difficulty <= 0`, DLC zone) clause is unreachable in a real D5 run
 * and reachable in a lower-difficulty DLC run. */
#define BT_RUN_DIFFICULTY 5

/* zone_service.gd:126-159 only redirects the resource. Difficulty and events
 * still follow RunData.current_wave. */
BT_HD static int bt_wave_resource_index(BT_DEVICE BtState* s) {
    if (s->wave > BT_WAVES) return bt_endless_base_wave_index(s->wave);
    if (s->wave <= 0) return 0;
    int mapped = s->time_shifter_wave_mapping[s->wave - 1];
    return (mapped ? mapped : s->wave) - 1;
}

/* wave duration, seconds (BT_ZONE_WAVE_DUR[zone][wave-1]).
 * zone_service.gd:41-49: every wave past the zone's authored 20 is generated
 * with `wave.wave_duration = 60` (BT_ENDLESS_DURATION). */
BT_HD static float bt_wave_duration(int zone, int wave) {
    int i = wave - 1;
    if (i >= BT_WAVES_MAX) return (float)BT_ENDLESS_DURATION;
    if (i < 0) i = 0;
    if (zone < 0) zone = 0;
    if (zone >= BT_ZONES) zone = BT_ZONES - 1;
    return (float)BT_ZONE_WAVE_DUR[zone][i];
}

/* item_service.gd:701 get_value -- wave-scaled list price. */
BT_HD static float bt_item_price(int wave, int base, float base_inflation) {
    float v = (float)base;
    float p = v + (float)wave + v * (float)wave * base_inflation;
    p = (float)(int)p;   /* item_service.gd:719 truncates, rather than rounds */
    return p < 1.0f ? 1.0f : p;
}

BT_HD static float bt_specific_items_price_pct(BT_DEVICE BtState* s, unsigned short key) {
    for (int i = 0; i < s->n_sip; i++)
        if (s->sip_key[i] == key) return (float)s->sip_val[i];
    return 0.0f;
}
BT_HD static long long bt_economy_value(BT_DEVICE BtState* s, int wave, double base,
                                   int affected, int weapon, double specific) {
    /* item_service.gd:1090-1097: truncate only after all binary64 factors. */
    int inflation = BT_DIFFICULTIES[s->difficulty].inflation_modifier;
    double rate = inflation > 0 ? (1.0 + inflation / 100.0) / 10.0 : 0.1;
    if (affected && weapon) base *= 1.0 + s->scalar_effect[BT_ISTR_WEAPONS_PRICE] / 100.0;
    double price = base + wave + base * wave * rate;
    if (affected) {
        price *= 1.0 + (s->scalar_effect[BT_ISTR_ITEMS_PRICE] + specific) / 100.0;
        price *= 1.0 + bt_endless_factor_precise(wave) / 5.0;
    }
    return price < 1.0 ? 1 : (long long)price;
}

BT_HD static int bt_economy_recycle(BT_DEVICE BtState* s, int base, int weapon) {
    if (base == 1) return 1;
    long long shop = bt_economy_value(s, s->wave, base, 1, weapon, 0);
    long long value = s->wave <= BT_WAVES ? shop : bt_economy_value(s, s->wave, base, 0, weapon, 0);
    double rate = 0.25 + s->scalar_effect[BT_ISTR_RECYCLING_GAINS] / 100.0;
    int result = (int)(value * (rate < 0.01 ? 0.01 : rate > 1 ? 1 : rate));
    return result < 1 ? 1 : result < shop ? result : shop;
}

BT_HD static double bt_shop_price_at(BT_DEVICE BtState* s, int wave, unsigned short item) {
    float specific = item == BT_ITEM_IDX_BAIT ? bt_specific_items_price_pct(s, BT_ISTR_ITEM_BAIT) : 0.0f;
    return bt_economy_value(s, wave, BT_ITEMS[item].price, 1, 0, specific);
}

BT_HD static double bt_shop_price(BT_DEVICE BtState* s, unsigned short item) {
    return bt_shop_price_at(s, (int)s->wave, item);
}

/* The observation's shop-slot PRICE (rl_obs.gd:1096-1123 + 580-594
 * shop_slot_features).  The bridge stores, per slot, the live ShopItem's
 * `value` -- the purchase price in the run's shop currency (shop_item.gd:132-140
 * divides the gold list price by 20 and ceils it under hp_shop) -- and falls
 * back to the plain BT_ITEMS[0].price (the table's BASE value, never
 * wave-scaled or currency-converted) for a slot with no live offer (an
 * un-offered/bought slot projects to item index 0 with live_price == -1).  An
 * offer that exists in this run's slot is priced by bt_wshop_price_units, the
 * SAME function the buy/recycle gate uses, so the observed flag can never
 * disagree with the action layer.  bt_wshop_price_units is defined in
 * brotato_weapon_shop.h (included further down this TU); declared here so the
 * observation block shares the one currency rule. */
BT_HD static double bt_wshop_price_units_at(BT_DEVICE BtState* s, int wave, int kind,
                                           unsigned short id);

/* One live slot's price: shop_item.gd:129-140 stores it when the offer's node
 * is created, at the wave `shop_price_wave[slot]` was stamped with (a carried
 * lock re-prices from its own entry's wave, shop_item.gd:244 +
 * base_shop.gd:439).  The wave-advancing GO frame still shows the open shop,
 * and that shop's prices are the STORED ones -- the reason the game keeps
 * `value`/`wave_value` on the node instead of recomputing them from
 * RunData.current_wave.  An unstamped slot (only reachable from a hand-built
 * state) falls back to the current wave. */
BT_HD static double bt_meca_offer_price(BT_DEVICE BtState* s, int wave, unsigned short id);
BT_HD static double bt_shop_slot_price(BT_DEVICE BtState* s, int slot) {
    if (slot < 0 || slot >= 4) return 0.0f;
    if (s->shop_kind[slot] == BT_SHOP_NONE) return 0.0f;
    int wave = (int)s->shop_price_wave[slot];
    if (wave <= 0) wave = (int)s->wave;
    /* shop_item.gd:271 _get_meca_weapon_markup */
    if (s->shop_kind[slot] == BT_SHOP_WEAPON && s->shop_meca[slot])
        return bt_meca_offer_price(s, wave, s->shop_id[slot]);
    return bt_wshop_price_units_at(s, wave, (int)s->shop_kind[slot], s->shop_id[slot]);
}

BT_HD static double bt_observe_shop_price(BT_DEVICE BtState* s, int slot) {
    int live = s->phase == 1 && (s->shop_available & (1u << slot)) != 0 &&
               s->shop_kind[slot] != BT_SHOP_NONE;
    if (live) return bt_shop_slot_price(s, slot);
    return (float)BT_ITEMS[0].price;
}

/* item_service.gd:726-730 get_reroll_price -- normal_price with factor 1, so
 * discounted == normal:
 *   delta = int(max(1.0, 0.4 * wave * sqrt(1 + endless_factor)))
 *   normal = int(wave * 0.75) + delta + delta * paid_reroll_count
 * The sqrt term is 1 for waves <= 20. */
BT_HD static long long bt_reroll_cost(int wave, int reroll_count) {
#if defined(__METAL_VERSION__)
    double d = 0.4 * wave * bt_sqrtf(1.0 + bt_endless_factor_precise(wave));
#else
    double d = 0.4 * wave * sqrt(1.0 + bt_endless_factor_precise(wave));
#endif
    long long delta = (long long)(d < 1.0f ? 1.0f : d);
    return (int)((float)wave * 0.75f) + delta + delta * reroll_count;
}

/* run_data.gd:767-772: need for the NEXT level = get_xp_needed(level+1) =
 * (3 + level + 1)^2 = (level + 4)^2. */
BT_HD static double bt_xp_needed(int level) {
    double n = 4.0 + level;
    return n * n;
}

/* run_data.gd:767-768 get_next_level_xp_needed:
 *   get_xp_needed(level+1) * (1.0 + next_level_xp_needed/100.0)
 * evaluated in binary64 (the source's `/100.0` and `1.0 + ...` are doubles).
 * `next_level_xp_needed` is a character effect only (Baby +130, Mutant -66,
 * Technomage +75; bt_character_next_level_xp_pct), so the threshold is a
 * FRACTIONAL bound for those profiles; a 0-pct profile keeps the integer curve
 * exactly. */
BT_HD static double bt_xp_needed_pct(unsigned short character, int level) {
    return bt_xp_needed(level) * (1.0 + bt_character_next_level_xp_pct(character) / 100.0);
}

/* --- kind classification (BT_KIND_CLASS: 0 enemy, 1 elite, 2 boss) --- */
BT_HD static int bt_kind_class(int kind) { return (int)BT_KIND_CLASS[kind]; }
BT_HD static int bt_loot_is_boss(int kind) { return bt_kind_class(kind) != 0; }
BT_HD static int bt_behavior(int kind) { return (int)BT_ATTACKS[kind].beh; }
BT_HD static int bt_kind_is_loot_alien(BT_DEVICE BtState* s, int kind) {
    for (int i = 0; i < (int)BT_ZONE_LOOT_GROUPS_N[s->zone]; i++) {
        BT_CONST_PTR(BtSpawnGroup) g = &BT_GROUPS[BT_ZONE_LOOT_GROUPS[s->zone][i]];
        for (int u = 0; u < (int)g->unit_count; u++)
            if ((int)BT_ZONE_UNIT(g->zone, g->unit_first + u)->index == kind) return 1;
    }
    return 0;
}

/* A non-stat effect row identifies its mechanic by either its key or its
 * custom_key -- extract_items.py stores the source hash in whichever field the
 * resource used (e.g. remove_speed / giant_crit_damage / bonus_damage_against_
 * targets_above_hp / hp_regen_bonus / gain_random_primary_stats_on_go_to_next_
 * wave land in `key`, while consumable_stats_while_max / decaying_stats_* /
 * gain_stats_on_reroll land in `custom_key`). Matching both keeps every
 * mechanic reachable (several were dead when only custom_key was checked). */
BT_HD static int bt_eff_is(BT_CONST_PTR(BtItemEff) E, unsigned short k) {
    return E->key == k || E->custom_key == k;
}

/* StatCapEffect.key is the *_cap stat name (utils.gd:469-484 get_capped_stat
 * maps stat_max_hp->hp_cap, stat_speed->speed_cap, stat_dodge->dodge_cap), not a
 * core stat id: map it. crit_chance_cap has no interned key (no item uses it). */
BT_HD static int bt_cap_key_to_stat(unsigned short k) {
    switch (k) {
    case BT_ISTR_HP_CAP: return 0;
    case BT_ISTR_SPEED_CAP: return 3;
    case BT_ISTR_DODGE_CAP: return 4;
    default: return 255;
    }
}

/* --- physics world setup --- */
/* MyTileMapLimits (global/my_tile_map_limits.gd) is ONE StaticBody2D placed at
 * (-64, -64) in main.tscn whose four CollisionShape2D children are positioned
 * with `global_position = center`.  The shape centre therefore lives in the
 * CHILD's transform, not the body's, and BodyPair2DSW::setup forms the contact
 * frame from `A.origin` plus the shape transform (`xform_Au * shape_transform`).
 * Storing the centre in `pos` with a zero `offset` is the same geometry but a
 * different decomposition, and it rounds differently in the A-local frame: the
 * engine converges a wall contact to x=2023.14880371 where the pos-only form
 * gives 2023.14892578 (measured, 8 frames from the identical starting state,
 * tests/test_brotato_physics_wall.cpp).  Keep the retail decomposition. */
BT_HD static void bt_phys_walls(BT_DEVICE BtState* s) {
    float W = bt_generation_map_width(s), H = bt_generation_map_height(s), D = 4.0f * BT_TILE;
    BtVec2 origin = bt_v2zero();
    BtVec2 centers[4];
    float hx[4], hy[4];
    int i;
    centers[0] = bt_v2(-D * 0.5f, H * 0.5f);
    centers[1] = bt_v2(W + D * 0.5f, H * 0.5f);
    centers[2] = bt_v2(W * 0.5f, -D * 0.5f);
    centers[3] = bt_v2(W * 0.5f, H + D * 0.5f);
    hx[0] = hx[1] = D * 0.5f;
    hy[0] = hy[1] = H * 0.5f + D;
    hx[2] = hx[3] = W * 0.5f + D;
    hy[2] = hy[3] = D * 0.5f;
    for (i = 0; i < 4; ++i) {
        s->phys.bodies[BT_MAX + i] = bt_phys_body_rect(centers[i], hx[i], hy[i], BT_LAYER_WALL, BT_MASK_WALL);
        s->phys.bodies[BT_MAX + i].pos = origin;
        s->phys.bodies[BT_MAX + i].offset = bt_v2sub(centers[i], origin);
    }
    s->phys.body_count = BT_MAX + 4;
}

/* --- spawn one unit into a slot --- */
/* brachiosaurus_foot.gd:27-64 _ready / respawn: shoot() arms the chase
 * (timer = chase_time + lock_time, CHASE, delay_after_shot, the release sprite
 * hidden) with the hitbox and the body collision disabled and prevent_damage
 * set.  A fresh node finds its dino_mom by name -- the first brachiosaurus
 * still in the tree -- and calls its move_away(); a pooled respawn keeps the
 * node member. */
BT_HD static void bt_foot_spawn(BT_DEVICE BtState* s, int slot, unsigned short instance, int fresh) {
    s->e_ft_state[slot] = BT_FOOT_CHASE;
    s->e_ft_flags[slot] = 0;
    s->e_ft_timer[slot] = BT_FOOT_CHASE_TIME + BT_FOOT_LOCK_TIME;
    s->e_ft_delay[slot] = BT_FOOT_DELAY_AFTER_SHOT;
    s->e_box[slot] = (unsigned char)(BT_EBOX_NO_BODY | BT_EBOX_NO_HIT | BT_EBOX_NO_DAMAGE);
    unsigned int uid = 0u;
    if (fresh || instance == (unsigned short)BT_POOL_NO_INST) {
        int best = -1;
        for (int j = bt_enemy_next(s, 0, 3); j < (int)s->e_used; j = bt_enemy_next(s, j + 1, 3))
            if (j != slot && !s->eneutral[j] && BT_KIND_BRACHIO[s->ekind[j]] >= 0 &&
                (best < 0 || s->e_act[j] < s->e_act[best])) best = j;
        if (best >= 0) uid = bt_object_uid(s, best);
        if (instance != (unsigned short)BT_POOL_NO_INST) s->pool_ft_mom_uid[instance] = uid;
    } else {
        uid = s->pool_ft_mom_uid[instance];
    }
    s->e_ft_mom[slot] = -1;
    s->e_ft_mom_uid[slot] = uid;
    if (uid != 0u)
        for (int j = bt_enemy_next(s, 0, 1); j < (int)s->e_used; j = bt_enemy_next(s, j + 1, 1))
            if (j != slot && !s->eneutral[j] && bt_object_uid(s, j) == uid) { s->e_ft_mom[slot] = (short)j; break; }
    if (fresh && s->e_ft_mom[slot] >= 0) bt_brachio_move_away(s, (int)s->e_ft_mom[slot]);
}

BT_HD static void bt_spawn_kind_at(BT_DEVICE BtState* s, int slot, int kind, float x, float y, int neutral) {
    BT_CONST_PTR(BtUnitKind) K = neutral ? &BT_NEUTRALS[kind] : &BT_KINDS[kind];
    float w1 = (float)(s->wave - 1);
    /* entity_service.gd:11-53 get_final_enemy_health / _damage
     * (brotato_enemy_modifiers.h): danger_factor * effects_factor (the
     * enemy_health / enemy_damage keys). stats.get_base_health is typed `-> int`
     * and truncates (health + hp_grow*(wave-1)) before the factor; get_base_damage
     * is a float and does not. */
    double hp = bt_enemy_final_health(s, (long long)(K->hp + K->hp_grow * w1), 0.0f);
    double dmg = bt_enemy_final_damage(s, K->dmg + K->dmg_grow * w1, 0.0f);
    float dmg_pct = 0.0f;
    int cls = neutral ? 0 : bt_kind_class(kind);
    if (cls != 0) {
        float bonus = s->scalar_effect[BT_ISTR_STRONGER_ELITES_ON_KILL] *
            (float)(s->elites_killed_this_run + s->bosses_killed_this_run);
        hp += bonus;
        dmg += bonus * 0.5f;
    }
    if (bt_kind_is_loot_alien(s, kind))
        hp += s->scalar_effect[BT_ISTR_STRONGER_LOOT_ALIENS_ON_KILL] *
              (float)s->loot_aliens_killed_this_run;
    if (cls != 0) {
        /* boss.gd:38-49 hp factors, in source order:
         *   if current_wave <= 8:                                       *0.5
         *   elif (sum_all_player_effects(double_boss_hash) > 0 and
         *         current_wave == nb_of_waves) or current_wave <= 12:   *0.75
         *   elif current_wave == nb_of_waves and current_difficulty <= 0
         *        and current_zone != 0:                               *0.9
         * double_boss is Items/difficulties/5/difficulty_5_effect_4, i.e. part
         * of the difficulty-5 effect set, so it is on exactly while
         * current_difficulty >= 5 (bt_core_init's default, the D5 profile this
         * core models).  With it off, a final wave past 12 takes no *0.75 and
         * the third clause applies in a DLC zone. */
        if (s->wave <= 8) hp = bt_roundf(hp * 0.5f);
        else if ((BT_DIFFICULTIES[s->difficulty].double_boss && s->wave == BT_WAVES) ||
                 s->wave <= 12) {
            hp = bt_roundf(hp * 0.75f);
            /* boss.gd:49-50 reset_damage_stat(-25) */
            if (s->wave <= 12) {
                dmg_pct = -25.0f;
                dmg = bt_enemy_final_damage(s, K->dmg + K->dmg_grow * w1, dmg_pct);
            }
        }
        else if (s->wave == BT_WAVES && s->difficulty <= 0 && s->zone != 0)
            hp = bt_roundf(hp * 0.9f);
    }
    if (hp < 1.0f) hp = 1.0f;
    if (!neutral && dmg < 1.0f) dmg = 1.0f;
    s->emax[slot] = hp; s->ehp[slot] = hp;
    s->edmg[slot] = dmg;
    s->e_dmg_pct[slot] = dmg_pct;
    s->ex[slot] = x; s->ey[slot] = y;
    s->ehx[slot] = x; s->ehy[slot] = y; /* newly placed Node/Area2D transform */
    int fresh = 0;
    unsigned short instance = neutral ? (unsigned short)BT_POOL_NO_INST :
        bt_enemy_pool_acquire(s, kind, &fresh);
    if (!neutral && instance == BT_POOL_NO_INST) return;
    s->e_instance[slot] = instance;
    s->e_dead_inst[slot] = (unsigned short)BT_POOL_NO_INST;
    /* Stable source-node identity (weapon_projectiles.h bt_wproj_eid): mint ONLY
     * when the scene instantiates a NEW node.  An ordinary pooled respawn keeps
     * the descriptor's uid, a fresh boss/elite descriptor mints a new one even
     * though the descriptor id is recycled, and the core's neutral domain is not
     * pooled (per-wave fresh nodes), so a neutral mints per spawn. */
    if (neutral) {
        /* the source's neutral pool: reuse the most recently retired node of this
         * neutral kind (entity_spawner.gd:346 LIFO), else instantiate a new node. */
        int nk = (kind >= 0 && kind < BT_NNEUTRALS) ? kind : -1;
        if (nk >= 0 && s->neutral_uid_n[nk] > 0)
            s->e_object_uid[slot] = s->neutral_uid_pool[nk][--s->neutral_uid_n[nk]];
        else
            s->e_object_uid[slot] = bt_object_uid_mint(s);
    } else {
        if (fresh) s->pool_object_uid[instance] = bt_object_uid_mint(s);
        s->e_object_uid[slot] = s->pool_object_uid[instance];
    }
    /* unit.gd:81: _speed_rand_value = rand_range(-r, +r) as int, then
     * get_final_enemy_speed rounds (speed + rand) * factor (unit.gd:113-126).
     * The jitter is retained (espeed_rand) because the source's buffer boost
     * recomputes the speed from stats.speed + that same per-unit value. */
    s->ekbx[slot] = 0.0f; s->ekby[slot] = 0.0f;
    s->ecd[slot] = 0.0f;
    /* the slot's previous occupant cannot be dying here (bt_reserve_slot skips a
     * dying slot), but a reset-path spawn may land on one: a node arriving in
     * the slot has no death animation of its own. */
    bt_enemy_set_dying(s, slot, 0);
    s->edpos[slot] = 0.0f; s->edspd[slot] = 0.0f;
    /* a spawn with no death animation yet: if it dies without a resolvable pool
     * ledger row (neutral trees), the unlock-Timer writer is a no-op anyway. */
    s->edidl[slot] = 1.0f;
    s->edvx[slot] = 0.0f; s->edvy[slot] = 0.0f;
    s->edkx[slot] = 0.0f; s->edky[slot] = 0.0f;
    s->edkbx[slot] = 0.0f; s->edkby[slot] = 0.0f;
    /* ... except for the ONE command a reused node still carries: Unit's
     * _integrate_forces_velocity member (unit.gd:149-155) survives the pooling,
     * so this spawn's first physics step -- the frame after the appearance,
     * where Physics2DServer's call_queries reads it back -- integrates
     * pool_lastvx/vy, the velocity frozen when the previous life's node was
     * parked.  The body itself is rebuilt at zero, so the appearance frame
     * itself does not move the newborn.  A FRESH node has no such member: its
     * new Body2DSW starts at zero velocity and its script member defaults to
     * zero, so both stay zero. */
    if (!fresh && instance != (unsigned short)BT_POOL_NO_INST) {
        s->edvx[slot] = s->pool_lastvx[instance];
        s->edvy[slot] = s->pool_lastvy[instance];
        s->e_cmdvx[slot] = s->pool_lastvx[instance];
        s->e_cmdvy[slot] = s->pool_lastvy[instance];
    } else {
        s->e_cmdvx[slot] = 0.0f; s->e_cmdvy[slot] = 0.0f;
    }
    s->e_cmd_factor[slot] = 1.0f;
    s->e_cmd_kbx[slot] = s->e_cmd_kby[slot] = 0.0f;
    s->epend_die[slot] = 0;
    s->eelite[slot] = (unsigned char)(cls == 0 ? 0 : (cls == 1 ? 1 : 2));
    s->ekind[slot] = (unsigned char)kind;
    s->eneutral[slot] = (unsigned char)(neutral ? 1 : 0);
    /* enemy.gd:24/227: source_spawner starts null (bt_spawn_kind_src writes the
     * real source + runs the link hook after this returns). */
    s->e_source[slot] = -1;
    s->ebeh[slot] = neutral ? 0 : (unsigned char)bt_behavior(kind);
    s->eatk[slot] = neutral ? 0.0f : (float)BT_ATTACKS[kind].initial_cd_f;   /* frames */
    s->echarge[slot] = 0.0f;
    s->erecover[slot] = 0;
    s->e_stuck_t[slot] = 0.0; s->e_stuck_ax[slot] = 0.0f; s->e_stuck_ay[slot] = 0.0f;
    s->e_jump_flags[slot] = 0; s->e_jump_t[slot] = 0.0;
    s->e_deflect[slot] = 0;   /* pachycephalosaurus.gd:26-28 respawn */
    s->e_death_shot[slot] = 1;   /* dimetrodon.gd:9,21 / pufferfish.gd:8,16 */
    s->e_death_cross_shot[slot] = 1;
    s->e_death_shot_delay[slot] = 0;
    s->e_death_shot_x[slot] = x; s->e_death_shot_y[slot] = y;
    s->e_lockshot_cd[slot] = 0.0f; s->e_lockshot_done[slot] = 0;
    s->e_change_phase_cd[slot] = 0.0f;
    s->e_lockshot_phase[slot] = 0;
    s->e_lockshot_extra_cd[slot] = 0.0f;
    if (!neutral) s->e_lockshot_extra_cd[slot] = BT_KIND_LOCKSHOT[kind].extra_initial_cd;
    if (!neutral) s->e_change_phase_cd[slot] = BT_KIND_LOCKSHOT[kind].change_initial_cd;
    s->e_finish_shot[slot] = 0;
    s->e_speed_event_long[slot] = 0;
    s->e_state_req[slot] = 0; s->e_move_locked[slot] = 0; s->e_cant_move[slot] = 0;
    s->e_box[slot] = 0;
    s->e_chg_frames[slot] = 0;
    s->e_acid_pud[slot] = -1;
    s->e_slow_hold[slot] = 0.0;
    if (!neutral && BT_KIND_TREX[kind] >= 0) {
        /* tyranosaurus.gd:5-10 member values; each extra behaviour's _ready
         * cooldown (max_cd_randomization 0) after its initial_cooldown */
        s->e_cur_beh[slot] = 0;
        for (int b = 1; b <= 2; b++) {
            BT_CONST_PTR(BtAttack) R = &BT_TREX_ROWS[BT_KIND_TREX[kind]][b == 1 ? 0 : 2];
            s->e_bank_cd[slot][b] = (float)R->cooldown_f + (float)R->initial_cd_f;
            s->e_bank_shots[slot][b] = 0;
            s->e_bank_rec[slot][b] = 0;
        }
        s->e_trex_change[slot] = BT_TREX_CHANGE_CD0;
        s->e_trex_last[slot] = BT_TREX_LAST_CD0;
        s->e_trex_lock[slot] = 0; s->e_trex_count[slot] = 0;
    }
    s->e_jump_timer[slot] = 0.0; s->e_land_timer[slot] = 0.0;   /* member defaults */
    s->echarge_dx[slot] = 0.0f; s->echarge_dy[slot] = 0.0f;
    s->echarge_spd[slot] = 0.0f;
    s->estate[slot] = !neutral && BT_NKIND_STATES[kind] > 0 ? BT_INIT_ROOT_STATE : 0;
    s->eelapsed[slot] = 0.0f;
    s->estate_timer[slot] = 0.0f;
    s->edecay[slot] = 0.0f;
    s->ebtimer[slot] = 0.0f;
    {
        /* buffer.gd's BoostTimer (initial_cd) and pursuer.gd's BoostTimer
         * (wait_time at autostart = the scene's wait_time on a FRESH node;
         * Pursuer.respawn:47 restarts it, i.e. time_left = boost_cooldown, which
         * is the same 1.0 s the campaign pursuer declares). */
        BT_CONST_PTR(BtSelfBoost) SB = &BT_KIND_SELFBOOST[kind];
        if (!neutral && SB->max_boosts > 0)
            s->ebtimer[slot] = bt_timer_frames(fresh ? SB->initial_cd : SB->cooldown);
        else if (!neutral && BT_KIND_BOOST[kind].radius > 0.0f)
            s->ebtimer[slot] = bt_timer_frames((float)BT_KIND_BOOST[kind].initial_cd);
    }
    s->enboost[slot] = 0;
    s->eflypend[slot] = 0;
    s->zone_n[slot] = s->zone_offset[slot] = 0;
    s->espawn_n[slot] = 0;
    s->eboosted[slot] = 0;
    s->elastspread[slot] = 0.0f;
    s->eshots[slot] = 0;
    s->ewind[slot] = 0;
    /* a unit spawns with a fresh `_burning` (unit.gd:56,618-646): a recycled
     * slot must not inherit the previous occupant's burning */
    s->crate_dig[slot] = 0;
    if (s->fire_pud_count)
        for (int q = 0; q < 40; q++) s->fire_pud_inside[q][slot >> 5] &= ~(1u << (slot & 31));
    s->eburn_spread[slot] = 0;
    s->eburn[slot] = 0.0f;
    s->eburndmg[slot] = 0.0f;
    /* the curse is per-life too (enemy_respawned re-rolls it): a recycled slot
     * must not inherit the previous occupant's cursed flag. */
    s->ecurse[slot] = 0;
    s->ehit[slot] = 0;
    /* a unit spawns with a fresh effect-behavior node set (Enemy.respawn ->
     * init_effect_behaviors), so the previous occupant's percent-damage-taken
     * debuff records and proc counts never carry over. */
    bt_enemy_hit_respawn(s, slot);
    if (neutral) {
        s->espeed_rand[slot] = (float)bt_rng_global_range_int(&s->rng,
            -(float)K->speed_rand, (float)K->speed_rand);
    } else {
        bt_enemy_init_run(s, slot, kind, instance, fresh);
        if (fresh) bt_orbit_spawn(s, slot);
        /* detect_evolution_attack_behavior.gd:11-14: a fresh node's first frame
         * runs the wrapper (force_evolution), so the variant's clock starts one
         * frame later; respawn() selects the variant directly. */
        if (fresh && BT_KIND_ATK_EVO[kind]) s->eatk[slot] += 1.0f;
        /* dimetrodon.gd:19-23 respawn -> JumpAttackBehavior.reset() (:42-62) */
        if (!fresh && BT_ATTACKS[kind].beh == BT_BEH_JUMP) {
            s->e_jump_timer[slot] = (double)BT_ATTACKS[kind].jump_cd;
            s->e_land_timer[slot] = (double)BT_ATTACKS[kind].landing_cd;
        }
        /* MovementBehavior node state (bt_mov_node targets / timers / detected
         * flag) is per pool instance: a fresh scene.instance() starts at the
         * member defaults, a pooled respawn() keeps it.  Unit.bonus_speed is
         * reset on every spawn (unit.gd:85). */
        bt_enemy_motion_spawn(s, slot, fresh);
        bt_anglerfish_spawn(s, slot, kind);
        /* brachiosaurus.gd member values; StayEdgesOfMap init() hides the
         * unit with its boxes off and sets _move_locked
         * (stay_edges_of_map_movement_behavior.gd:22-30).  The laser
         * behaviour waits with its _ready cooldown after initial_cooldown. */
        if (BT_KIND_BRACHIO[kind] >= 0) {
            BT_CONST_PTR(BtAttack) L = &BT_BRACHIO_ROWS[BT_KIND_BRACHIO[kind]][0];
            s->e_br_flags[slot] = 0; s->e_br_nb_move[slot] = 0; s->e_br_state_n[slot] = 0;
            s->e_br_laser_cd[slot] = BT_BRACHIO_LASER_CD0;
            s->e_edge_flags[slot] = 0;
            s->e_move_locked[slot] = 1;
            bt_enemy_hidden_bit(s, slot, 1);
            s->e_cur_beh[slot] = BT_BRACHIO_ROOT;
            s->e_bank_cd[slot][BT_BRACHIO_LASER] = (float)L->cooldown_f + (float)L->initial_cd_f;
            s->e_bank_shots[slot][BT_BRACHIO_LASER] = 0;
            s->e_bank_rec[slot][BT_BRACHIO_LASER] = 0;
        }
        if (BT_KIND_FOOT[kind] >= 0) bt_foot_spawn(s, slot, instance, fresh);
    }
    s->espd[slot] = bt_enemy_slot_speed(s, slot, (float)K->speed + s->espeed_rand[slot], 0.0f);
    bt_enemy_set_alive(s, slot, 1);
    s->e_act[slot] = s->e_act_next++;   /* entity_spawner.gd push_back order */
    s->e_hold_tick[slot] = s->ticks;
    s->ecount++;

    s->eboost_n[slot] = 0;
    s->mv_boost[slot] = 0;      /* Pursuer.respawn:46 movement_behavior_changed = false */
    s->egeom_kind[slot] = 0xFFu; s->egeom_n[slot] = 0xFFu;   /* invalidate the old row */
    bt_egeom_refresh(s, slot);
    BT_CONST_PTR(BtBodyPhysics) G = bt_kgeom(s, slot);
    s->emass[slot] = G->mass > 0.0f ? G->mass : 1.0f;
    s->phys.bodies[slot] = bt_phys_body_geometry(bt_v2(x, y), bt_v2(G->body_x, G->body_y),
                          G->body_shape ? BT_PHYS_SHAPE_CAPSULE : BT_PHYS_SHAPE_CIRCLE,
                          G->body_radius, G->body_height, G->body_rotation, s->emass[slot],
                          neutral ? 1u : bt_enemy_body_layer(s, slot),
                          neutral ? 2177u : bt_enemy_body_mask(s, slot), /* neutral.tscn root filters */
                          BT_PHYS_MODE_CHARACTER);
#ifdef BT_SPAWN_OBSERVER
    // entity_spawner.gd:440,450，桥接层在诅咒和进化回调前记录生成属性。
    BT_SPAWN_OBSERVER(s, slot);
#endif
    /* DLC cursed enemy (curse_scene_effect_behavior.gd:50-65): the source runs
     * this on the spawner's `enemy_respawned` signal -- emitted AFTER every
     * spawn draw of the node and after set_source/charm (neither draws), i.e.
     * exactly the end of this activation.  Neutrals never emit it.  A zero curse
     * stat makes bt_chance draw nothing, so the baseline RNG stream is intact. */
    if (!neutral) bt_enemy_curse_roll(s, slot, kind);
    /* evolution_scene_effect_behavior.gd:106-146 runs right after it. */
    if (!neutral) bt_enemy_evo_roll(s, slot, kind, (int)s->spawn_evo);
    else s->eevo[slot] = 0;
}

BT_HD static void bt_record_slot_loss(BT_DEVICE BtState* s, int elite) {
    s->entity_truncations++;
    if (elite) {
        s->elite_slot_pressure++;
        s->elite_slot_warnings++;
    } else {
        s->pool_cull_fallback++;
    }
    if (s->wave <= BT_ENTITY_EXACT_WAVE)
        BT_CAP_LATCH(s, elite ? BT_CAP_ELITE_SLOTS : BT_CAP_ENTITY_SLOTS);
}

/* entity_spawner.gd:161-174 runs only on group events. This is a separate
 * simulation bound, including a failed spawn with no evictable plain enemy. */
BT_HD static int bt_reserve_slot_kind(BT_DEVICE BtState* s, int kind, int neutral) {
    /* A dying slot still owns a node in the scene (the death animation is
     * playing), so it is NOT free: the game's spawn builds a new node, it never
     * repurposes the dying one. */
    for (int i = 0; i < BT_MAX; i++) if (!s->ealive[i] && s->edying[i] == 0) return i;
    bt_record_slot_loss(s, !neutral && bt_kind_class(kind) != 0);
    int pick = -1, n = 0;
    for (int i = bt_enemy_next(s, 0, 1); i < (int)s->e_used; i = bt_enemy_next(s, i + 1, 1)) {
        if (!s->ealive[i]) continue;
        if (s->eneutral[i] || bt_kind_class(s->ekind[i]) != 0) continue;
        n++;
        if (bt_rng_bounded(&s->rng, (unsigned int)n) == 0u) pick = i;
    }
    if (pick < 0) return -1;
    bt_credit_kill(s, pick, 0);
    return pick;
}

BT_HD static int bt_reserve_slot(BT_DEVICE BtState* s) {
    return bt_reserve_slot_kind(s, 0, 1);
}

/* Immediate activation primitives: place a unit of `kind` into a slot right now.
 * The queued lifecycle reaches these only through bt_birth_flush (spawn_entity),
 * but they stay public for tools/tests that need a live enemy without waiting
 * out the birth countdown. */
BT_HD static int bt_spawn_kind(BT_DEVICE BtState* s, int kind, float x, float y) {
    int slot = bt_reserve_slot_kind(s, kind, 0);
    if (slot < 0) return 0;
    bt_spawn_kind_at(s, slot, kind, x, y, 0);
    return s->ealive[slot] != 0;
}
/* entity_spawner.gd:344-437 spawn_entity(..., source): the ENEMY branch calls
 * set_source(source) (enemy.gd:351) and then emits enemy_respawned, which the
 * stargazer listens to (stargazer.gd:46-54).  Everything else matches
 * bt_spawn_kind. */
BT_HD static int bt_spawn_kind_src(BT_DEVICE BtState* s, int kind, float x, float y, int src,
                                   int charmed_by, int evo) {
    int slot = bt_reserve_slot_kind(s, kind, 0);
    if (slot < 0) return 0;
    s->spawn_evo = (unsigned char)evo;
    bt_spawn_kind_at(s, slot, kind, x, y, 0);
    s->spawn_evo = 0;
    if (!s->ealive[slot]) return 0;
    s->e_source[slot] = (short)src;
    bt_enemy_motion_link_spawner(s, slot);
    /* entity_spawner.gd:411-412: a child of a charmed enemy is charmed too. */
    bt_enemy_lifecycle_charm_spawn(s, slot, charmed_by);
    return 1;
}
BT_HD static int bt_spawn_neutral(BT_DEVICE BtState* s, int kind, float x, float y) {
    int slot = bt_reserve_slot_kind(s, kind, 1);
    if (slot < 0) return 0;
    bt_spawn_kind_at(s, slot, kind, x, y, 1);
    return 1;
}

/* --- placement (entity_spawner.gd + zone_service.gd) --- */
/* zone_service.gd:296-301 _limit_dist_to_edge: int(smaller_side * 0.2) above
 * the factor. */
BT_HD static float bt_limit_edge(BT_DEVICE BtState* s, float edge) {
    float smaller = bt_minf(bt_generation_map_width(s), bt_generation_map_height(s));
    if (edge / smaller > BT_DIST_TO_EDGE_MAX) return (float)(int)(smaller * BT_DIST_TO_EDGE_MAX);
    return edge;
}

/* zone_service.gd:83-88 */
BT_HD static int bt_in_forbidden(BT_DEVICE BtState* s, float x, float y) {
    for (int k = 0; k < (int)s->hole_n; k++) {
        float dx = x - s->hole_x[k], dy = y - s->hole_y[k];
        if (dx * dx + dy * dy <= BT_FORBID_R2) return 1;
    }
    return 0;
}

/* zone_service.gd:285-294: each circle in turn moves a point inside it to
 * radius + 8 along its own direction ((1, 0) at the centre). */
BT_HD static void bt_push_out_forbidden(BT_DEVICE BtState* s, BT_THREAD float* x, BT_THREAD float* y) {
    for (int k = 0; k < (int)s->hole_n; k++) {
        float dx = *x - s->hole_x[k], dy = *y - s->hole_y[k];
        float d2 = dx * dx + dy * dy;
        if (d2 > BT_FORBID_R2) continue;
        if (d2 < 0.001f) { dx = 1.0f; dy = 0.0f; d2 = 1.0f; }
        float l = bt_sqrtf(d2);
        *x = s->hole_x[k] + dx / l * (BT_FORBID_R + 8.0f);
        *y = s->hole_y[k] + dy / l * (BT_FORBID_R + 8.0f);
    }
}

/* zone_service.gd:59-80: the cells scan x-major from the zone origin; a cell is
 * valid while its centre lies outside every forbidden circle. */
BT_HD static void bt_rebuild_valid_cells(BT_DEVICE BtState* s) {
    int n = 0;
    for (int xi = 0; xi < bt_map_columns(s); xi++)
        for (int yi = 0; yi < bt_map_rows(s); yi++)
            if (!bt_in_forbidden(s, (float)xi * BT_SAMPLING_CELL + 0.5f * BT_SAMPLING_CELL,
                                 (float)yi * BT_SAMPLING_CELL + 0.5f * BT_SAMPLING_CELL)) n++;
    s->valid_cells_n = (unsigned short)n;
}

BT_HD static int bt_valid_cells_n(BT_DEVICE BtState* s) {
    return s->hole_n ? (int)s->valid_cells_n : bt_map_columns(s) * bt_map_rows(s);
}

/* _valid_cells[k]: the cell origin. */
BT_HD static void bt_valid_cell(BT_DEVICE BtState* s, int k, BT_THREAD float* cx, BT_THREAD float* cy) {
    if (!s->hole_n) {
        *cx = (float)(k / bt_map_rows(s)) * BT_SAMPLING_CELL;
        *cy = (float)(k % bt_map_rows(s)) * BT_SAMPLING_CELL;
        return;
    }
    int n = 0;
    for (int xi = 0; xi < bt_map_columns(s); xi++)
        for (int yi = 0; yi < bt_map_rows(s); yi++) {
            float x = (float)xi * BT_SAMPLING_CELL, y = (float)yi * BT_SAMPLING_CELL;
            if (bt_in_forbidden(s, x + 0.5f * BT_SAMPLING_CELL, y + 0.5f * BT_SAMPLING_CELL)) continue;
            if (n++ == k) { *cx = x; *cy = y; return; }
        }
    *cx = 0.0f; *cy = 0.0f;
}

/* zone_service.gd:202-225 get_rand_pos (v1.2): a uniform valid cell, accepted
 * with probability (its area inside the bounds) / 64^2, then up to 3 uniform
 * points in it that avoid the forbidden circles (else its centre).  Ten
 * rejected cells fall back to a uniform point pushed out of the circles.  With
 * no circles the result is uniform over the bounds; a call draws randi +
 * randf + 2 randf at least.  `edge` is the int parameter. */
BT_HD static unsigned int bt_rand_pos(BT_DEVICE BtState* s, float edge, BT_THREAD float* ox, BT_THREAD float* oy) {
    float width = bt_generation_map_width(s), height = bt_generation_map_height(s);
    float d = bt_limit_edge(s, (float)(int)edge);
    float bx0 = d, by0 = d;
    float bx1 = d + (width - 2.0f * d), by1 = d + (height - 2.0f * d);
    int n = bt_valid_cells_n(s);
    if (n == 0) { *ox = width / 2.0f; *oy = height / 2.0f; return 0; }
    unsigned int draws = 0;
    for (int t = 0; t < BT_MAX_CELL_TRIES; t++) {
        float cx, cy;
        bt_valid_cell(s, (int)(bt_rng_next(&s->rng) % (unsigned int)n), &cx, &cy);
        draws++;
        /* Rect2.clip: an empty Rect2 unless the cell intersects the bounds */
        if (cx >= bx1 || cx + BT_SAMPLING_CELL <= bx0 || cy >= by1 || cy + BT_SAMPLING_CELL <= by0) continue;
        float x0 = bt_maxf(bx0, cx), y0 = bt_maxf(by0, cy);
        float w = bt_minf(bx1, cx + BT_SAMPLING_CELL) - x0;
        float h = bt_minf(by1, cy + BT_SAMPLING_CELL) - y0;
        if (w <= 0.0f || h <= 0.0f) continue;
        draws++;
#if BT_HAS_F64
        if ((double)bt_math_randf(&s->rng) * 64.0 * 64.0 > (double)w * (double)h) continue;
#else
        if (bt_math_randf(&s->rng) * 64.0f * 64.0f > w * h) continue;
#endif
        for (int r = 0; r < 3; r++) {   /* _resample_in_cell(cell, 3) */
            draws += 2;
#if BT_HAS_F64
            float px = (float)((double)x0 + (double)bt_math_randf(&s->rng) * (double)w);
            float py = (float)((double)y0 + (double)bt_math_randf(&s->rng) * (double)h);
#else
            float px = x0 + bt_math_randf(&s->rng) * w;
            float py = y0 + bt_math_randf(&s->rng) * h;
#endif
            if (!bt_in_forbidden(s, px, py)) { *ox = px; *oy = py; return draws; }
        }
        *ox = x0 + w * 0.5f; *oy = y0 + h * 0.5f;
        return draws;
    }
    bt_u64 initial = s->rng.state;
    float x = bt_rand_range(s, bx0, bx1);
    bt_u64 middle = s->rng.state;
    float y = bt_rand_range(s, by0, by1);
    bt_push_out_forbidden(s, &x, &y);
    *ox = x; *oy = y;
    /* RandomPCG::randd 的首个输出为零时只消耗一次。 */
    draws += middle == initial * BT_RNG_MULT + s->rng.inc ? 1u : 3u;
    return draws + (s->rng.state == middle * BT_RNG_MULT + s->rng.inc ? 1u : 3u);
}

BT_HD static void bt_pos_in_area(BT_DEVICE BtState* s, float bx, float by, float area,
                                 float dist_from_edges, int edge_of_map,
                                 BT_THREAD float* ox, BT_THREAD float* oy) {
    float width = bt_generation_map_width(s), height = bt_generation_map_height(s);
    float d = dist_from_edges;
    /* entity_spawner.gd:470-477: the spawn_edge_of_map branch returns
     * Utils.get_rand_pos_from_direction_at_distance(dir, _zone_min_pos,
     * _zone_max_pos, Utils.EDGE_MAP_DIST) and NEVER reads `spawn_dist_from_edges`
     * (the local `d` is only used by the area == -1 branch below).  The varying
     * axis spans [0 + EDGE_MAP_DIST, zone_size - EDGE_MAP_DIST]; the fixed axis
     * sits exactly on EDGE_MAP_DIST.  _possible_edge_spawns =
     * [TOP, LEFT, BOTTOM, RIGHT] indexed by Utils.randi() % 4, and direction
     * TOP/BOTTOM draw x first while LEFT/RIGHT draw only y (utils.gd:349-366). */
    if (edge_of_map) {
        int dir = (int)bt_rng_bounded(&s->utils_rng, 4u);
        if (dir == 0) { *ox = bt_rand_range(s, BT_EDGE_MAP_DIST, width - BT_EDGE_MAP_DIST); *oy = BT_EDGE_MAP_DIST; }
        else if (dir == 1) { *ox = BT_EDGE_MAP_DIST; *oy = bt_rand_range(s, BT_EDGE_MAP_DIST, height - BT_EDGE_MAP_DIST); }
        else if (dir == 2) { *ox = bt_rand_range(s, BT_EDGE_MAP_DIST, width - BT_EDGE_MAP_DIST); *oy = height - BT_EDGE_MAP_DIST; }
        else { *ox = width - BT_EDGE_MAP_DIST; *oy = bt_rand_range(s, BT_EDGE_MAP_DIST, height - BT_EDGE_MAP_DIST); }
        return;
    }
    if (area < 0.0f) {
        *ox = bt_rand_range(s, d, width - d);
        *oy = bt_rand_range(s, d, height - d);
        return;
    }
    float edge = bt_limit_edge(s, BT_EDGE_MAP_DIST);
    float min_x = edge + area * 0.5f, max_x = width - edge - area * 0.5f;
    float min_y = edge + area * 0.5f, max_y = height - edge - area * 0.5f;
    float cx = bt_clampf(bx, min_x, max_x), cy = bt_clampf(by, min_y, max_y);
    /* zone_service.gd:273-282: five candidates, then the clamped base pushed out */
    for (int t = 0; t < 5; t++) {
        float x = bt_rand_range(s, cx - area * 0.5f, cx + area * 0.5f);
        float y = bt_rand_range(s, cy - area * 0.5f, cy + area * 0.5f);
        if (!bt_in_forbidden(s, x, y)) { *ox = x; *oy = y; return; }
    }
    bt_push_out_forbidden(s, &cx, &cy);
    *ox = cx; *oy = cy;
}

BT_HD static void bt_generation_set_map_size(BT_DEVICE BtState* s, int value) {
    s->generation.map_size = value;
}

BT_HD static void bt_generation_set_trees_start_wave(BT_DEVICE BtState* s, int value) {
    s->generation.trees_start_wave = value;
}

BT_HD static void bt_generation_set_dig_sites(BT_DEVICE BtState* s, int value) {
    s->generation.dig_sites = value < 0 ? 0 : value;
}

BT_HD static void bt_generation_add_periodic_dig_sites(BT_DEVICE BtState* s, int count, int period) {
    if (count <= 0 || period <= 0 || s->generation.dig_period_n >= BT_MAX_DIG_PERIODS) return;
    int i = (int)s->generation.dig_period_n++;
    s->generation.dig_period_count[i] = (short)count;
    s->generation.dig_period_wave[i] = (short)period;
}

BT_HD static void bt_generation_set_poacher_zones(BT_DEVICE BtState* s, int player,
                                                   int count, float materials_modifier) {
    if (player < 0 || player >= BT_MAX_GENERATION_PLAYERS) return;
    s->generation.poacher_count[player] = (unsigned char)(count < 0 ? 0 : count);
    s->generation.poacher_materials_modifier[player] = materials_modifier;
}

BT_HD static float bt_generation_site_score(float x, float y, float center_x, float center_y,
                                            float center_distance, float min_distance,
                                            BT_CONST_PTR(BtDigSite) sites, int n) {
    float dx = x - center_x, dy = y - center_y;
    float score = bt_sqrtf(dx * dx + dy * dy) / center_distance;
    for (int i = 0; i < n; i++) {
        dx = x - sites[i].x; dy = y - sites[i].y;
        float candidate = bt_sqrtf(dx * dx + dy * dy) / min_distance;
        if (candidate < score) score = candidate;
    }
    return score;
}

BT_HD static void bt_generation_pick_position(BT_DEVICE BtState* s, float edge,
                                               float center_distance, float min_distance,
                                               BT_CONST_PTR(BtDigSite) dig, int dig_n,
                                               BT_CONST_PTR(BtPoacherZone) poacher, int poacher_n,
                                               BT_THREAD float* ox, BT_THREAD float* oy) {
    float map_w = bt_generation_map_width(s), map_h = bt_generation_map_height(s);
    float best_x = 0.0f, best_y = 0.0f;
    float best_score = -1.0f;
    for (int attempt = 0; attempt <= 30; attempt++) {
        // dig_site_scene_effect_behavior.gd:65–69、poacher_zone_scene_effect_behavior.gd:116–120，先按区域采样再限制边距。
        float x, y;
        if (map_w == BT_ARENA_W && map_h == BT_ARENA_H) {
            bt_rand_pos(s, BT_EDGE_MAP_DIST, &x, &y);
        } else {
            x = bt_rand_range(s, BT_EDGE_MAP_DIST, map_w - BT_EDGE_MAP_DIST);
            y = bt_rand_range(s, BT_EDGE_MAP_DIST, map_h - BT_EDGE_MAP_DIST);
        }
        float lo_x = edge, hi_x = map_w - edge;
        float lo_y = edge, hi_y = map_h - edge;
        if (x < lo_x) x = lo_x; else if (x > hi_x) x = hi_x;
        if (y < lo_y) y = lo_y; else if (y > hi_y) y = hi_y;
        float score = bt_generation_site_score(x, y, map_w * 0.5f, map_h * 0.5f,
                                               center_distance, min_distance, dig, dig_n);
        for (int i = 0; i < poacher_n; i++) {
            float dx = x - poacher[i].x, dy = y - poacher[i].y;
            float candidate = bt_sqrtf(dx * dx + dy * dy) / min_distance;
            if (candidate < score) score = candidate;
        }
        if (best_score < 0.0f || score > best_score) {
            best_x = x; best_y = y; best_score = score;
        }
        if (best_score >= 1.0f) break;
    }
    *ox = best_x; *oy = best_y;
}

BT_HD static void bt_generation_wave_start(BT_DEVICE BtState* s) {
    s->dig_site_n = 0; s->dig_site_overflow = 0;
    s->poacher_zone_n = 0; s->poacher_zone_overflow = 0;
    int dig_n = s->generation.dig_sites;
    for (int i = 0; i < (int)s->generation.dig_period_n; i++)
        if (s->generation.dig_period_wave[i] > 0 &&
            s->wave % s->generation.dig_period_wave[i] == 0)
            dig_n += s->generation.dig_period_count[i];
    if (dig_n < 0) dig_n = 0;
    if (dig_n > BT_MAX_DIG_SITES) { dig_n = BT_MAX_DIG_SITES; s->dig_site_overflow = 1; }
    for (int i = 0; i < dig_n; i++) {
        float x, y;
        bt_generation_pick_position(s, 150.0f, 400.0f, 350.0f,
                                    s->dig_sites, (int)s->dig_site_n,
                                    s->poacher_zones, (int)s->poacher_zone_n, &x, &y);
        BtDigSite* site = &s->dig_sites[s->dig_site_n++];
        site->x = x; site->y = y; site->progress = 0.0f; site->active = 1; site->dug_up = 0;
        site->dig_time = bt_rand_range(s, 5.0f, 6.0f); /* dig_site.gd:29 */
    }
    for (int player = 0; player < BT_MAX_GENERATION_PLAYERS; player++) {
        for (int i = 0; i < (int)s->generation.poacher_count[player]; i++) {
            if (s->poacher_zone_n >= BT_MAX_POACHER_ZONES) { s->poacher_zone_overflow = 1; break; }
            float x, y;
            bt_generation_pick_position(s, 350.0f, 1.0f, 350.0f,
                                        s->dig_sites, 0,
                                        s->poacher_zones, (int)s->poacher_zone_n, &x, &y);
            BtPoacherZone* zone = &s->poacher_zones[s->poacher_zone_n++];
            zone->x = x; zone->y = y; zone->owner = (signed char)player;
            zone->materials_modifier = s->generation.poacher_materials_modifier[player];
            zone->active = 1;
        }
    }
}

BT_HD static float bt_generation_poacher_material_factor(BT_DEVICE BtState* s, float x, float y) {
    float factor = 1.0f;
    for (int i = 0; i < (int)s->poacher_zone_n; i++) {
        if (!s->poacher_zones[i].active) continue;
        float dx = x - s->poacher_zones[i].x, dy = y - s->poacher_zones[i].y;
        if (dx * dx + dy * dy > 350.0f * 350.0f) continue;
        float candidate = 1.0f + s->poacher_zones[i].materials_modifier * 0.01f;
        if (candidate < 0.0f) candidate = 0.0f;
        if (candidate < factor) factor = candidate;
    }
    return factor;
}

BT_HD static void bt_generation_step(BT_DEVICE BtState* s) {
    if (s->end_wave_active || s->done) return;
    for (int i = 0; i < (int)s->dig_site_n; i++) {
        BtDigSite* site = &s->dig_sites[i];
        if (!site->active || site->dug_up) continue;
        // dig_site.tscn:74–75、98–104，player.tscn:63、1242–1245，挖掘区与玩家身体相交。
        float dx = bt_maxf(0.0f, bt_fabsf(s->px - site->x) - 90.0f);
        float dy = bt_maxf(0.0f, bt_fabsf(s->py + BT_PLAYER_BODY_Y - site->y) - 90.0f);
        if (dx * dx + dy * dy > BT_PLAYER_BODY_R * BT_PLAYER_BODY_R) continue;
        site->progress += BT_DT;
        if (site->progress < site->dig_time) continue;
        site->progress = site->dig_time;
        site->dug_up = 1;
        site->active = 0;
        int slot = -1;
        for (int c = 0; c < BT_MAX_CONS; c++) if (!s->conalive[c]) { slot = c; break; }
        if (slot < 0) { s->pend_overflow = 1; s->pend_drop_cons++; continue; }
        s->conx[slot] = site->x; s->cony[slot] = site->y;
        s->conkind[slot] = 1; /* consumable_item_box */ s->conalive[slot] = 1;
        if (slot >= (int)s->con_used) s->con_used = (unsigned short)(slot + 1);
        s->con_seq[slot] = s->con_seq_next++; s->conspd[slot] = BT_ATTRACT_SPEED; s->con_attr[slot] = 0;
        bt_loot_item_place(s->con_arc[slot], site->x, site->y);
    }
}

/* ---------------------------------------------------------------------------
 * entity_spawner.gd category queues + entity_birth.gd lifecycle
 * ------------------------------------------------------------------------- */
BT_HD static int bt_pending_slot(BT_DEVICE BtState* s, BT_DEVICE BtPending* q, int index) {
    if (q == s->pend_enemy) return index % BT_PEND_ENEMY_SLOTS;
    if (q == s->pend_summons) return index % BT_PEND_SUMMON_SLOTS;
    return index;
}

BT_HD static BT_DEVICE BtPending* bt_pend_push(BT_DEVICE BtState* s, BT_DEVICE BtPending* q, BT_DEVICE int* n,
                                               int cap, int kind, float x, float y,
                                               int src, int charmed_by) {
    int slot = bt_pending_slot(s, q, *n);
    if (*n >= cap || (slot != *n && s->time_left > 60.0f)) {
        s->pend_overflow = 1;
        return 0;
    }
    if (slot != *n) {
        if (q == s->pend_enemy) s->enemy_queue_wraps++;
        else s->summon_queue_wraps++;
    }
    BT_DEVICE BtPending* e = &q[slot];
    e->kind = (unsigned short)kind;
    e->group_count = 0;
    e->src = (short)src;
    e->charmed_by = (signed char)charmed_by;
    e->x = x; e->y = y;
    e->evo = 0;
    (*n)++;
    return e;
}
/* on_group_spawn_timing_reached: enemy -> queue_to_spawn, neutral (tree) ->
 * queue_to_spawn_trees, boss/elite -> queue_to_spawn_bosses.  These queue
 * entries carry no source (entity_spawner.gd:433 passes `source` only for the
 * wanted_to_spawn_an_enemy path). */
BT_HD static void bt_queue_enemy(BT_DEVICE BtState* s, int kind, float x, float y) {
    if (!bt_pend_push(s, s->pend_enemy, &s->n_pend_enemy, BT_MAX_PEND_ENEMY, kind, x, y, -1, -1))
        s->pend_drop_enemy++;
}
BT_HD static void bt_queue_tree(BT_DEVICE BtState* s, int kind, float x, float y) {
    if (!bt_pend_push(s, s->pend_tree, &s->n_pend_tree, BT_MAX_PEND_SMALL, kind, x, y, -1, -1))
        s->pend_drop_tree++;
}
BT_HD static void bt_queue_boss(BT_DEVICE BtState* s, int kind, float x, float y) {
    if (!bt_pend_push(s, s->pend_boss, &s->n_pend_boss, BT_MAX_PEND_SMALL, kind, x, y, -1, -1))
        s->pend_drop_boss++;
}
/* on_enemy_wanted_to_spawn_an_enemy (spawner death children, attack behaviors).
 * `src` is the emitting enemy's live slot (enemy.gd:333-334 passes `self`); a
 * spawner's own death children emit with no source. */
BT_HD static void bt_queue_summon_src(BT_DEVICE BtState* s, int kind, float x, float y, int src,
                                      int charmed_by) {
    BT_DEVICE BtPending* e = bt_pend_push(s, s->pend_summons, &s->n_pend_summons, BT_MAX_PEND_SUMMONS,
                                          kind, x, y, src, charmed_by);
    if (!e)
        s->pend_drop_summons++;
    else if (src >= 0 && src < BT_MAX)
        e->evo = s->eevo[src];
}
BT_HD static void bt_queue_summon(BT_DEVICE BtState* s, int kind, float x, float y) {
    bt_queue_summon_src(s, kind, x, y, -1, -1);
}

/* forward declarations: the birth pipeline needs the structure cap and the
 * summon activator, both defined with the item/summon code further down. */
BT_HD static void bt_enforce_structure_cap(BT_DEVICE BtState* s);
BT_HD static int bt_spawn_summon_row(BT_DEVICE BtState* s, unsigned short row, float x, float y,
                                     int is_struct, float mod, float double_chance, float lm_cd,
                                     int meca);
/* pet_motion.h init hooks used by bt_spawn_summon_row (defined after that
 * header): a pet's stats/patrol geometry exist from the moment it is created
 * (unit.gd:63-76 Unit.init -> MovementBehavior.init; pet.gd:32-40 Pet.init ->
 * init_current_stats/update_target), never lazily on its first _physics_process. */
BT_HD static int bt_pet_ai_index(int opcode);
BT_HD static int bt_pet_ai_index_row(int opcode, int row);
BT_HD static unsigned short bt_pet_pick_fx(BT_DEVICE BtState* s, int p);
BT_HD static void bt_pet_slot_init(BT_DEVICE BtState* s, int p, BT_CONST_PTR(BtPetAI) A);

/* queues_to_spawn_structures[player_index] / queues_to_spawn_pets[player_index].
 * `kind` is the summon_fx[] instance (or 0xFFFF for a runtime spawn such as a
 * BotOMine landmine); `row` is the effect row to instantiate. */
BT_HD static int bt_queue_struct(BT_DEVICE BtState* s, int fx, unsigned short row, float x, float y) {
    if (s->n_pend_struct >= BT_MAX_PEND_SMALL) { s->pend_overflow = 1; s->pend_drop_struct++; return 0; }
    s->pend_struct[s->n_pend_struct].kind = (unsigned short)fx;
    s->pend_struct[s->n_pend_struct].row = row;
    s->pend_struct[s->n_pend_struct].evo = 0;
    s->pend_struct[s->n_pend_struct].charmed_by = -1;
    s->pend_struct[s->n_pend_struct].x = x;
    s->pend_struct[s->n_pend_struct].y = y;
    s->pend_struct[s->n_pend_struct].group_count = 0;
    s->n_pend_struct++;
    return 1;
}
BT_HD static int bt_queue_pet(BT_DEVICE BtState* s, int fx, unsigned short row, float x, float y) {
    if (s->n_pend_pet >= BT_MAX_PEND_SMALL) { s->pend_overflow = 1; s->pend_drop_pet++; return 0; }
    s->pend_pet[s->n_pend_pet].kind = (unsigned short)fx;
    s->pend_pet[s->n_pend_pet].row = row;
    s->pend_pet[s->n_pend_pet].evo = 0;
    s->pend_pet[s->n_pend_pet].charmed_by = -1;
    s->pend_pet[s->n_pend_pet].x = x;
    s->pend_pet[s->n_pend_pet].y = y;
    s->pend_pet[s->n_pend_pet].group_count = 0;
    s->n_pend_pet++;
    return 1;
}

#include "brotato_neutral_events.h"

/* Pop one entry (LIFO, entity_spawner.gd:236 spawn() pop_back) and hand it to a
 * fresh EntityBirth with a full countdown. `bclass` selects the EntityType
 * branch (0 ENEMY/BOSS/NEUTRAL, 1 STRUCTURE, 2 PET). A structure birth first
 * runs the MAX_STRUCTURES eviction, exactly where the source does it
 * (spawn_entity_birth, entity_spawner.gd:292-303). EntityBirth.start's visual
 * rotation uses the same global RNG as placement, so its draw must be retained
 * even though this numerical simulation does not render the birth sprite. */
BT_HD static int bt_pop_to_birth(BT_DEVICE BtState* s, BT_DEVICE BtPending* q, BT_DEVICE int* n,
                                 int bclass) {
    if (*n <= 0) return 0;
    if (s->n_births >= BT_MAX_BIRTHS) { s->pend_drop_birth++; return 0; }
    BtPending e = q[bt_pending_slot(s, q, --(*n))];
    if (bclass == 1) bt_enforce_structure_cap(s);   /* entity_spawner.gd:292-303 */
    int bi = s->n_births++;
    s->births[bi].kind = e.kind; s->births[bi].row = bclass ? e.row : 0;
    s->births[bi].neutral = q == s->pend_tree; s->births[bi].is_boss = q == s->pend_boss;
    s->births[bi].bclass = (unsigned char)bclass;
    s->births[bi].active = 3; /* absent from this walk's process-group snapshot */
    s->births[bi].src = bclass ? -1 : e.src;
    s->births[bi].charmed_by = e.charmed_by;
    s->births[bi].evo = e.evo;
    s->births[bi].x = e.x; s->births[bi].y = e.y;
    s->births[bi].group_count = e.group_count;
    /* entity_spawner.gd:282-285: group_count > 0 starts an EntityGroupBirth,
     * whose start() (entity_group_birth.gd:7-22) has no rotation draw. */
    if (e.group_count > 0) {
        s->births[bi].timer = (float)BT_GROUP_BIRTH_FRAMES;
    } else {
        s->births[bi].timer = (float)BT_BIRTH_FRAMES;
        (void)bt_rand_range(s, 0.0f, 360.0f); /* entity_birth.gd:47 */
        s->draw_site[1] += 3u;
    }
    bt_birth_audio_enqueue(s, 0);
    return 1;
}

/* entity_spawner.gd:52-75 _physics_process drain pass, run once every
 * SPAWN_DELAY frames: the per-player structure and pet queues, then trees,
 * bosses, summons (one each), then the ordinary queue nb_to_spawn times where
 * nb_to_spawn = 1 or int(clamp((size - QUEUE_LIMIT)/10, 1, 2)). */
BT_HD static void bt_spawn_poll(BT_DEVICE BtState* s) {
    /* Four owner queues are shuffled even in a solo run and when empty
     * (entity_spawner.gd:124; Array::shuffle in pinned Godot core/array.cpp).
     * Only owner 0 can contain entities here, so the order is immaterial, but
     * its three global RNG draws affect every later placement. */
    for (int i = 3; i > 0; i--) (void)bt_rng_next(&s->rng);
    s->draw_site[0] += 3u;
    bt_pop_to_birth(s, s->pend_struct, &s->n_pend_struct, 1);
    bt_pop_to_birth(s, s->pend_pet, &s->n_pend_pet, 2);
    bt_pop_to_birth(s, s->pend_tree, &s->n_pend_tree, 0);
    bt_pop_to_birth(s, s->pend_boss, &s->n_pend_boss, 0);
    bt_pop_to_birth(s, s->pend_summons, &s->n_pend_summons, 0);
    int nb = 1;
    if (s->n_pend_enemy >= BT_QUEUE_LIMIT) {
        int v = (s->n_pend_enemy - BT_QUEUE_LIMIT) / 10;
        if (v < 1) v = 1;
        if (v > 2) v = 2;
        nb = v;
    }
    for (int i = 0; i < nb; i++) bt_pop_to_birth(s, s->pend_enemy, &s->n_pend_enemy, 0);
}

BT_HD static void bt_birth_expire(BT_DEVICE BtState* s, int i) {
    BT_DEVICE BtBirth* birth = &s->births[i];
    float dx = birth->x - s->px;
    float dy = birth->y - (s->py + BT_PLAYER_BODY_Y);
    float rr = BT_BIRTH_RADIUS + BT_PLAYER_BODY_R;
    if (birth->bclass == 0 && !birth->neutral && !birth->is_boss && dx*dx + dy*dy < rr*rr) {
        /* entity_birth.gd:91–98 只有成功出生走延迟回调，重定位在计时器到期当帧完成。 */
        float x, y;
        s->draw_site[2] += bt_rand_pos(s, BT_EDGE_MAP_DIST, &x, &y);
        birth->x = x;
        birth->y = y;
        birth->timer = (float)(birth->group_count ? BT_GROUP_BIRTH_FRAMES : BT_BIRTH_FRAMES);
        return;
    }
    birth->active = 2;
    bt_birth_audio_enqueue(s, 1);
}

BT_HD static int bt_birth_elapsed(BT_DEVICE BtBirth* birth) {
    if (birth->active == 3) {
        birth->active = 1;
        return 0;
    }
    if (birth->active != 1) return 0;
    birth->timer -= 1.0f;
    return birth->timer <= 0.0f;
}

BT_HD static void bt_birth_advance(BT_DEVICE BtState* s) {
    for (int i = 0; i < s->n_births; i++)
        if (bt_birth_elapsed(&s->births[i])) bt_birth_expire(s, i);
}

/* Deferred boundary: entity_spawner.on_entity_birth_timeout -> spawn_entity for
 * every ready birth.  The newborn is placed exactly at the birth position and
 * runs no Unit update this frame (see e_hold_tick), so the only command it
 * carries into the NEXT step is whatever its node already had -- zero for a
 * fresh node, the previous life's frozen leftover for a reused one
 * (pool_lastvx/vy). The ensuing Physics2DServer::step integrates the newborn
 * before the returned query-flush snapshot; a wall overlap is solved on its
 * first live row. */
BT_HD static void bt_birth_flush(BT_DEVICE BtState* s) {
    int w = 0;
    for (int i = 0; i < s->n_births; i++) {
        BtBirth b = s->births[i];
        if (b.active == 2) {
            if (b.bclass == 1 || b.bclass == 2) {
                int is_struct = (b.bclass == 1);
                if (b.kind == 0xFFFFu) {
                    bt_spawn_summon_row(s, b.row, b.x, b.y, is_struct, 0.0f, 0.0f, 0.0f, 0);
                } else {
                    BtSummonFx fx = s->summon_fx[b.kind];
                    float lm = (fx.opcode == BT_ITEMEFF_BOT_O_MINE && fx.spawn_cd > 0)
                               ? (float)fx.spawn_cd / 60.0f : 0.0f;
                    bt_spawn_summon_row(s, b.row, b.x, b.y, is_struct, fx.mod,
                                        fx.is_pet ? fx.double_chance : 0.0f, lm, fx.meca);
                }
            }
            else if (b.neutral) bt_spawn_neutral(s, (int)b.kind, b.x, b.y);
            else {
                /* on_entity_group_birth_timeout: group_count spawns at one point */
                int count = b.group_count > 0 ? (int)b.group_count : 1;
                for (int k = 0; k < count; k++)
                    (void)bt_spawn_kind_src(s, (int)b.kind, b.x, b.y, (int)b.src,
                                            (int)b.charmed_by, (int)b.evo);
            }
            continue;                       /* consumed: birth returned to the pool */
        }
        s->births[w++] = b;
    }
    s->n_births = w;
}

/* group base position, then pushed away from the player (entity_spawner.gd:223-249). */
BT_HD static void bt_group_pos(BT_DEVICE BtState* s, BT_CONST_PTR(BtSpawnGroup) grp,
                               BT_THREAD float* ox, BT_THREAD float* oy) {
    float d = (float)grp->spawn_dist_away_from_edges;
    if ((int)grp->area != -1) bt_rand_pos(s, (float)grp->area * 0.5f + d, ox, oy);
    else bt_rand_pos(s, d, ox, oy);

    int min_dist = (int)BT_SPAWN_MIN_DIST + (int)grp->area / 2;
    int half_zone = (int)(bt_maxf(bt_generation_map_width(s), bt_generation_map_height(s)) * 0.5f);
    if (min_dist > half_zone) min_dist = half_zone;
    for (;;) {
        float dx = *ox - s->px, dy = *oy - s->py;
        if (dx * dx + dy * dy >= (float)min_dist * (float)min_dist) break;
        if ((int)grp->area != -1) bt_rand_pos(s, (float)grp->area * 0.5f + d, ox, oy);
        else bt_rand_pos(s, d, ox, oy);
        min_dist = min_dist > 30 ? min_dist - 5 : 25;
        if (min_dist == 25) break;
    }
}

/* entity_spawner.gd:200-209: reject each unit position independently of the
 * group centre. The integer radius shrinks to 25, which bounds the loop. */
BT_HD static void bt_spawn_pos_away_from_player(BT_DEVICE BtState* s,
        BT_CONST_PTR(BtSpawnGroup) grp, float additional_distance,
        float bx, float by, BT_THREAD float* ox, BT_THREAD float* oy) {
    int min_dist = (int)(BT_SPAWN_MIN_DIST + additional_distance);
    for (;;) {
        float dx = *ox - s->px, dy = *oy - s->py;
        if (dx * dx + dy * dy >= (float)min_dist * (float)min_dist) break;
        bt_pos_in_area(s, bx, by, (float)grp->area,
                       (float)grp->spawn_dist_away_from_edges,
                       (int)grp->spawn_edge_of_map, ox, oy);
        min_dist = min_dist > 30 ? min_dist - 5 : 25;
        if (min_dist == 25) break;
    }
}

/* entity_spawner.gd:161-174,506-508: on-kill effects can erase additional
 * enemies from both lists before the next pick. The iteration count is fixed. */
BT_HD static void bt_cull_plain(BT_DEVICE BtState* s, BT_THREAD unsigned short* ord, int n,
                                BT_THREAD unsigned short* ordp, int np) {
    int over = n - (int)s->wave_max_enemies;
    for (int i = 0; i < over && n; i++) {
        int pick = (int)bt_rng_bounded(&s->rng, (unsigned int)(np ? np : n));
        int slot = np ? ordp[pick] : ord[pick];
        bt_credit_kill(s, slot, 0);
        s->enemies_removed_for_perf++;
        if (i + 1 == over) break;
        int kept = 0;
        for (int k = 0; k < n; k++) if (s->ealive[ord[k]]) ord[kept++] = ord[k];
        n = kept;
        kept = 0;
        for (int k = 0; k < np; k++) if (s->ealive[ordp[k]]) ordp[kept++] = ordp[k];
        np = kept;
    }
}

BT_HD static void bt_group_perf_cull(BT_DEVICE BtState* s) {
    if (s->ecount <= (int)s->wave_max_enemies) return;
    unsigned short ord[BT_MAX];
    unsigned short ordp[BT_MAX];
    int n = 0, np = 0;
    for (int i = bt_enemy_next(s, 0, 1); i < (int)s->e_used; i = bt_enemy_next(s, i + 1, 1)) {
        if (!s->ealive[i] || s->eneutral[i] || s->eelite[i] != 0) continue;
        int q = n++;
        while (q > 0 && s->e_act[ord[q - 1]] > s->e_act[i]) { ord[q] = ord[q - 1]; q--; }
        ord[q] = (unsigned short)i;
        if (BT_KIND_PRIORITY_REMOVE[s->ekind[i]]) {
            int r = np++;
            while (r > 0 && s->e_act[ordp[r - 1]] > s->e_act[i]) { ordp[r] = ordp[r - 1]; r--; }
            ordp[r] = (unsigned short)i;
        }
    }
    bt_cull_plain(s, ord, n, ordp, np);
}

/* Roll one group's unit counts/positions and QUEUE them (on_group_spawn_timing_
 * reached). Returns 1 if anything was queued. Nothing is activated here: the
 * 3-frame drain pass turns queue entries into EntityBirths. */
BT_HD static int bt_spawn_group(BT_DEVICE BtState* s, unsigned short grp_idx) {
    BT_CONST_PTR(BtSpawnGroup) grp = &BT_GROUPS[grp_idx];
    if (grp->unit_count == 0) return 0;
    bt_group_perf_cull(s);
    float bx, by;
    bt_group_pos(s, grp, &bx, &by);
    for (int u = 0; u < grp->unit_count; u++) {
        BT_CONST_PTR(BtSpawnUnit) su = BT_ZONE_UNIT(grp->zone, grp->unit_first + u);
        int dom = (int)su->domain;
        float number = (float)bt_rng_randi_range(&s->utils_rng, (int)su->min_n, (int)su->max_n);
        number = bt_neutral_group_number(s, grp->is_boss ? 2 : dom, grp->is_loot, 0.0f, number);
        float chance = su->chance;
        if (grp->is_loot && u == 0) {
            for (int i = 0; i < BT_ZONE_ALLWAVE_GROUPS_N[grp->zone]; i++) {
                if (BT_ZONE_ALLWAVE_GROUPS[grp->zone][i] != grp_idx) continue;
                chance = bt_minf(1.0f, chance * (1.0f + s->scalar_effect[BT_ISTR_LOOT_ALIEN_CHANCE] * 0.01f));
                break;
            }
        }
        float total = number * chance;
        int n = (int)total;
        if (bt_chance(s, total - (float)n)) n++;
        if (grp->spawn_edge_of_map_together) {
            /* entity_spawner.gd:199-206 + get_group_edge_spawn_pos (:538-575):
             * one request for the whole count at the left/right edge, then the
             * function returns, so later units of the group never spawn. */
            float ex = bx < bt_generation_map_width(s) * 0.5f ? BT_EDGE_MAP_DIST : bt_generation_map_width(s) - BT_EDGE_MAP_DIST;
            float ey = bt_rand_range(s, 0.0f, bt_generation_map_height(s));
            if (grp->spawn_at_player_vertically) {
                (void)bt_rng_randi_range(&s->utils_rng, 0, 0);   /* player_index */
                ey = s->py;
            }
            float x = ex + bt_rand_range(s, -25.0f, 25.0f);
            float y = ey + bt_rand_range(s, -50.0f, 50.0f);
            BT_DEVICE BtPending* e = bt_pend_push(s, s->pend_enemy, &s->n_pend_enemy, BT_MAX_PEND_ENEMY,
                                                  (int)su->index, x, y, -1, -1);
            if (e)
                e->group_count = (unsigned short)n;
            else
                s->pend_drop_enemy++;
            return 1;
        }
        for (int k = 0; k < n; k++) {
            float x, y;
            bt_pos_in_area(s, bx, by, (float)grp->area, (float)grp->spawn_dist_away_from_edges,
                           (int)grp->spawn_edge_of_map, &x, &y);
            bt_spawn_pos_away_from_player(s, grp,
                su->additional_min_distance_from_player, bx, by, &x, &y);
            if (grp->is_boss) bt_queue_boss(s, (int)su->index, x, y);
            else if (dom == 1) bt_queue_tree(s, (int)su->index, x, y);
            else bt_queue_enemy(s, (int)su->index, x, y);
        }
    }
    return 1;
}

/* One ENDLESS generated group event (zone_service.gd:70-92 template copy).
 * The unit template (unit_endless.tres) has its min/max numbers overwritten per
 * copy with spawn_chance 1.0 and additional_min_distance_from_player 0.0, and
 * the group template keeps chance 1.0, repeating 999 with the DRAWN interval,
 * reduce 0, min_repeating_interval 1 and spawn_dist_away_from_edges 0;
 * per-copy timing/edge/area/kind come from the lg_* fields.
 * Draw order is entity_spawner.gd:175-205: Utils.randi_range(min,max), the
 * residual chance roll, then per unit the area position and the
 * away-from-player loop. */
BT_HD static int bt_spawn_dyn_group(BT_DEVICE BtState* s, int g) {
    BtSpawnGroup grp;
    grp.zone = (unsigned char)s->zone;
    grp.timing = 0; grp.chance = 0.0f; grp.repeat = 0;
    grp.repeat_interval = 0.0f; grp.reduce_interval = 0.0f; grp.min_interval = 0.0f;
    grp.area = (short)(int)s->lg_area[g];
    grp.spawn_edge_of_map = s->lg_edge[g];
    grp.spawn_edge_of_map_together = 0; grp.spawn_at_player_vertically = 0;
    grp.spawn_dist_away_from_edges = 0;
    grp.is_neutral = 0; grp.is_boss = 0; grp.is_horde = 0; grp.is_loot = 0;
    grp.prevent_if_elite = 0; grp.prevent_if_horde = 0;
    grp.min_difficulty = 0; grp.max_difficulty = 9999; grp.min_wave = 0; grp.max_wave = 0;
    grp.unit_first = 0; grp.unit_count = 0; grp.group_id = 0;
    bt_group_perf_cull(s);
    float bx, by;
    bt_group_pos(s, &grp, &bx, &by);
    float number = (float)bt_rng_randi_range(&s->utils_rng, (int)s->lg_minn[g],
                                            (int)s->lg_maxn[g]);
    number = bt_neutral_group_number(s, 0, 0, 0.0f, number);
    float total = number * BT_ENDLESS_UNIT_TMPL[0].chance;
    int n = (int)total;
    if (bt_chance(s, total - (float)n)) n++;
    int queued = 0;
    for (int k = 0; k < n; k++) {
        float x, y;
        bt_pos_in_area(s, bx, by, (float)grp.area,
                       (float)grp.spawn_dist_away_from_edges,
                       (int)grp.spawn_edge_of_map, &x, &y);
        bt_spawn_pos_away_from_player(s, &grp,
            BT_ENDLESS_UNIT_TMPL[0].additional_min_distance_from_player, bx, by, &x, &y);
        bt_queue_enemy(s, (int)s->lg_kind[g], x, y);
        queued++;
    }
    return queued;
}

/* True when this wave's elite event rolled a HORDE (run_data elite schedule).
 * wave_manager.gd:140-147 appends zone_data.horde_groups to the wave's group
 * list, so the horde fires on its own per-group spawn_timing. */
/* RunData.is_elite_wave(type) (run_data.gd:1302-1310) over elites_spawn: the
 * initial events, then the endless reschedules appended to the same list.
 * type 0 = EliteType.ELITE, 1 = HORDE. */
BT_HD static int bt_wave_has_elite_event(BT_DEVICE BtState* s, int w, int type) {
    for (int i = 0; i < BT_ELITE_EVENTS; i++)
        if ((int)s->elite_wave[i] == w && (int)s->elite_type[i] == type) return 1;
    for (int i = 0; i < (int)s->oe_n; i++)
        if ((int)s->oe_wave[i] == w && (int)s->oe_type[i] == type) return 1;
    return 0;
}
BT_HD static int bt_wave_is_horde(BT_DEVICE BtState* s, int w) {
    return bt_wave_has_elite_event(s, w, 1);
}

/* ENDLESS generated groups: ZoneService.get_additional_groups
 * (zone_service.gd:70-92).  One copy of the group template per i, with
 *   spawn_timing = max(min_spawn_timing, i*((duration-10)/nb) + 1) as int
 *   spawn_edge_of_map = randf() > 0.5
 *   area             = -1 if randf() > 0.5 else int(rand_range(200, 300))
 *   repeating_interval = int(round(rand_range(6, 8)))
 * and one copy of the unit template with
 *   unit_scene  = Utils.get_rand_element(zone.endless_enemy_scenes)
 *   min_number  = int(1 + bonus_enemies_per_group)
 *   max_number  = int(round(rand_range(min_number, min_number+1)) + bonus)
 * The two `Utils.get_rand_element` calls on the single-element template arrays
 * still consume one draw each: Utils.get_rand_element is Array.pick_random ==
 * `array[Math::rand() % size]` (core/array.cpp:420), i.e. ONE GLOBAL-stream
 * draw, even for a 1-element array.
 * Draw order: G pick, G randf, G randf, [G rand_range(200,300)],
 * G rand_range(6,8), G pick, G pick(scene), G rand_range(min,min+1).
 * nb and bonus_enemies_per_group are parameters: ZoneService.get_wave_data
 * calls get_additional_groups(nb, 60, nb/5.0) while main.gd:484-491's last-wave
 * transition calls get_additional_groups(nb, 90) with the DEFAULT bonus 1 (and
 * then overwrites every spawn_timing). */
#define BT_ENDLESS_EDGE_THRESHOLD 0.5f
#define BT_ENDLESS_AREA_THRESHOLD 0.5f
#define BT_ENDLESS_AREA_MIN 200.0f
#define BT_ENDLESS_AREA_MAX 300.0f
#define BT_ENDLESS_INTERVAL_MIN 6.0f
#define BT_ENDLESS_INTERVAL_MAX 8.0f

BT_HD static int bt_endless_group_bonus(int wave) {
    return wave / 25;
}

BT_HD static int bt_endless_count_bound(int min_n, int upper) {
    return min_n + upper;
}

BT_HD static void bt_build_endless_groups(BT_DEVICE BtState* s, int nb, int duration,
                                          int min_timing, int bonus, int roster, int* n) {
    if (nb <= 0) return;
    double span = (duration - 10.0) / nb;
    int nk = (int)BT_ZONE_NENDLESS_KINDS[roster][s->zone];
    for (int i = 0; i < nb; i++) {
        (void)bt_rng_bounded(&s->rng, 1u);          /* get_rand_element(endless_groups) */
        int timing = (int)(i * span + 1.0);
        if (timing < min_timing) timing = min_timing;   /* max(min_spawn_timing, ...) */
        float edge_rand = bt_math_randf(&s->rng);   /* randf() spawn_edge_of_map */
        float area_rand = bt_math_randf(&s->rng);   /* randf() area */
        float area = area_rand > BT_ENDLESS_AREA_THRESHOLD ? -1.0f
                                      : (float)(int)bt_rand_range(s, BT_ENDLESS_AREA_MIN, BT_ENDLESS_AREA_MAX);
        int interval = (int)bt_roundf(bt_rand_range(s, BT_ENDLESS_INTERVAL_MIN, BT_ENDLESS_INTERVAL_MAX));
        (void)bt_rng_bounded(&s->rng, 1u);          /* get_rand_element(endless_unit_groups) */
        int kind = (int)BT_ZONE_ENDLESS_KINDS[roster][s->zone]
                      [(int)bt_rng_bounded(&s->rng, (unsigned int)nk)];
        int min_n = 1 + bonus;
        int lo = bt_endless_count_bound(min_n, 0);
        int hi = bt_endless_count_bound(min_n, 1);
        int max_n = (int)bt_roundf(bt_rand_range(s, (float)lo, (float)hi)) + bonus;
        if (min_n < 1) min_n = 1;
        if (max_n < min_n) max_n = min_n;
        if (*n >= BT_MAX_LIVE_GROUPS) { s->group_overflow = 1; continue; }
        int g = (*n)++;
        s->live_group[g] = 0;                       /* dynamic slot: no BT_GROUPS row */
        s->lg_dynamic[g] = 1;
        s->lg_timing[g] = (unsigned short)timing;
        s->lg_area[g] = area;
        s->lg_interval[g] = (float)interval;
        s->lg_edge[g] = (unsigned char)(edge_rand > BT_ENDLESS_EDGE_THRESHOLD);
        s->lg_kind[g] = (unsigned short)kind;
        s->lg_minn[g] = (unsigned char)min_n;
        s->lg_maxn[g] = (unsigned char)max_n;
    }
}

/* --- per-wave live-group list, in the SOURCE's iteration order ---
 * wave_manager.gd:init builds current_wave_data.groups_data as:
 *   (1) the wave resource's own groups_data
 *   (2) zone_data.groups_data_in_all_waves
 *   (3) extra_loot_aliens item effects
 *   (4) extra_enemies_at_wave / extra_enemies_next_wave item effects
 *       (ExtraEnemyEffect, i.e. the bait item -> groups_to_add)
 *   (5) wave_data.conditional_groups_data (BT_NCOND == 0 for every shipped wave)
 *   (6) the elite / horde block          -> groups_to_add
 *   (7) dlc_data.groups_in_all_zones     -> groups_to_add, appended LAST
 * and `_physics_process` visits that array in order, so the order decides which
 * group consumes its draws first when two groups fire on the same frame. */
BT_HD static void bt_build_live_groups(BT_DEVICE BtState* s) {
    int wi = bt_wave_resource_index(s);
    int endless = s->wave > BT_WAVES_MAX;
    int n = 0;
    BT_CONST_PTR(BtWave) w = &BT_ZONE_WAVES[s->zone][wi];
    /* entity_spawner.gd:152: max_enemies = int(wave.max_enemies + (players-1) *
     * (wave.max_enemies / 8.0)); solo that is the wave's own cap (100 for the
     * authored waves, 135..144 for the generated endless ones). */
    s->wave_max_enemies = (unsigned short)(endless
        ? (int)((float)w->max_enemies *
                (BT_ENDLESS_MAXENEMY_BASE + (float)wi * BT_ENDLESS_MAXENEMY_PER_INDEX))
        : (int)w->max_enemies);
    for (int g = 0; g < BT_MAX_LIVE_GROUPS; g++) s->lg_dynamic[g] = 0;
    s->group_overflow = 0;
    /* (1) the wave's own groups.  A final-wave boss group is skipped by
     * bt_fire_groups (is_boss) and spawned by bt_spawn_wave_extras. */
    for (int i = 0; i < (int)w->n_groups && n < BT_MAX_LIVE_GROUPS; i++)
        s->live_group[n++] = (unsigned short)(w->group_first + i);
    /* (1b) the generated endless groups, appended to the wave's own list by
     * ZoneService.get_wave_data (zone_service.gd:51) BEFORE wave_manager.init
     * adds the all-waves / elite / DLC groups.
     *   nb = int((wave / 10.0) * 2), bonus_enemies_per_group = nb / 5.0 */
    if (endless) {
        int nb = s->wave / 5;
        /* zone_service.gd:151-153: Danger > 5 uses endless_nightmare_enemy_scenes */
        bt_build_endless_groups(s, nb, BT_ENDLESS_DURATION, 0, bt_endless_group_bonus(s->wave),
                                s->difficulty > 5 ? 1 : 0, &n);
    }
    /* (2) groups_data_in_all_waves */
    for (int i = 0; i < (int)BT_ZONE_ALLWAVE_GROUPS_N[s->zone] && n < BT_MAX_LIVE_GROUPS; i++)
        s->live_group[n++] = BT_ZONE_ALLWAVE_GROUPS[s->zone][i];
    /* (3b) extra_loot_aliens (Lure): wave_manager.gd:47-70 appends one DUPLICATE
     * of the zone's loot_alien_groups per unit of the summed
     * extra_loot_aliens_next_wave (+ extra_loot_aliens) effect, each with
     * `spawn_timing = rand_range(5, wave_timer.time_left - 10)` -- the timer's
     * time_left is the full wave duration at build time -- then clears the
     * effect.  They land between the all-waves block and the item extra-group /
     * elite / DLC blocks, and a duplicate keeps every template field (repeating
     * -1, area -1, spawn_dist 200, is_loot 1) except the timing. */
    {
        int n_loot = (int)(s->scalar_effect[BT_ISTR_EXTRA_LOOT_ALIENS_NEXT_WAVE] +
                           s->scalar_effect[BT_ISTR_EXTRA_LOOT_ALIENS]);
        if (n_loot > 0) {
            s->scalar_effect[BT_ISTR_EXTRA_LOOT_ALIENS_NEXT_WAVE] = 0.0f;
            for (int i = 0; i < n_loot; i++) {
                float t = bt_rand_range(s, 5.0f, s->wave_duration - 10.0f);
                if (n >= BT_MAX_LIVE_GROUPS) { s->group_overflow = 1; continue; }
                int g = n++;
                s->live_group[g] = BT_ZONE_LOOT_GROUPS[s->zone][0];
                s->lg_dynamic[g] = 2;              /* table row, timing overridden */
                s->lg_timing[g] = (unsigned short)(int)t;
            }
        }
    }
    /* per-group runtime bookkeeping (must precede the merge below) */
    s->n_group_repeats = 0;
    for (int i = 0; i < BT_MAX_LIVE_GROUPS; i++) {
        s->group_fired[i] = 0;
        s->group_repeating[i] = 0;
        s->group_interval[i] = 0.0f;
        s->group_next_elapsed[i] = 0.0f;
        s->live_mult[i] = 1;
    }
    if (s->scalar_effect[BT_ISTR_UPGRADED_BAITS] > 0.0f) {
        int nb_baits = (int)s->item_owned[BT_ITEM_IDX_BAIT];
        if (nb_baits > 0) {
            int groups = nb_baits / 10;
            if (groups < 1) groups = 1;
            int bonus = nb_baits / 15;
            bt_build_endless_groups(s, groups, 60, 15, bonus,
                                    s->difficulty > 5 ? 1 : 0, &n);
        }
    }
    /* (4) item-granted ExtraEnemyEffect groups apply to this (next) wave. Dedup by
     * BT_GROUPS id with an owned multiplicity so identical copies never
     * truncate and each copy still fires its own unit draws/counts/timings. */
    for (int a = 0; a < s->n_exg_active; a++) {
        int r = (int)s->exg_active[a];
        if (s->exg_count[r] == 0) continue;
        BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[r];
        if (E->extra_group >= BT_NITEM_EXTRA_GROUPS) continue;
        unsigned short gi = BT_ITEM_EXTRA_GROUPS[E->extra_group][s->zone];
        float exg_sum = bt_row_sum_v(s, r, E);
        int mult = exg_sum > 0.0f ? (int)exg_sum : 1;
        int found = -1;
        for (int q = 0; q < n; q++) if (s->live_group[q] == gi) { found = q; break; }
        if (found >= 0) {
            s->live_mult[found] += mult;
        } else if (n < BT_MAX_LIVE_GROUPS) {
            s->live_group[n] = gi;
            s->live_mult[n] = mult;
            n++;
        }
    }
    /* (6) the elite/horde block: zone_data.horde_groups filtered by the wave,
     * in horde_groups order (wave_manager.gd:140-147). */
    if (bt_wave_is_horde(s, s->wave)) {
        for (int i = 0; i < (int)BT_ZONE_HORDE_GROUPS_N[s->zone] && n < BT_MAX_LIVE_GROUPS; i++) {
            unsigned short gi = BT_ZONE_HORDE_GROUPS[s->zone][i];
            BT_CONST_PTR(BtSpawnGroup) g2 = &BT_GROUPS[gi];
            if (s->wave < (int)g2->min_wave || s->wave > (int)g2->max_wave) continue;
            s->live_group[n++] = gi;
        }
    }
    /* (7) DLC groups_in_all_zones, appended after the elite/horde block. */
    for (int i = 0; i < (int)BT_ZONE_ALLZONE_GROUPS_N[s->zone] && n < BT_MAX_LIVE_GROUPS; i++)
        s->live_group[n++] = BT_ZONE_ALLZONE_GROUPS[s->zone][i];
    s->n_live_groups = n;
}

BT_HD static int bt_group_enabled(BT_CONST_PTR(BtSpawnGroup) grp, int difficulty,
                                  int elite_wave, int horde_wave) {
    return !(grp->prevent_if_horde && horde_wave) && !(grp->prevent_if_elite && elite_wave) &&
           difficulty >= (int)grp->min_difficulty && difficulty <= (int)grp->max_difficulty;
}

/* wave manager _physics_process + add_group_to_repeat/emit_and_update_repeat_group */
BT_HD static void bt_fire_groups(BT_DEVICE BtState* s, float elapsed) {
    int horde_wave = bt_wave_has_elite_event(s, s->wave, 1);
    int elite_wave = bt_wave_has_elite_event(s, s->wave, 0);
    /* wave_manager.gd:175-190: exhaust first-time groups before the separate
     * repeat list, whose order is activation order rather than table order. */
    for (int pass = 0; pass < 2; ++pass)
    for (int at = 0; at < (pass == 0 ? s->n_live_groups : s->n_group_repeats); ++at) {
        int g = pass == 0 ? at : (int)s->group_repeat_order[at];
        int dyn = (int)s->lg_dynamic[g];
        /* dyn 1 = a generated endless group (template + lg_* fields); dyn 2 = a
         * table row with only its spawn_timing overridden (a Lure loot-alien
         * duplicate); dyn 0 = a plain BT_GROUPS row. */
        BT_CONST_PTR(BtSpawnGroup) grp = (dyn == 1) ? &BT_ENDLESS_GROUP_TMPL[0]
                                                    : &BT_GROUPS[s->live_group[g]];
        float timing = (dyn != 0) ? (float)s->lg_timing[g] : (float)grp->timing;
        float interval = (dyn == 1) ? s->lg_interval[g] : grp->repeat_interval;
        int early_tree = grp->is_neutral && s->generation.trees_start_wave > 0 && elapsed <= 5.0f;
        /* wave_manager.gd:192-196 gate every group, the generated ones included. */
        if (!bt_group_enabled(grp, s->difficulty, elite_wave, horde_wave)) continue;
        if (dyn == 0 && grp->unit_count == 0) continue;
        int fire = 0, first = 0;
        if (pass == 0) {
            if (s->group_fired[g]) continue;
            if (timing <= elapsed || grp->is_boss || early_tree) {
                s->group_fired[g] = 1;
                fire = 1;
                first = 1;
                if (grp->repeat > 0) {
                    s->group_repeating[g] = (unsigned char)(grp->repeat > 255 ? 255 : grp->repeat);
                    s->group_interval[g] = interval;
                    s->group_next_elapsed[g] = timing + interval;
                    s->group_repeat_order[s->n_group_repeats++] = (unsigned short)g;
                }
            }
        } else if (s->group_repeating[g] > 0) {
            if (elapsed >= s->group_next_elapsed[g]) {
                fire = 1;
                s->group_repeating[g]--;
                s->group_interval[g] -= grp->reduce_interval;
                if (s->group_interval[g] < grp->min_interval) s->group_interval[g] = grp->min_interval;
                s->group_next_elapsed[g] += s->group_interval[g];
            }
        }
        if (!fire) continue;
        if (grp->is_boss) continue;   /* bosses spawned explicitly by wave */
        /* wave_manager.gd:171-181: Utils.get_chance_success(group_data.
         * spawn_chance) is rolled ONLY in the frame the group's timing is first
         * reached (the group is then erased from groups_data and, if
         * repeating > 0, moved to _groups_to_repeat).  Every later emission goes
         * through emit_and_update_repeat_group (:197-215), which emits
         * group_spawn_timing_reached directly -- NO spawn_chance roll.  Rolling
         * it again here would burn one extra global draw per repeat (every
         * shipped group has spawn_chance 1.0, so the outcome never changes but
         * the whole downstream G stream shifts). */
        if (first && !bt_chance(s, grp->chance)) continue;
        if (dyn == 1) { (void)bt_spawn_dyn_group(s, g); continue; }
        for (int m = 0; m < (int)s->live_mult[g]; m++) bt_spawn_group(s, s->live_group[g]);
    }
}
/* zone_service.gd:357-370 get_elites_by_camp; `fallback` is the callers'
 * `if possible_elites.empty(): possible_elites = get_elites_from_zone(zone)`. */
BT_HD static int bt_zone_elites_by_camp(BT_DEVICE BtState* s, int camp, int fallback,
                                        BT_THREAD unsigned short* out) {
    int nz = (int)BT_ZONE_NELITES[s->zone];
    int n = 0;
    for (int i = 0; i < nz; i++)
        if ((int)BT_ZONE_ELITE_CAMP[s->zone][i] == camp) out[n++] = BT_ZONE_ELITES[s->zone][i];
    if (n == 0 && fallback)
        for (int i = 0; i < nz; i++) out[n++] = BT_ZONE_ELITES[s->zone][i];
    return n;
}
BT_HD static int bt_zone_elite_camp_of(BT_DEVICE BtState* s, int kind) {
    for (int i = 0; i < (int)BT_ZONE_NELITES[s->zone]; i++)
        if ((int)BT_ZONE_ELITES[s->zone][i] == kind) return (int)BT_ZONE_ELITE_CAMP[s->zone][i];
    return 0;
}

BT_HD static int bt_roll_horde(BT_DEVICE BtState* s, int event, float chance) {
    if (s->character == BT_CHARACTER_JACK || s->character == BT_CHARACTER_GANGSTER) chance = 0.0f;
    if (s->character == BT_CHARACTER_OGRE) chance = 1.0f;
    int horde = chance == BT_ELITE_HORDE_CHANCE ? bt_chance_pct(s, 40) : bt_chance(s, chance);
    return horde && !BT_ELITE_FORCED_ELITE[event];
}

/* run_data.gd:1157–1174 在类型判定后调用 Array.pick_random，使用全局随机数。 */
BT_HD static int bt_roll_elite_wave(BT_DEVICE BtState* s, int base, int event) {
    int lo = BT_ELITE_WAVE_LO[event], hi = BT_ELITE_WAVE_HI[event];
    return base + lo + (int)bt_rng_bounded(&s->rng, (unsigned int)(hi - lo + 1));
}

BT_HD static void bt_add_more_horde_waves(BT_DEVICE BtState* s, int from_wave,
                                          int to_wave, int count, BT_THREAD int* at,
                                          BT_DEVICE int* waves, BT_DEVICE unsigned char* types,
                                          BT_DEVICE unsigned short* kinds) {
    int free_waves[9], nfree = 0;
    for (int wave = from_wave; wave <= to_wave; wave++) {
        if (wave % 10 == 0) continue;
        int used = 0;
        for (int i = 0; i < *at; i++)
            if ((int)waves[i] == wave) { used = 1; break; }
        if (!used && nfree < 9) free_waves[nfree++] = wave;
    }
    for (int i = nfree - 1; i > 0; i--) {
        int j = (int)bt_rng_bounded(&s->rng, (unsigned int)(i + 1));
        int tmp = free_waves[i]; free_waves[i] = free_waves[j]; free_waves[j] = tmp;
    }
    int add = count < nfree ? count : nfree;
    for (int i = 0; i < add && *at < BT_ELITE_EVENTS; i++, (*at)++) {
        waves[*at] = free_waves[i];
        types[*at] = 1;
        kinds[*at] = 0;
    }
}

BT_HD static int bt_elite_batch(BT_DEVICE BtState* s, int base, float chance,
                                BT_DEVICE int* waves, BT_DEVICE unsigned char* types,
                                BT_DEVICE unsigned short* kinds) {
    unsigned short available[BT_MAX_ELITES];
    int remaining = bt_zone_elites_by_camp(s, 0, 1, available);
    int n = (int)BT_ELITE_NB_BY_DIFFICULTY[s->difficulty];
    for (int i = 0; i < n; i++) {
        int horde = bt_roll_horde(s, i, chance);
        int wave = bt_roll_elite_wave(s, base, i);
        waves[i] = wave;
        types[i] = (unsigned char)horde;
        kinds[i] = 0;
        if (horde || !remaining) continue;
        int pick = (int)bt_rng_bounded(&s->rng, (unsigned int)remaining);
        kinds[i] = available[pick];
        for (int j = pick + 1; j < remaining; j++) available[j - 1] = available[j];
        remaining--;
    }
    if (s->scalar_effect[BT_ISTR_MORE_HORDE] == 0.0f) return n;
    if (base == 10) bt_add_more_horde_waves(s, 9, 10, 1, &n, waves, types, kinds);
    bt_add_more_horde_waves(s, base + 1, base + 9, 2, &n, waves, types, kinds);
    for (int i = 1; i < n; ++i) {
        for (int j = i; j > 0 && waves[j] < waves[j - 1]; --j) {
            int w = waves[j];
            unsigned char t = types[j];
            unsigned short k = kinds[j];
            waves[j] = waves[j - 1]; types[j] = types[j - 1]; kinds[j] = kinds[j - 1];
            waves[j - 1] = w; types[j - 1] = t; kinds[j - 1] = k;
        }
    }
    return n;
}

BT_HD static void bt_schedule_elites(BT_DEVICE BtState* s) {
    for (int i = 0; i < BT_ELITE_EVENTS; i++) {
        s->elite_wave[i] = 0; s->elite_type[i] = 0; s->elite_kind[i] = 0; s->elite_fired[i] = 0;
        s->elite_evo[i] = 0;
    }
    bt_elite_batch(s, BT_ELITE_BASE_WAVE, BT_ELITE_HORDE_CHANCE, s->elite_wave, s->elite_type, s->elite_kind);
}

/* run_data.gd:603-621: the final wave samples `bosses_spawn` without
 * replacement -- nb_bosses = 2 under difficulty_5_effect_4 (double_boss, on
 * exactly while current_difficulty >= 5), else 1. */
BT_HD static int bt_boss_count(int difficulty) {
    return BT_DIFFICULTIES[difficulty].double_boss ? 2 : 1;
}

BT_HD static void bt_schedule_bosses(BT_DEVICE BtState* s) {
    s->boss_kind[0] = 0;
    s->boss_kind[1] = 0;
    unsigned short available[BT_MAX_BOSSES];
    int remaining = (int)BT_ZONE_NBOSSES[s->zone];
    for (int i = 0; i < remaining; i++) available[i] = BT_ZONE_BOSSES[s->zone][i];
    int nb = bt_boss_count(s->difficulty);
    if (nb == 1 && BT_ZONE_SINGLE_BOSS[s->zone] >= 0) {
        s->boss_kind[0] = (unsigned short)BT_ZONE_SINGLE_BOSS[s->zone];
        return;
    }
    for (int i = 0; i < nb && remaining > 0; i++) {
        int pick = (int)bt_rng_bounded(&s->rng, (unsigned int)remaining);
        s->boss_kind[i] = available[pick];
        for (int j = pick + 1; j < remaining; j++) available[j - 1] = available[j];
        remaining--;
    }
}

BT_HD static BT_CONST_PTR(BtSpawnGroup) bt_boss_group(int zone) {
    BT_CONST_PTR(BtWave) wave = &BT_ZONE_WAVES[zone][BT_WAVES - 1];
    for (int i = 0; i < wave->n_groups; ++i) {
        BT_CONST_PTR(BtSpawnGroup) g = &BT_GROUPS[wave->group_first + i];
        if (g->is_boss) return g;
    }
    return &BT_ELITE_GROUP_TMPL[0];
}

BT_HD static void bt_spawn_boss_group_kinds(BT_DEVICE BtState* s, const int* kinds, int n,
                                            BT_CONST_PTR(BtSpawnGroup) group) {
    if (n <= 0) return;
    BtSpawnGroup grp = *group;
    grp.zone = (unsigned char)s->zone;
    (void)bt_chance(s, grp.chance);
    float bx, by;
    bt_group_pos(s, &grp, &bx, &by);
    for (int i = 0; i < n; i++) {
        (void)bt_rng_randi_range(&s->utils_rng, 1, 1);   /* Utils.randi_range(1,1) */
        float x, y;
        bt_pos_in_area(s, bx, by, (float)grp.area,
                       (float)grp.spawn_dist_away_from_edges,
                       (int)grp.spawn_edge_of_map, &x, &y);
        bt_spawn_pos_away_from_player(s, &grp, 0.0f, bx, by, &x, &y);
        bt_queue_boss(s, kinds[i], x, y);
    }
}

/* Two-kind convenience wrapper (the final-wave double boss). */
BT_HD static void bt_spawn_boss_group(BT_DEVICE BtState* s, int k0, int k1, int n) {
    int kinds[2];
    kinds[0] = k0; kinds[1] = k1;
    bt_spawn_boss_group_kinds(s, kinds, n, bt_boss_group(s->zone));
}

/* run_data.gd:1406-1418 get_additional_elites_endless: past the last campaign
 * wave, ceil((wave - 20) / 10) picks WITH replacement from this wave's elite
 * camp list (all the zone's elites when it is empty). */
BT_HD static int bt_elite_endless_extras(BT_DEVICE BtState* s, BT_THREAD int* out, int max) {
    if (s->wave <= BT_WAVES) return 0;
    unsigned short list[BT_MAX_ELITES];
    int nl = bt_zone_elites_by_camp(s, (int)s->wave_elite_camp, 1, list);
    int n = bt_endless_extra_elites(s->wave);
    if (n > max) { s->pend_overflow = 1; n = max; }
    if (nl <= 0) return 0;
    for (int i = 0; i < n; i++) out[i] = (int)list[(int)bt_rng_bounded(&s->rng, (unsigned int)nl)];
    return n;
}

/* wave_manager.gd:215-229 init_elite_group(elites, add_endless_elites = true):
 * every elite group of an endless wave also carries the endless extras. */
BT_HD static void bt_spawn_elite_group(BT_DEVICE BtState* s, int kind) {
    int kinds[1 + BT_ELITE_GROUP_MAX];
    kinds[0] = kind;
    int n = 1 + bt_elite_endless_extras(s, kinds + 1, BT_ELITE_GROUP_MAX);
    bt_spawn_boss_group_kinds(s, kinds, n, &BT_ELITE_GROUP_TMPL[0]);
}

/* brotato_enemy_evolution.h: the wave's elite camp roll */
BT_HD static void bt_elite_evo_apply(BT_DEVICE BtState* s);

BT_HD static void bt_schedule_nightmare(BT_DEVICE BtState* s, int base_wave);

BT_HD static void bt_schedule_elites_endless(BT_DEVICE BtState* s, int base_wave, float horde_chance) {
    /* run_data.gd:init_elites_spawn: `if check_elite_generation.has(base_wave):
     * return` -- a base already generated is a no-op (no draws).  A wave replay
     * (hourglass) re-ends the same multiple-of-10 wave, so this guard prevents a
     * duplicate schedule (and the extra draws the source never makes). */
    if (base_wave == s->oe_last_base) return;
    s->oe_last_base = base_wave;
    /* Compact before appending.  An entry is dead once it has fired OR once its
     * wave has already passed (oe_wave <= the wave that just ended) -- the
     * source list only grows and its entries are harmless there, but this buffer
     * is bounded, so a scheduled wave that was never visited (a skippable /
     * jumped wave) must still be reclaimable or
     * oe_n would grow every decade and trip oe_overflow at deep waves.  With the
     * predicate, the live entries are exactly those scheduled ahead of s->wave;
     * schedules are 10 waves apart and span base+1..base+9, so at most two
     * decades (2*BT_ELITE_EVENTS) are ever outstanding. */
    int w = 0;
    for (int i = 0; i < (int)s->oe_n; i++) {
        if (s->oe_fired[i] || (int)s->oe_wave[i] <= s->wave) continue;
        s->oe_wave[w] = s->oe_wave[i];
        s->oe_type[w] = s->oe_type[i];
        s->oe_kind[w] = s->oe_kind[i];
        s->oe_evo[w] = s->oe_evo[i];
        s->oe_fired[w] = 0;
        w++;
    }
    s->oe_n = (unsigned char)w;
    if (w + BT_ELITE_EVENTS > BT_ENDLESS_ELITE_SLOTS) {
        s->oe_overflow = 1;
        return;
    }
    int n = bt_elite_batch(s, base_wave, horde_chance, s->oe_wave + w, s->oe_type + w, s->oe_kind + w);
    for (int i = w; i < w + n; ++i) {
        s->oe_fired[i] = 0;
        s->oe_evo[i] = 0;
    }
    s->oe_n = (unsigned char)(w + n);
    bt_schedule_nightmare(s, base_wave);
}

BT_HD static int bt_nm_has(unsigned int mask, int origin, int wave) {
    int i = wave - origin;
    return i >= 0 && i < 32 && ((mask >> i) & 1u);
}
BT_HD static void bt_nm_set(BT_DEVICE unsigned int* mask, int origin, int wave) {
    int i = wave - origin;
    if (i >= 0 && i < 32) *mask |= 1u << i;
}
/* Utils.get_rand_element(list) then list.erase(it): Array.pick_random is one
 * global draw; an empty list returns null without drawing (utils.gd:438-441). */
BT_HD static int bt_nm_take(BT_DEVICE BtState* s, BT_THREAD int* list, BT_THREAD int* n) {
    if (*n <= 0) return 0;
    int k = (int)bt_rng_bounded(&s->rng, (unsigned int)*n);
    int w = list[k];
    for (int j = k + 1; j < *n; j++) list[j - 1] = list[j];
    (*n)--;
    return w;
}

BT_HD static void bt_init_time_shifter_wave_mapping(BT_DEVICE BtState* s) {
    int available[BT_WAVES], candidates[BT_WAVES], n = 0;
    for (int w = 1; w <= BT_WAVES; w++) {
        s->time_shifter_wave_mapping[w - 1] = (unsigned char)w;
        if (w > 1 && w < BT_WAVES) available[n++] = w;
    }
    /* zone_service.gd:99-122 erases the first pick even without a partner. */
    for (int swaps = 0; swaps < 4 && n >= 2;) {
        int a = bt_nm_take(s, available, &n);
        int count = 0;
        for (int i = 0; i < n; i++)
            if (available[i] >= a - 3 && available[i] <= a + 3)
                candidates[count++] = available[i];
        if (!count) continue;
        int b = candidates[bt_rng_bounded(&s->rng, (unsigned int)count)];
        int keep = 0;
        for (int i = 0; i < n; i++)
            if (available[i] != b) available[keep++] = available[i];
        n = keep;
        s->time_shifter_wave_mapping[a - 1] = (unsigned char)b;
        s->time_shifter_wave_mapping[b - 1] = (unsigned char)a;
        swaps++;
    }
}

/* run_data.gd:1067-1123 init_events_nightmare(base_wave).  Runs right after the
 * elite schedule of the same base (run start: base 10; main.gd:1243-1245: the end
 * of every wave % 10 == 0), because the candidate waves exclude every
 * elites_spawn wave.  Only above Danger 5. */
BT_HD static void bt_schedule_nightmare(BT_DEVICE BtState* s, int base_wave) {
    if (base_wave == s->nm_last_base || s->difficulty <= 5) return;
    s->nm_last_base = base_wave;
    int origin = base_wave - 10;
    int shift = origin - s->nm_origin;
    s->nm_fog_mask = shift >= 32 ? 0u : s->nm_fog_mask >> shift;
    s->nm_bh_mask = shift >= 32 ? 0u : s->nm_bh_mask >> shift;
    s->nm_origin = origin;
    if (base_wave <= 10) {
        int fog1 = 5 + (int)bt_rng_bounded(&s->rng, 3u);        /* [5, 6, 7] */
        s->nm_fog_mask = 0u;                                     /* events_fog_of_war = [fog1] */
        bt_nm_set(&s->nm_fog_mask, origin, fog1);
        if (s->constant_projectile == 1) {
            int bh1 = 1 + (int)bt_rng_bounded(&s->rng, 2u);     /* [1, 2] */
            int bh2 = 3 + (int)bt_rng_bounded(&s->rng, 2u);     /* [3, 4] */
            int third[2], nt = 0;
            for (int w = 5; w <= 7; w++) if (w != fog1) third[nt++] = w;
            int bh3 = third[bt_rng_bounded(&s->rng, (unsigned int)nt)];
            int bh4 = 8 + (int)bt_rng_bounded(&s->rng, 3u);     /* [8, 9, 10] */
            s->nm_bh_mask = 0u;
            bt_nm_set(&s->nm_bh_mask, origin, bh1);
            bt_nm_set(&s->nm_bh_mask, origin, bh2);
            bt_nm_set(&s->nm_bh_mask, origin, bh3);
            bt_nm_set(&s->nm_bh_mask, origin, bh4);
        }
    }
    int potential[9], np = 0;
    for (int i = 0; i < 9; i++) {
        int w = base_wave + i + 1;
        if (bt_wave_has_elite_event(s, w, 0) || bt_wave_has_elite_event(s, w, 1)) continue;
        potential[np++] = w;
    }
    for (int i = 0; i < 2; i++) {
        int w = bt_nm_take(s, potential, &np);
        if (w) bt_nm_set(&s->nm_fog_mask, origin, w);
    }
    if (s->constant_projectile == 1) {
        for (int i = 0; i < 3; i++) {
            int w = bt_nm_take(s, potential, &np);
            if (w) bt_nm_set(&s->nm_bh_mask, origin, w);
        }
    }
}

/* Endless-wave boss/elite additions (wave_manager.gd:76-90 + run_data.gd:603-621,
 * 785-788).  Only waves whose reused wave resource carries the is_boss group
 * spawn these: base index 19, i.e. endless waves 30, 40, 50, ...  Draw order
 * follows the source: the extra endless elite group (init_elite_group, one elite
 * per ceil((wave-20)/10)) is DRAWN first, then get_bosses_to_spawn(true) samples
 * the two bosses; the boss group is spawned first (it precedes the appended elite
 * group in the wave's group list). */
BT_HD static void bt_spawn_wave_extras_endless(BT_DEVICE BtState* s) {
    if (!bt_endless_wave_has_boss_group(s->wave)) return;

    int ekinds[BT_ELITE_GROUP_MAX];
    int ne = bt_elite_endless_extras(s, ekinds, BT_ELITE_GROUP_MAX);

    int nboss = (int)BT_ZONE_NBOSSES[s->zone];
    if (nboss > 2) nboss = 2;
    int bkinds[2];
    {
        unsigned short bavail[BT_MAX_BOSSES];
        int brem = nboss;
        for (int i = 0; i < brem; i++) bavail[i] = BT_ZONE_BOSSES[s->zone][i];
        for (int i = 0; i < nboss; i++) {
            int pick = (int)bt_rng_bounded(&s->rng, (unsigned int)brem);
            bkinds[i] = (int)bavail[pick];
            for (int j = pick + 1; j < brem; j++) bavail[j - 1] = bavail[j];
            brem--;
        }
    }

    bt_spawn_boss_group_kinds(s, bkinds, nboss, bt_boss_group(s->zone));           /* the reused boss group */
    if (ne > 0) bt_spawn_boss_group_kinds(s, ekinds, ne, &BT_ELITE_GROUP_TMPL[0]);  /* the extra endless elite group */
}

/* Fire this wave's elite events + the final-wave bosses. A HORDE event does not
 * spawn anything here: its zone horde groups were appended to this wave's group
 * list (bt_build_live_groups) and fire on their own spawn_timing.  Each elite
 * event, the G6 purchase and the final-wave boss set is ONE group
 * (wave_manager.gd:96-134), so it is ONE spawn_chance roll plus one group
 * placement.  The new wave's main.tscn creates the player at the zone centre
 * before the WaveManager callback runs (entity_spawner.gd:89-101), so the
 * away-from-players geometry of that frame sees the centre. */
BT_HD static void bt_bullet_hell_start(BT_DEVICE BtState* s);

/* player.gd:236 get_move_speed with the core's player terms: the DEFERRED
 * LiveStats speed and player.gd:1416-1424 petrol divisor. */
BT_HD static float bt_player_live_speed(float speed_pct) {
    // player.gd:384、live_stats.gd:4，写入整数速度后再应用减速。
    if (speed_pct == 0.0f) return BT_PLAYER_SPEED;
    float speed = (float)(BT_PLAYER_SPEED * (1.0 + (double)speed_pct / 100.0));
    return bt_maxf(0.0f, bt_floorf(speed));
}

BT_HD static float bt_player_move_speed(BT_DEVICE BtState* s) {
    return bt_player_live_speed(s->p_speed_pct) / (1.0f + s->petrol_malus);
}

/* main.gd:295-311 resolves permanent fog before starting any bullet hell. */
BT_HD static void bt_nightmare_wave_start(BT_DEVICE BtState* s) {
    BT_CONST_PTR(BtDifficulty) D = &BT_DIFFICULTIES[s->difficulty];
    int could_bh = D->bullet_hell_event && s->constant_projectile != 0;
    int permanent = s->scalar_effect[BT_ISTR_FOG_OF_WAR_PERMANENT] > 0.0f;
    s->wave_fog = (unsigned char)(permanent || (D->fog_of_war_event &&
                                  bt_nm_has(s->nm_fog_mask, s->nm_origin, s->wave)));
    if (permanent && !s->burned_weapon)
        s->scalar_effect[BT_ISTR_FOG_VISIBILITY] -= bt_minf(15.0f + 1.5f * s->wave, 45.0f);
    int wi = bt_wave_resource_index(s);
    if (s->constant_projectile != 2 && BT_ZONE_WAVES[s->zone][wi].spawn_holes) could_bh = 0;
    s->wave_bullet_hell = (unsigned char)(
        (s->constant_projectile == 2 || bt_nm_has(s->nm_bh_mask, s->nm_origin, s->wave)) &&
        could_bh && !s->wave_fog);
    s->bh_active = 0;
    if (s->wave_bullet_hell) bt_bullet_hell_start(s);
}

/* Each Hole's StaticBody2D in the enemy world after the walls (the player's
 * motion query reads the same world) and in the pet world. */
BT_HD static void bt_pet_world_holes(BT_DEVICE BtState* s);
BT_HD static void bt_phys_holes(BT_DEVICE BtState* s) {
    for (int k = 0; k < (int)s->hole_n; k++)
        s->phys.bodies[BT_MAX + 4 + k] = bt_phys_body_capsule(bt_v2(s->hole_x[k], s->hole_y[k]),
                                                              BT_HOLE_RADIUS, BT_HOLE_HEIGHT,
                                                              BT_LAYER_HOLE, BT_MASK_HOLE);
    for (int k = (int)s->hole_n; k < BT_MAX_HOLES; k++)
        s->phys.bodies[BT_MAX + 4 + k] = bt_phys_body_zero();
    s->phys.body_count = BT_MAX + 4 + (int)s->hole_n;
    bt_pet_world_holes(s);
}

/* gpe_spawner.gd:164-167 spawn_single_hole_at_position: one more Hole, whose
 * _ready appends its circle (zone_service.gd:49-51, the cells rebuilt on the
 * next query) and whose StaticBody2D joins both worlds. */
BT_HD static void bt_add_hole(BT_DEVICE BtState* s, float x, float y) {
    if ((int)s->hole_n >= BT_MAX_HOLES) { s->hole_overflow = 1; return; }
    s->hole_x[s->hole_n] = x;
    s->hole_y[s->hole_n] = y;
    s->hole_n++;
    bt_rebuild_valid_cells(s);
    bt_phys_holes(s);
}

/* brachiosaurus_foot.gd dino_mom while is_instance_valid and not dead: its
 * live slot, else -1 (also for every other kind). */
BT_HD static int bt_foot_mom(BT_DEVICE BtState* s, int j) {
    if (s->eneutral[j] || BT_KIND_FOOT[s->ekind[j]] < 0) return -1;
    int m = (int)s->e_ft_mom[j];
    if (m < 0 || !s->ealive[m] || bt_object_uid(s, m) != s->e_ft_mom_uid[j]) return -1;
    return m;
}

BT_HD static int bt_spawn_projectile(BT_DEVICE BtState* s, float x, float y, float rot, float spd,
                                     double dmg, int shape, float rad, float hx, float hy, float prot,
                                     int friendly);

/* The owner's Node pose plus the Pivot offset and rotation (Transform2D's
 * float cos/sin) applied to the bullet's local (position.x, 0). */
BT_HD static void bt_orbit_place(BT_DEVICE BtState* s, int i) {
    int src = (int)s->prsrc[i];
    float rot = s->pr_data[i].orbit.rot, r = s->pr_data[i].orbit.r;
    BT_CONST_PTR(BtOrbitPivot) pivot = &BT_ORBIT_PIVOTS[s->pr_data[i].orbit.pivot];
    s->prx[i] = s->ehx[src] + pivot->x + bt_cosf(rot) * r;
    s->pry[i] = s->ehy[src] + pivot->y + bt_sinf(rot) * r;
}

/* One Pivot entering the tree: deg2rad(start_rotation), its scene
 * rotation_speed and drawn direction; each bullet on the pivot (position.x 0)
 * with the pre-final damage.  `ordinal` numbers the owner's pivots. */
BT_HD static void bt_orbit_spawn_pivot(BT_DEVICE BtState* s, int slot, int row, int ordinal, int dir) {
    BT_CONST_PTR(BtOrbitPivot) P = &BT_ORBIT_PIVOTS[row];
    for (int b = 0; b < (int)P->n; b++) {
        BT_CONST_PTR(BtOrbitBullet) B = &BT_ORBIT_BULLETS[(int)P->first + b];
        int pj = bt_spawn_projectile(s, s->ehx[slot] + P->x, s->ehy[slot] + P->y, 0.0f, 0.0f,
                                     B->damage + B->inc * (float)(s->wave - 1), BT_SHAPE_ORBIT,
                                     B->radius, 0.0f, 0.0f, 0.0f, 0);
        if (pj < 0) continue;
        s->prsrc[pj] = (unsigned short)slot;
        s->pr_data[pj].orbit.ordinal = (unsigned char)ordinal;
        s->pr_data[pj].orbit.r = 0.0f;
        s->pr_data[pj].orbit.pivot = (unsigned short)row;
        s->pr_data[pj].orbit.bullet = (unsigned short)(P->first + b);
        s->pr_data[pj].orbit.inside = 0;
        s->pr_data[pj].orbit.rot = P->start_deg * (3.14159265f / 180.0f);   /* deg2rad */
        s->pr_data[pj].orbit.w = P->speed;
        s->pr_data[pj].orbit.dir = (signed char)dir;
    }
}

/* Instancing the unit's scene: its own Pivots with the replayed directions. */
BT_HD static void bt_orbit_spawn(BT_DEVICE BtState* s, int slot) {
    int kind = (int)s->ekind[slot];
    for (int k = 0; k < (int)BT_KIND_ORBIT_N[kind]; k++)
        bt_orbit_spawn_pivot(s, slot, (int)BT_KIND_ORBIT_FIRST[kind] + k, k, (int)s->e_pivot_dir[slot][k]);
}

/* pivots_scene.instance() + add_child in on_state_changed: the scene's _ready
 * draws (every bullet's target distance, every Pivot's direction, then the
 * root's shared direction for all of them), then its pivots join the owner. */
BT_HD static void bt_orbit_spawn_late(BT_DEVICE BtState* s, int slot) {
    BT_CONST_PTR(BtLateOrbit) L = &BT_KIND_LATE_ORBIT[s->ekind[slot]];
    if (L->state < 0) return;
    signed char dir[32];
    for (int k = 0; k < 32; k++) dir[k] = 1;
    for (int q = (int)L->first_op; q < (int)L->first_op + (int)L->n_ops; q++) {
        if (BT_LATE_ORBIT_OPS[q][0] == 0.0f) {
            (void)bt_rng_global_range_float(&s->rng, BT_LATE_ORBIT_OPS[q][1], BT_LATE_ORBIT_OPS[q][2]);
            continue;
        }
        int pick = (int)bt_rng_bounded(&s->rng, (unsigned int)BT_LATE_ORBIT_OPS[q][1]);
        int piv = (int)BT_LATE_ORBIT_OPS[q][3];
        for (int k = 0; k < (int)L->n && k < 32; k++)
            if (piv == BT_PIVOT_ALL || piv == k) dir[k] = (signed char)(pick ? 1 : -1);
    }
    for (int k = 0; k < (int)L->n && k < 32; k++)
        bt_orbit_spawn_pivot(s, slot, (int)L->first + k, 255, (int)dir[k]);
}

/* predator.gd / giant.gd / jellyfish.gd die(): pivot.queue_free(). */
BT_HD static void bt_orbit_free(BT_DEVICE BtState* s, int slot) {
    if (BT_KIND_ORBIT_N[s->ekind[slot]] == 0 && BT_KIND_LATE_ORBIT[s->ekind[slot]].state < 0) return;
    for (int i = 0; i < (int)s->pr_used; i++)
        if (s->pralive[i] && s->prshape[i] == BT_SHAPE_ORBIT && (int)s->prsrc[i] == slot) s->pralive[i] = 0;
}

/* pivot.gd:23-25 rotation += direction * rotation_speed * delta for every live
 * owner, then enemy_projectile_rotating.gd:19-21 pushes each bullet out to its
 * target distance (parents process before their children). */
BT_HD static float bt_enemy_time_factor(BT_DEVICE BtState* s, int slot) {
    return slot < BT_MAX && slot >= 0 && s->e_charmed[slot] ? 1.0f : s->enemy_time_factor;
}

BT_HD static void bt_orbit_step(BT_DEVICE BtState* s) {
    for (int i = 0; i < (int)s->pr_used; i++) {
        if (!s->pralive[i] || s->prshape[i] != BT_SHAPE_ORBIT) continue;
        float dt = BT_DT * bt_enemy_time_factor(s, s->prsrc[i]);
#if BT_HAS_F64
        s->pr_data[i].orbit.rot = (float)((double)s->pr_data[i].orbit.rot +
            (double)s->pr_data[i].orbit.dir * (double)s->pr_data[i].orbit.w * (double)dt);
#else
        s->pr_data[i].orbit.rot += (float)s->pr_data[i].orbit.dir * s->pr_data[i].orbit.w * dt;
#endif
        BT_CONST_PTR(BtOrbitBullet) bullet = &BT_ORBIT_BULLETS[s->pr_data[i].orbit.bullet];
        if (s->pr_data[i].orbit.r < bullet->dist) {
#if BT_HAS_F64
            s->pr_data[i].orbit.r = (float)((double)s->pr_data[i].orbit.r + (double)bullet->speed * (double)dt);
#else
            s->pr_data[i].orbit.r += bullet->speed * dt;
#endif
        }
        bt_orbit_place(s, i);
    }
}

/* main.gd:168-176: set_current_zone clears the forbidden circles; a
 * spawn_holes wave then instances one layout of the map-size set
 * (gpe_spawner.gd:151-163, one pick_random) whose Holes register their circles. */
BT_HD static void bt_wave_holes(BT_DEVICE BtState* s) {
    s->hole_n = 0;
    s->hole_layout = 0;
    s->hole_overflow = 0;
    int wi = bt_wave_resource_index(s);
    if (BT_ZONE_WAVES[s->zone][wi].spawn_holes) {
        int set = s->generation.map_size == 33 ? 2 : (s->generation.map_size != 0 ? 1 : 0);
        int lay = (int)BT_HOLE_SET_FIRST[set] +
                  (int)bt_rng_bounded(&s->rng, (unsigned int)BT_HOLE_SET_N[set]);
        int n = (int)BT_HOLE_LAYOUT_N[lay];
        if (n > BT_MAX_HOLES) n = BT_MAX_HOLES;
        for (int k = 0; k < n; k++) {
            s->hole_x[k] = BT_HOLE_LAYOUT_XY[lay][k][0];
            s->hole_y[k] = BT_HOLE_LAYOUT_XY[lay][k][1];
        }
        s->hole_n = (unsigned char)n;
        s->hole_layout = (unsigned char)lay;
    }
    for (int k = (int)s->hole_n; k < BT_MAX_HOLES; k++) {
        s->hole_x[k] = 0.0f;
        s->hole_y[k] = 0.0f;
    }
    bt_rebuild_valid_cells(s);
    bt_phys_holes(s);
}

BT_HD static void bt_spawn_wave_extras(BT_DEVICE BtState* s) {
    bt_wave_holes(s);
    bt_generation_wave_start(s);
    bt_nightmare_wave_start(s);
    s->is_horde_wave = (unsigned char)bt_wave_is_horde(s, s->wave);
    s->px = bt_generation_map_width(s) * 0.5f;
    s->py = bt_generation_map_height(s) * 0.5f;
    s->p_cmd_vx = 0.0f; s->p_cmd_vy = 0.0f;
    /* main.gd:195 apply_evolution_to_current_elite runs before
     * _wave_manager.init builds the wave's elite groups */
    bt_elite_evo_apply(s);
    for (int i = 0; i < (int)s->pending_steal_elite_count; i++) {
        if (s->pending_steal_elites[i] >= 0)
            bt_spawn_elite_group(s, (int)s->pending_steal_elites[i]);
    }
    s->pending_steal_elite_count = 0;
    if (s->pending_extra_elite >= 0) {
        bt_spawn_elite_group(s, (int)s->pending_extra_elite);
        s->pending_extra_elite = -1;
    }
    for (int i = 0; i < BT_ELITE_EVENTS; i++) {
        if (s->elite_fired[i] || (int)s->elite_wave[i] != s->wave) continue;
        s->elite_fired[i] = 1;
        if (s->elite_type[i] == 1) continue;   /* horde: handled via the group list */
        bt_spawn_elite_group(s, (int)s->elite_kind[i]);
    }
    /* Waves 21+ rescheduled elite events (main.gd:931-933 -> bt_schedule_elites_endless
     * at the previous decade's wave end).  The source appends these to the SAME
     * RunData.elites_spawn list, so they fire after the initial events above. */
    for (int i = 0; i < (int)s->oe_n; i++) {
        if (s->oe_fired[i] || (int)s->oe_wave[i] != s->wave) continue;
        s->oe_fired[i] = 1;
        if (s->oe_type[i] == 1) continue;   /* horde: via the group list */
        bt_spawn_elite_group(s, (int)s->oe_kind[i]);
    }
    if (s->wave == BT_WAVES) {
        /* run_data.gd:603-621 + wave_manager.gd:114-121: the final wave spawns
         * `bosses_spawn`, i.e. difficulty_5_effect_4's double_boss pair under
         * current_difficulty >= 5 and a single boss below it. */
        int nb = (int)BT_ZONE_NBOSSES[s->zone];
        if (nb > bt_boss_count(s->difficulty)) nb = bt_boss_count(s->difficulty);
        if (nb > 0) bt_spawn_boss_group(s, (int)s->boss_kind[0],
                                        nb > 1 ? (int)s->boss_kind[1] : -1, nb);
    } else if (s->endless) {
        /* Endless waves reuse the wave-20 resource every 10th wave (base index 19)
         * and then spawn 2 bosses + an extra endless-elite group, exactly like the
         * final-wave set above (wave_manager.gd:76-90). */
        bt_spawn_wave_extras_endless(s);
    }
}

/* Nearest-enemy-projectile cutoff for the observation's three projectile slots:
 * a projectile is reported only while its squared distance to the player is
 * below this.  The bridge mod's own observer uses exactly this value
 * (bridge/mod/.../rl_obs.gd PROJ_MAX_D2 = 70000.0, documented in
 * bridge/state_contract.json obs[68..76]); the two must stay equal or the policy
 * trained here would read different projectile slots in the game. */
#ifndef BT_OBS_PROJ_MAX_D2
#define BT_OBS_PROJ_MAX_D2 70000.0f
#endif

/* Effective-stat accessor (defined later in this file, next to the observable
 * field sync): the un-gained-in-storage, gained-on-read stat value that
 * Utils.get_stat(stat_hash, 0) returns.  Declared here because bt_core_observe
 * needs it for the armor field. */
BT_HD static float bt_core_stat_read(BT_DEVICE BtState* s, int id);

/* item_service.gd:578-586 get_upgrade_data: when the run owns the
 * level_upgrades_modifications effect (barnacle +35, captain +100) the offer is
 * DUPLICATED and every effect value is replaced by
 *   int(effect.value * (1.0 + level_upgrades_modifications / 100.0))
 * at generation time, so the shown magnitude (obs[27..34]) AND the applied stat
 * both use the modified value.  The source's `/100.0` and `1.0 + ...` are
 * binary64, and int() truncates toward zero. */
BT_HD static float bt_upgrade_offer_value(BT_DEVICE BtState* s, float base) {
    float mod = s->scalar_effect[BT_ISTR_LEVEL_UPGRADES_MODIFICATIONS];
    if (mod == 0.0f) return base;
    BtRngF64 v = bt_rf64_mul(bt_rf64_from_float(base), bt_rf64_one_plus_pct(mod));
    return (float)bt_rf64_to_int(v);
}

/* Encode the observation vector: exactly BT_OBS_SIZE floats into `o`. */
BT_HD int bt_action_legal(BT_DEVICE BtState* s, int id);
BT_HD static float bt_shop_steal_caught_chance(BT_DEVICE BtState* s, int slot);
BT_HD static int bt_weapon_can_combine(BT_DEVICE BtState* s, int slot);
BT_HD static int bt_obs_v7_crate_recycle_value(BT_DEVICE BtState* s);
BT_HD static int bt_weapon_valid(unsigned short id);
BT_HD static int bt_weapon_slot_cap(BT_DEVICE BtState* s);
BT_HD static int bt_weapon_slot_available(BT_DEVICE BtState* s, unsigned short id);
BT_HD static int bt_meca_offer_live(BT_DEVICE BtState* s, int slot);
BT_HD static double bt_meca_dismantle_units(BT_DEVICE BtState* s, int slot);
BT_HD static int bt_meca_can_dismantle(BT_DEVICE BtState* s, int slot);
BT_HD static int bt_meca_can_mechanize_option(BT_DEVICE BtState* s, int slot);
BT_HD static int bt_crate_can_take_weapon(BT_DEVICE BtState* s);
BT_HD static float bt_get_structure_attack_speed(BT_DEVICE BtState* s);
BT_HD static int bt_enemy_hit_percent_taken(BT_DEVICE BtState* s, int j);
BT_HD static int bt_evo_meca_only(BT_DEVICE BtState* s);
BT_HD static int bt_evo_mutant_only(BT_DEVICE BtState* s);
BT_HD static int bt_mut_item_copies(BT_DEVICE BtState* s, int it);
BT_HD static void bt_obs_v8_weapon_summary(BT_DEVICE BtState* s, BT_DEVICE float* out);

/* Shared v7 observation encoders (CPU bt_core_observe + GPU btgo_observe_warp).
 * Sources: docs/brotato_obs_audit.md H1..H13 + P1 + DLC2 Meca (P12/SH11/W13/U07). */
#define BT_OBS_V7_BASE          (BT_OBS_SIZE - BT_OBS_T_V7 - BT_OBS_T_V8)
#define BT_OBS_V7_STATS_BASE    (BT_OBS_V7_BASE)
#define BT_OBS_V7_CAPS_BASE     (BT_OBS_V7_STATS_BASE + BT_OBS_T_V7_STATS)
#define BT_OBS_V7_HIT_BASE      (BT_OBS_V7_CAPS_BASE + BT_OBS_T_V7_CAPS)
#define BT_OBS_V7_LVL_BASE      (BT_OBS_V7_HIT_BASE + BT_OBS_T_V7_HITPROT)
#define BT_OBS_V7_ENEXT_BASE    (BT_OBS_V7_LVL_BASE + BT_OBS_T_V7_LVLEXT)
#define BT_OBS_V7_BOSS_BASE     (BT_OBS_V7_ENEXT_BASE + BT_OBS_T_V7_ENEXT)
#define BT_OBS_V7_PVEL_BASE     (BT_OBS_V7_BOSS_BASE + BT_OBS_T_V7_BOSS)
#define BT_OBS_V7_MAT_BASE      (BT_OBS_V7_PVEL_BASE + BT_OBS_T_V7_PROJVEL)
#define BT_OBS_V7_CONS_BASE     (BT_OBS_V7_MAT_BASE + BT_OBS_T_V7_MAT)
#define BT_OBS_V7_WAVE_BASE     (BT_OBS_V7_CONS_BASE + BT_OBS_T_V7_CONSEXT)
#define BT_OBS_V7_BIRTH_BASE    (BT_OBS_V7_WAVE_BASE + BT_OBS_T_V7_WAVEEXT)
#define BT_OBS_V7_ENKIND_BASE   (BT_OBS_V7_BIRTH_BASE + BT_OBS_T_V7_BIRTH)
#define BT_OBS_V7_HAZARD_BASE   (BT_OBS_V7_ENKIND_BASE + BT_OBS_T_V7_ENKIND)
#define BT_OBS_V7_HAZARD_TOTAL  (BT_MAX_HOLES + 2 * BT_PUDDLE_SLOTS)
#define BT_OBS_V7_CANCOMB_BASE  (BT_OBS_V7_HAZARD_BASE + BT_OBS_T_V7_HAZARD)
#define BT_OBS_V7_ENSECTOR_BASE (BT_OBS_V7_CANCOMB_BASE + BT_OBS_T_V7_WPNCANCOMB)
#define BT_OBS_V7_TREES_BASE    (BT_OBS_V7_ENSECTOR_BASE + BT_OBS_T_V7_ENSECTOR)
#define BT_OBS_V7_PENDING_BASE  (BT_OBS_V7_TREES_BASE + BT_OBS_T_V7_TREES)
#define BT_OBS_V7_CRATEREC_BASE (BT_OBS_V7_PENDING_BASE + BT_OBS_T_V7_PENDING)
#define BT_OBS_V7_SECSTATS_BASE (BT_OBS_V7_CRATEREC_BASE + BT_OBS_T_V7_CRATEREC)
#define BT_OBS_V7_MECARES_BASE  (BT_OBS_V7_SECSTATS_BASE + BT_OBS_T_V7_SECSTATS)
#define BT_OBS_V7_SHOPMECA_BASE (BT_OBS_V7_MECARES_BASE + BT_OBS_T_V7_MECA_RES)
#define BT_OBS_V7_WPNMECA_BASE  (BT_OBS_V7_SHOPMECA_BASE + BT_OBS_T_V7_SHOP_MECA)
#define BT_OBS_V7_CRATEMECA_BASE (BT_OBS_V7_WPNMECA_BASE + BT_OBS_T_V7_WPN_MECA)

/* Shared v8 observation base offsets (737..874, 138 floats). */
#define BT_OBS_V8_BASE          (BT_OBS_SIZE - BT_OBS_T_V8)
#define BT_OBS_V8_STRUCT_BASE   (BT_OBS_V8_BASE)
#define BT_OBS_V8_ECON_BASE     (BT_OBS_V8_STRUCT_BASE + BT_OBS_T_V8_STRUCT)
#define BT_OBS_V8_ENEXT_BASE    (BT_OBS_V8_ECON_BASE + BT_OBS_T_V8_ECON)
#define BT_OBS_V8_STANCE_BASE   (BT_OBS_V8_ENEXT_BASE + BT_OBS_T_V8_ENEXT)
#define BT_OBS_V8_WPNSUM_BASE   (BT_OBS_V8_STANCE_BASE + BT_OBS_T_V8_STANCE)
#define BT_OBS_V8_PROJ_BASE     (BT_OBS_V8_WPNSUM_BASE + BT_OBS_T_V8_WPNSUM)
#define BT_OBS_V8_PET_BASE      (BT_OBS_V8_PROJ_BASE + BT_OBS_T_V8_PROJ)
#define BT_OBS_V8_DIG_BASE      (BT_OBS_V8_PET_BASE + BT_OBS_T_V8_PET)
#define BT_OBS_V8_POACHER_BASE  (BT_OBS_V8_DIG_BASE + BT_OBS_T_V8_DIG)
#define BT_OBS_V8_MUT_BASE      (BT_OBS_V8_POACHER_BASE + BT_OBS_T_V8_POACHER)
#define BT_OBS_V8_SPEC_BASE     (BT_OBS_V8_MUT_BASE + BT_OBS_T_V8_MUT)

BT_HD static inline float bt_obs_v7_stat(BT_DEVICE BtState* s, int k) {
    switch (k) {
    case 0:  return bt_core_stat_read(s, 3) / 100.0f;   /* stat_speed */
    case 1:  return bt_core_stat_read(s, 4) / 100.0f;   /* stat_dodge */
    case 2:  return bt_core_stat_read(s, 5) / 100.0f;   /* stat_percent_damage */
    case 3:  return bt_core_stat_read(s, 6) / 20.0f;    /* stat_melee_damage */
    case 4:  return bt_core_stat_read(s, 7) / 20.0f;    /* stat_ranged_damage */
    case 5:  return bt_core_stat_read(s, 8) / 20.0f;    /* stat_elemental_damage */
    case 6:  return bt_core_stat_read(s, 9) / 100.0f;   /* stat_crit_chance */
    case 7:  return bt_core_stat_read(s, 13) / 100.0f;  /* stat_curse */
    case 8:  return bt_core_stat_read(s, 15) / 100.0f;  /* stat_attack_speed */
    case 9:  return bt_core_stat_read(s, 16) / 20.0f;   /* stat_engineering */
    case 10: return bt_core_stat_read(s, 17) / 100.0f;  /* stat_lifesteal */
    case 11: return bt_core_stat_read(s, 18) / 200.0f;  /* stat_range */
    default: return bt_core_stat_read(s, 19) / 100.0f;  /* stat_evolution */
    }
}

BT_HD static inline float bt_obs_v7_cap(BT_DEVICE BtState* s, int k) {
    if (k == 0) return bt_stat_cap(4, s->stat_cap[4]) / 100.0f;
    if (k == 1) {
        float hc = bt_stat_cap(0, s->stat_cap[0]);
        return hc < 1e8f ? (hc / 64.0f) : 0.0f;
    }
    float sc = bt_stat_cap(3, s->stat_cap[3]);
    if (k == 2) return sc < 1e8f ? 1.0f : 0.0f;
    return sc < 1e8f ? (sc / 100.0f) : 0.0f;
}

BT_HD static inline float bt_obs_v7_hitprot(BT_DEVICE BtState* s) {
    if (s->phase == 1) {
        int n = (int)s->scalar_effect[BT_ISTR_HIT_PROTECTION];
        return n > 0 ? (float)n / 10.0f : 0.0f;
    }
    return (float)s->hit_prot / 10.0f;
}

BT_HD static inline float bt_obs_v7_lvlext(BT_DEVICE BtState* s, int slot, int is_val) {
    unsigned short off = s->lvl_offers[slot];
    if (off == (unsigned short)BT_UPGRADE_SLOT_OFFER) {
        return is_val ? (BT_UPGRADE_SLOT_VALUE / 60.0f) : 0.0f;
    }
    int row = bt_lvl_offer_row(off);
    if (row < 0) return 0.0f;
    if (!is_val) return (float)BT_UPGRADES[row].tier / 4.0f;
    float raw = BT_UPGRADES[row].value;
    float v = s->phase == 2 ? bt_upgrade_offer_value(s, raw) : raw;
    return v / 60.0f;
}

/* eevo codes match BT_EVO_MECA=1 / BT_EVO_MUTANT=2 (verified by static_assert
 * after brotato_enemy_evolution.h is included). */
BT_HD static inline float bt_obs_v7_enemy_ext(BT_DEVICE BtState* s, int e, int f) {
    if (f == 0) return s->eelite[e] == 2 ? 1.0f : 0.0f;
    if (f == 1) return s->ecurse[e] != 0 ? 1.0f : 0.0f;
    if (f == 2) return s->eburn[e] > 0.0f ? 1.0f : 0.0f;
    if (f == 3) return s->eevo[e] == 1 ? 1.0f : (s->eevo[e] == 2 ? -1.0f : 0.0f);
    if (f == 4) return s->edecay[e] < (bt_decay_t)0.0 ? 1.0f : 0.0f;
    float v = f == 5 ? s->e_cmdvx[e] : s->e_cmdvy[e];
    /* enemy.gd:157-162: a hit can change time after movement. Only rescale
     * the movement component, never knockback or an already scaled command. */
    float applied = s->e_cmd_factor[e] > 0.0f ? s->e_cmd_factor[e] : 1.0f;
    if (applied != s->enemy_time_factor) {
        float kb = f == 5 ? s->e_cmd_kbx[e] : s->e_cmd_kby[e];
        v = (v - kb) * (s->enemy_time_factor / applied) + kb;
    }
    return v / 500.0f;
}

/* conkind codes match BT_CONS_FRUIT=0, ITEM_BOX=1, LEGENDARY_BOX=2,
 * POISONED_FRUIT=7 (verified by static_assert after brotato_loot.h). */
BT_HD static inline float bt_obs_v7_cons_kind_code(unsigned char kind) {
    if (kind == 0u) return 1.0f;
    if (kind == 1u) return 2.0f;
    if (kind == 2u) return 3.0f;
    if (kind == 7u) return -1.0f;
    return 0.5f;
}

BT_HD static inline float bt_obs_v7_wave_ext(BT_DEVICE BtState* s, int k) {
    if (k == 0) return (s->phase != 1 && s->is_horde_wave) ? 1.0f : 0.0f;
    if (k == 1) return (s->phase != 1 && s->wave_fog) ? 1.0f : 0.0f;
    int next_w = s->wave + 1;
    int in_range = (s->endless || next_w <= BT_WAVES) ? 1 : 0;
    if (k == 2) {
        int has_sched = in_range && bt_wave_has_elite_event(s, next_w, 0);
        int has_extra = (s->pending_extra_elite >= 0 || s->pending_steal_elite_count > 0) ? 1 : 0;
        return (has_sched || has_extra) ? 1.0f : 0.0f;
    }
    if (k == 3) return (in_range && bt_wave_has_elite_event(s, next_w, 1)) ? 1.0f : 0.0f;
    return (next_w == BT_WAVES || (s->endless && next_w > BT_WAVES && (next_w % 10) == 0))
        ? 1.0f : 0.0f;
}

/* H11 filter: active enemy/boss red-cross birth warnings (exclude trees,
 * charmed summons, structures and pets). */
BT_HD static inline int bt_obs_v7_birth_is_enemy(BT_DEVICE const BtBirth* b) {
    return b->active != 0u && b->bclass == 0u && b->neutral == 0u && b->charmed_by < 0;
}

/* H12: canonical BT_KINDS index + 1 (1..128, exact in bf16; 0 = empty). */
BT_HD static inline float bt_obs_v7_enemy_kind(BT_DEVICE BtState* s, int e) {
    unsigned char k = s->ekind[e];
    return k < (unsigned char)BT_NKINDS ? (float)((unsigned int)k + 1u) : 0.0f;
}

/* H13 unified terrain hazard pool [0..BT_OBS_V7_HAZARD_TOTAL):
 *   [0, BT_MAX_HOLES)                         -> Hole (type 1, r = BT_HOLE_RADIUS = 70)
 *   [BT_MAX_HOLES, +BT_PUDDLE_SLOTS)          -> AcidPuddle (type 2, r = 40 small / 80 normal)
 *   [BT_MAX_HOLES+BT_PUDDLE_SLOTS, +SLOTS)    -> PetrolPuddle (type 3, r = 45 small / 90 normal)
 * Radii match BT_PUDDLE_RADIUS[t] * BT_PUDDLE_SMALL/NORMAL[t] (verified in tests). */
BT_HD static inline int bt_obs_v7_hazard_at(BT_DEVICE BtState* s, int idx,
        float* htype, float* hx, float* hy, float* hr) {
    if (idx < BT_MAX_HOLES) {
        if (idx >= (int)s->hole_n) return 0;
        *htype = 1.0f;
        *hx = s->hole_x[idx];
        *hy = s->hole_y[idx];
        *hr = BT_HOLE_RADIUS;
        return 1;
    }
    int p = idx - BT_MAX_HOLES;
    int t = p < BT_PUDDLE_SLOTS ? 0 : 1;
    int k = t == 0 ? p : (p - BT_PUDDLE_SLOTS);
    if (k < 0 || k >= BT_PUDDLE_SLOTS || s->pud_state[t][k] != 1u) return 0;
    *htype = t == 0 ? 2.0f : 3.0f;
    *hx = s->pud_x[t][k];
    *hy = s->pud_y[t][k];
    *hr = t == 0
        ? (s->pud_small[0][k] ? 40.0f : 80.0f)
        : (s->pud_small[1][k] ? 45.0f : 90.0f);
    return 1;
}

/* E10: algebraic 8-octant partition around player (zero trig -> CPU/GPU/Godot bit-exact). */
BT_HD static inline int bt_obs_v7_sector(float dx, float dy) {
    float adx = dx < 0.0f ? -dx : dx;
    float ady = dy < 0.0f ? -dy : dy;
    return (dy < 0.0f ? 4 : 0) | (dx < 0.0f ? 2 : 0) | (ady > adx ? 1 : 0);
}

/* S10: 9 combat core secondary stats (matching SecondaryStatContainer / Utils.get_stat). */
BT_HD static inline float bt_obs_v7_secstat(BT_DEVICE BtState* s, int k) {
    switch (k) {
    case 0: return s->scalar_effect[BT_ISTR_PICKUP_RANGE] / 200.0f;
    case 1: return (s->scalar_effect[BT_ISTR_EXPLOSION_DAMAGE] *
                    (s->gain_explosion_damage > 0.0f ? s->gain_explosion_damage : 1.0f)) / 100.0f;
    case 2: return s->scalar_effect[BT_ISTR_EXPLOSION_SIZE] / 100.0f;
    case 3: return s->scalar_effect[BT_ISTR_BOUNCE] / 5.0f;
    case 4: return s->scalar_effect[BT_ISTR_PIERCING] / 5.0f;
    case 5: return (s->scalar_effect[BT_ISTR_PIERCING_DAMAGE] *
                    (s->gain_piercing_damage > 0.0f ? s->gain_piercing_damage : 1.0f)) / 100.0f;
    case 6: return (s->scalar_effect[BT_ISTR_DAMAGE_AGAINST_BOSSES] *
                    (s->gain_damage_against_bosses > 0.0f ? s->gain_damage_against_bosses : 1.0f)) / 100.0f;
    case 7: return s->scalar_effect[BT_ISTR_CONSUMABLE_HEAL] / 20.0f;
    default: return s->scalar_effect[BT_ISTR_KNOCKBACK] / 20.0f;
    }
}

/* SH11: shop slot i DLC2 mechanized offer fields (7 floats; zero outside shop or non-meca). */
BT_HD static inline float bt_obs_v7_shop_meca(BT_DEVICE BtState* s, int slot, int f) {
    if (s->phase != 1 || !bt_meca_offer_live(s, slot)) return 0.0f;
    switch (f) {
    case 0: return 1.0f;
    case 1: return bt_meca_dismantle_units(s, slot) / 100.0f;
    case 2: return bt_meca_can_dismantle(s, slot) ? 1.0f : 0.0f;
    case 3: return (float)((unsigned int)s->shop_mopt_stat[slot][0] + 1u) / 20.0f;
    case 4: return (float)s->shop_mopt_val[slot][0] / 20.0f;
    case 5: return (float)((unsigned int)s->shop_mopt_stat[slot][1] + 1u) / 20.0f;
    default: return (float)s->shop_mopt_val[slot][1] / 20.0f;
    }
}

/* W13: owned weapon slot i DLC2 mechanization state & shop preview (8 floats). */
BT_HD static inline float bt_obs_v7_wpn_meca(BT_DEVICE BtState* s, int slot, int f) {
    if (slot < 0 || slot >= (int)s->wpn_count || s->wpn_id[slot] == BT_WEAPON_NONE) return 0.0f;
    if (f == 0) return s->wpn_meca[slot] ? 1.0f : 0.0f;
    if (f == 1) return (float)s->wpn_meca_rank[slot] / 8.0f;
    if (f == 2) return (float)s->wpn_meca_power[slot] / 20.0f;
    if (f == 3) return bt_meca_can_mechanize_option(s, slot) ? 1.0f : 0.0f;
    if (s->phase != 1 || !s->wpn_mopt_ok[slot]) return 0.0f;
    if (f == 4) return (float)((unsigned int)s->wpn_mopt_stat[slot][0] + 1u) / 20.0f;
    if (f == 5) return (float)s->wpn_mopt_val[slot][0] / 20.0f;
    if (f == 6) return (float)((unsigned int)s->wpn_mopt_stat[slot][1] + 1u) / 20.0f;
    return (float)s->wpn_mopt_val[slot][1] / 20.0f;
}

/* U07: crate weapon mechanization (can_take_opt1 + two EffectOption previews). */
BT_HD static inline float bt_obs_v7_crate_meca(BT_DEVICE BtState* s, int k) {
    if (s->phase != 2 || s->crate_kind != BT_SHOP_WEAPON || !s->crate_meca) return 0.0f;
    if (k == 0) return bt_crate_can_take_weapon(s) ? 1.0f : 0.0f;
    if (k == 1) return (float)((unsigned int)s->crate_mopt_stat[0] + 1u) / 20.0f;
    if (k == 2) return (float)s->crate_mopt_val[0] / 20.0f;
    if (k == 3) return (float)((unsigned int)s->crate_mopt_stat[1] + 1u) / 20.0f;
    return (float)s->crate_mopt_val[1] / 20.0f;
}

BT_HD static inline float bt_obs_health(BT_DEVICE BtState* s) {
    /* player.gd:481-492, run_data.gd:646. Gold has no maximum. */
    if (s->scalar_effect[BT_ISTR_MATERIALS_AS_HEALTH] > 0.0f)
        return s->materials / BT_START_MATERIALS;
    return (s->phase == 1 ? s->max_hp : s->hp) / s->max_hp;
}

BT_HD static inline int bt_obs_enemy(BT_DEVICE BtState* s, int i) {
    return s->ealive[i] && !s->eneutral[i] && !s->e_charmed[i];
}

BT_HD static inline int bt_obs_key_less(float d1, int p1, float d2, int p2) {
    if (d1 < d2) return 1;
    if (d1 > d2) return 0;
    return p1 < p2;
}

BT_HD static inline int bt_obs_v8_struct_type(BT_DEVICE BtState* s, int p) {
    unsigned short row = s->pet_row[p];
    unsigned char op = s->pet_opcode[p];
    if (row < (unsigned short)BT_NITEM_EFF_ROWS) {
        BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[row];
        if (op == BT_ITEMEFF_TURRET && E->is_spawning) return 3;
        if (E->stats < (unsigned short)BT_NITEM_WSTATS &&
            BT_ITEM_WSTATS[E->stats].is_healing) return 2;
    }
    if (op == BT_ITEMEFF_TURRET || op == BT_ITEMEFF_BUILDER_TURRET) return 1;
    return 4;
}

BT_HD static inline float bt_obs_v8_struct_cd(BT_DEVICE BtState* s, int p) {
    float cd = s->pet_cd[p];
    if (!(cd > 0.0f) || cd >= 1.0e8f) return 0.0f;
    return bt_clampf(s->pet_timer[p] / cd, 0.0f, 1.0f);
}

BT_HD static inline float bt_obs_v8_pet_state(BT_DEVICE BtState* s, int p) {
    unsigned char op = s->pet_opcode[p];
    if (op == BT_ITEMEFF_HUNGRY_HUNGRY_DINOSAUR) {
        unsigned short fx = s->pet_fx[p];
        if (fx < (unsigned short)BT_MAX_SUMMON_FX)
            return (float)s->summon_fx[fx].fruits_eaten / 20.0f;
        return 0.0f;
    }
    if (op == BT_ITEMEFF_SCAPEGOAT) {
        if (s->pet_dead[p]) return 0.0f;
        if (s->pet_maxhp[p] > 0.0f)
            return bt_clampf(s->pet_hp[p] / s->pet_maxhp[p], 0.0f, 1.0f);
        return 1.0f;
    }
    float cd = s->pet_cd[p];
    if (!(cd > 0.0f) || cd >= 1.0e8f) return 0.0f;
    return bt_clampf(s->pet_timer[p] / cd, 0.0f, 1.0f);
}

BT_HD static inline float bt_obs_v8_econ(BT_DEVICE BtState* s, int k) {
    switch (k) {
    case 0: return (float)s->bonus_gold / 100.0f;
    case 1: {
        bt_clock_t t = s->time_left;
        if (t < (bt_clock_t)0.0f) t = (bt_clock_t)0.0f;
        return (float)t / 60.0f;
    }
    case 2: return s->scalar_effect[BT_ISTR_XP_GAIN] / 100.0f;
    case 3: return s->scalar_effect[BT_ISTR_GAIN_PCT_GOLD_START_WAVE] / 100.0f;
    case 4: return s->scalar_effect[BT_ISTR_GOLD_DROPS] / 100.0f;
    case 5: return s->scalar_effect[BT_ISTR_RECYCLING_GAINS] / 100.0f;
    case 6: return s->scalar_effect[BT_ISTR_ITEMS_PRICE] / 100.0f;
    case 7: return s->scalar_effect[BT_ISTR_WEAPONS_PRICE] / 100.0f;
    case 8: return s->scalar_effect[BT_ISTR_ENEMY_HEALTH] / 100.0f;
    case 9: return s->scalar_effect[BT_ISTR_ENEMY_DAMAGE] / 100.0f;
    case 10: return s->scalar_effect[BT_ISTR_ENEMY_SPEED] / 100.0f;
    default: return s->scalar_effect[BT_ISTR_NUMBER_OF_ENEMIES] / 100.0f;
    }
}

BT_HD static inline float bt_obs_v8_enemy_vuln(BT_DEVICE BtState* s, int e) {
    return (float)bt_enemy_hit_percent_taken(s, e) / 300.0f;
}

BT_HD static inline float bt_obs_v8_enemy_hp_squash(BT_DEVICE BtState* s, int e) {
    float hp = s->ehp[e] > 0.0 ? (float)s->ehp[e] : 0.0f;
    if (hp >= 1.0e30f) return 1.0f;
    return hp / (hp + 100.0f);
}

BT_HD static inline float bt_obs_v8_stance(BT_DEVICE BtState* s, int k) {
    switch (k) {
    case 0: return s->moving_bonuses_applied ? 1.0f : 0.0f;
    case 1: return s->not_moving_bonuses_applied ? 1.0f : 0.0f;
    case 2:
        if (s->scalar_effect[BT_ISTR_MATERIALS_AS_HEALTH] > 0.0f) return 1.0f;
        if (s->scalar_effect[BT_ISTR_DAMAGE_TAKEN_ON_MATERIALS] > 0.0f) return 0.5f;
        return 0.0f;
    case 3: return s->max_hp > 0.0f ? (s->hp / s->max_hp) : 0.0f;
    case 4: return s->half_wave_converted ? 1.0f : 0.0f;
    default:
        return s->gold_step_interval > 0
            ? ((float)s->gold_step_count / (float)s->gold_step_interval) : 0.0f;
    }
}

BT_HD static inline float bt_obs_v8_bh_intensity(BT_DEVICE BtState* s) {
    if (s->phase == 1 || !s->bh_active || !(s->bh_spawn_rate > 0.0)) return 0.0f;
    return (float)s->bh_n / ((float)s->bh_spawn_rate * 20.0f);
}

BT_HD static inline float bt_obs_v8_evo_camp_lock(BT_DEVICE BtState* s) {
    if (bt_evo_meca_only(s)) return 1.0f;
    if (bt_evo_mutant_only(s)) return -1.0f;
    if (bt_evo_dual(s)) return 0.5f;
    return 0.0f;
}

BT_HD static inline float bt_obs_v8_poacher_kill_progress(BT_DEVICE BtState* s) {
    int ng = s->n_gwb;
    if (ng < 0) ng = 0;
    if (ng > 31) ng = 31;
    for (int g = 0; g < ng; g++) {
        if (s->gwb_every[g] > 0)
            return bt_clampf((float)s->gwb_kills[g] / (float)s->gwb_every[g], 0.0f, 1.0f);
    }
    return 0.0f;
}

BT_HD static inline float bt_obs_v8_spec(BT_DEVICE BtState* s, int k) {
    switch (k) {
    case 0: return (float)s->pending_steal_elite_count / 4.0f;
    case 1: return (float)(bt_wave_resource_index(s) + 1) / (float)BT_WAVES;
    case 2: return 1.0f + (float)s->generation.map_size / 100.0f;
    default: {
        int na = s->n_exg_active;
        if (na < 0) na = 0;
        if (na > BT_NITEM_EFF_ROWS) na = BT_NITEM_EFF_ROWS;
        int exg = 0;
        for (int a = 0; a < na; a++) {
            unsigned short row = s->exg_active[a];
            if (row < (unsigned short)BT_NITEM_EFF_ROWS && s->exg_count[row] > 0)
                exg += s->exg_count[row];
        }
        return (float)exg / 10.0f;
    }
    }
}

#if defined(__CUDACC__)
__attribute__((noinline))
#endif
BT_CORE_LINKAGE BT_HD void bt_core_observe(BT_DEVICE BtState* s, BT_DEVICE float* o) {
    if (o == 0) return;
    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = 0.0f;

    int b = 0;
    /* obs[0] = get_player_current_health / get_player_max_health
     * (rl_obs.gd:1064-1065,1080).  run_data.gd:295-298: current health is
     * players_data.current_health only while a wave is in progress
     * (wave_in_progress is cleared by on_wave_end at the shop transition,
     * run_data.gd:253) and the stat-layer max otherwise, so the shop phase
     * (core phase 1) always observes full health.  s->hp is the deferred
     * players_data.current_health; s->max_hp is the immediate stat layer both
     * here and in the denominator. */
    o[b++] = bt_obs_health(s);
    o[b++] = s->max_hp * 0.015625f;     /* /64 */
    o[b++] = s->regen / 30.0f;     /* /30 */
    /* armor / 20 with the ARMOR STAT (Utils.get_stat(stat_armor_hash, 0)), the
     * value the bridge mod reads at rl_obs.gd:974 - NOT the player's truncated
     * max_stats.armor (player.gd:353) the damage path uses.  These differ only
     * when the gained armor stat is fractional (a stat_gain modifier); the
     * damage path keeps using the truncated deferred p_armor (player.gd:353
     * max_stats.armor copied into current_stats.armor). */
    o[b++] = bt_core_stat_read(s, 2) / 20.0f;   /* /20 */
    o[b++] = s->px / BT_ARENA_W;
    o[b++] = s->py / BT_ARENA_H;
    o[b++] = s->iframe > 0.0f ? 1.0f : 0.0f;
    o[b++] = (float)s->phase;
    o[b++] = s->materials / 100.0f;
    o[b++] = (float)s->level / 20.0f;
    o[b++] = s->xp / (s->xp_need > 0.0f ? s->xp_need : 1.0f);
    for (int i = 0; i < 4; i++) {
        unsigned short index = s->shop_kind[i] == BT_SHOP_ITEM &&
            !(s->phase == 1 && !(s->shop_available & (1u << i))) ? s->shop_id[i] : 0;
        BT_CONST_PTR(BtItem) it = &BT_ITEMS[index];
        double price = bt_observe_shop_price(s, i);
        o[b++] = (float)it->tier / 4.0f;
        o[b++] = s->materials >= price ? 1.0f : 0.0f;
        int dom = 0; float mag = 0.0f;
        for (int e = 0; e < it->count; e++) {
            BT_CONST_PTR(BtItemEffect) ef = &BT_ITEM_EFFECTS[it->first + e];
            if (bt_fabsf(ef->value) > bt_fabsf(mag)) { mag = ef->value; dom = ef->stat; }
        }
        o[b++] = (float)dom / 10.0f;
        o[b++] = bt_clampf(mag / 10.0f, -1.0f, 1.0f);
    }
    for (int i = 0; i < 4; i++) {
        unsigned short off = s->lvl_offers[i];
        unsigned char st; float raw; int real_offer;
        int row = bt_lvl_offer_row(off);   /* off = BT_UPGRADES row + 1, 0 = absent */
        if (off == (unsigned short)BT_UPGRADE_SLOT_OFFER) {
            /* item_service.gd:550-556 single-offer case (weapon_slot_upgrades):
             * only slot 0 exists; the effect is a run-level scalar so it carries
             * BT_STAT_NONE and is never level_upgrades_modifications-scaled. */
            st = (unsigned char)BT_UPGRADE_SLOT_STAT; raw = BT_UPGRADE_SLOT_VALUE; real_offer = 1;
        } else if (row < 0) {
            /* absent slot (the source's hidden UI node): emit the core's own
             * empty-slot encoding, BT_UPGRADES[0]. */
            st = BT_UPGRADES[0].stat; raw = BT_UPGRADES[0].value; real_offer = 0;
        } else {
            st = BT_UPGRADES[row].stat; raw = BT_UPGRADES[row].value; real_offer = 1;
        }
        /* A real offer shown in phase 2 carries the modified value; the
         * empty-slot encoding (combat/shop) is the raw row. */
        float v = (s->phase == 2 && real_offer) ? bt_upgrade_offer_value(s, raw) : raw;
        o[b++] = (float)st / 12.0f;
        o[b++] = bt_clampf(v / 10.0f, -1.0f, 1.0f);
    }

    float cd[BT_MAX];
    int ci[BT_MAX];
    int n = 0;
    for (int i = bt_enemy_next(s, 0, 1); i < (int)s->e_used; i = bt_enemy_next(s, i + 1, 1)) {
        if (!bt_obs_enemy(s, i)) continue;
        float dx = s->ex[i] - s->px, dy = s->ey[i] - s->py;
        cd[n] = dx * dx + dy * dy; ci[n] = i; n++;
    }
    int out = n < BT_SLOTS ? n : BT_SLOTS;
    for (int sl = 0; sl < out; sl++) {
        int best = sl;
        for (int j = sl + 1; j < n; j++) if (cd[j] < cd[best]) best = j;
        if (best != sl) {
            float td = cd[sl]; cd[sl] = cd[best]; cd[best] = td;
            int ti = ci[sl]; ci[sl] = ci[best]; ci[best] = ti;
        }
        int e = ci[sl];
        o[b++] = (s->ex[e] - s->px) / BT_ARENA_W;
        o[b++] = (s->ey[e] - s->py) / BT_ARENA_H;
        o[b++] = s->ehp[e] / s->emax[e];
        o[b++] = s->edmg[e] / 10.0f;
        /* obs[39+5k] is the SOURCE's `enemy.is_elite` boolean
         * (rl_obs.gd:488-491 reads Enemy.is_elite; ItemEnemy.gd:5 declares it,
         * boss.gd:4 defaults it true), NOT the core's 3-valued kind class in
         * eelite[].  The two differ exactly for bosses: every shipped boss kind
         * overrides the inherited default off (predator.tscn:26 and
         * invoker.tscn:24 zone 1, eel.tscn:29 and dead_whale.tscn:29 zone 2 set
         * `is_elite = false`), while every elite kind's scene sets it true
         * (butcher/colossus/croc/gargoyle/mantis/mom/monk/rhino in the base
         * game + the 9 DLC elites).  Writing the raw class put a 2 into the
         * field for a wave-20 boss; the game writes 0. */
        o[b++] = (float)(s->eelite[e] == 1 ? 1 : 0);
        int eb = BT_OBS_V7_ENEXT_BASE + 7 * sl;
        for (int f = 0; f < 7; f++) o[eb + f] = bt_obs_v7_enemy_ext(s, e, f);
        o[BT_OBS_V7_ENKIND_BASE + sl] = bt_obs_v7_enemy_kind(s, e);
        o[BT_OBS_V8_ENEXT_BASE + 2 * sl + 0] = bt_obs_v8_enemy_vuln(s, e);
        o[BT_OBS_V8_ENEXT_BASE + 2 * sl + 1] = bt_obs_v8_enemy_hp_squash(s, e);
    }
    b += (BT_SLOTS - out) * 5;
    o[b++] = (float)s->wave / (float)BT_WAVES;
    /* Godot's Timer internal physics notification precedes the bridge/player
     * callbacks. At a movement-state snapshot the live timer has already
     * advanced for the upcoming step; paused level-up timers have not. */
    /* No -BT_DT: the clock tracks the game's timer frame for frame (the run
     * prologue and every wave restart consume their first frame). */
    bt_clock_t observed_time = s->time_left;
    if (observed_time < (bt_clock_t)0.0f) observed_time = (bt_clock_t)0.0f;
    /* rl_obs.gd:1193-1200 divides two GDScript floats (binary64) and narrows once into the
     * PoolRealArray, so the quotient must be built in binary64. */
    /* The bridge narrows BOTH operands to the PoolRealArray's float32 before
     * dividing (identified from the raw float32 dump: a float32 division matches
     * the engine 100/100 ticks while the double division then narrowed matches
     * only 61/100), so the quotient must be built in float32. */
    o[b++] = s->wave_duration > 0.0f
           ? ((float)observed_time / (float)s->wave_duration) : 0.0f;
    /* The live-enemy count feature keeps its historical 1/100 scale (the
     * authored cap), NOT 1/BT_MAX, which is now the endless pool bound. */
    /* Divide by the exact divisor: the bridge narrows a GDScript double division
     * and a float32 multiply by the 1/100 reciprocal differs by one ULP on ~2% of
     * counts (first seen at tick 135, enemy count 5). */
    o[b++] = (float)n / 100.0f;

    {
        /* Single pass over live enemy projectiles: maintain top-12 by (d2 asc,
         * idx asc). First <=3 within BT_OBS_PROJ_MAX_D2 populate v7 slots 0..2;
         * the next <=9 (full arena) populate v8 slots 3..11. */
        int pr_n = (int)s->pr_used;
        if (pr_n < 0) pr_n = 0;
        if (pr_n > BT_MAX_PROJ) pr_n = BT_MAX_PROJ;
        int top_i[12];
        float top_d[12];
        int top_n = 0, enemy_proj_cnt = 0, bh_proj_cnt = 0;
        for (int i = 0; i < pr_n; i++) {
            if (s->pralive[i] != 1) continue;
            if (s->prfriendly[i] && s->prsrc[i] == 0xFFFFu) continue;
            enemy_proj_cnt++;
            if (s->pr_bhgen[i] != BT_BH_NOT_HELL) bh_proj_cnt++;
            float dx = s->prx[i] - s->px, dy = s->pry[i] - s->py;
            float d = dx * dx + dy * dy;
            if (top_n == 12 && !bt_obs_key_less(d, i, top_d[11], top_i[11])) continue;
            int pos = top_n < 12 ? top_n++ : 11;
            while (pos > 0 && bt_obs_key_less(d, i, top_d[pos - 1], top_i[pos - 1])) {
                top_d[pos] = top_d[pos - 1];
                top_i[pos] = top_i[pos - 1];
                pos--;
            }
            top_d[pos] = d;
            top_i[pos] = i;
        }
        int proj_base = b;
        int k_near = 0;
        for (int sl = 0; sl < top_n && sl < 3; sl++) {
            if (!(top_d[sl] < BT_OBS_PROJ_MAX_D2)) break;
            int best = top_i[sl];
            o[proj_base + 3 * sl + 0] = (s->prx[best] - s->px) / BT_ARENA_W;
            o[proj_base + 3 * sl + 1] = (s->pry[best] - s->py) / BT_ARENA_H;
            o[proj_base + 3 * sl + 2] = s->prdmg[best] / 10.0f;
            o[BT_OBS_V7_PVEL_BASE + 2 * sl + 0] = s->prvx[best] / 500.0f;
            o[BT_OBS_V7_PVEL_BASE + 2 * sl + 1] = s->prvy[best] / 500.0f;
            k_near++;
        }
        b += 9;
        int ex_n = top_n - k_near;
        if (ex_n > 9) ex_n = 9;
        for (int sl = 0; sl < ex_n; sl++) {
            int idx = top_i[k_near + sl];
            int pb = BT_OBS_V8_PROJ_BASE + 5 * sl;
            o[pb + 0] = (s->prx[idx] - s->px) / BT_ARENA_W;
            o[pb + 1] = (s->pry[idx] - s->py) / BT_ARENA_H;
            o[pb + 2] = s->prvx[idx] / 500.0f;
            o[pb + 3] = s->prvy[idx] / 500.0f;
            o[pb + 4] = s->prdmg[idx] / 10.0f;
        }
        o[BT_OBS_V8_PROJ_BASE + 45] = (s->phase != 1 && s->bh_active) ? 1.0f : 0.0f;
        o[BT_OBS_V8_PROJ_BASE + 46] = (float)enemy_proj_cnt / 50.0f;
        o[BT_OBS_V8_PROJ_BASE + 47] = (float)bh_proj_cnt / 50.0f;
        o[BT_OBS_V8_PROJ_BASE + 48] = bt_obs_v8_bh_intensity(s);
    }

    {
        int best = -1; float bd = 1e18f;
        int cbest = -1; float cbd = 1e18f;
        for (int i = 0; i < (int)s->con_used; i++) {
            if (!s->conalive[i]) continue;
            float dx = s->conx[i] - s->px, dy = s->cony[i] - s->py;
            float d = dx * dx + dy * dy;
            if (d < bd) { bd = d; best = i; }
            if ((s->conkind[i] == 1u || s->conkind[i] == 2u) && d < cbd) {
                cbd = d; cbest = i;
            }
        }
        if (best >= 0) {
            o[b++] = (s->conx[best] - s->px) / BT_ARENA_W;
            o[b++] = (s->cony[best] - s->py) / BT_ARENA_H;
            o[BT_OBS_V7_CONS_BASE + 0] = bt_obs_v7_cons_kind_code(s->conkind[best]);
        } else { o[b++] = 0; o[b++] = 0; }
        if (cbest >= 0) {
            o[BT_OBS_V7_CONS_BASE + 1] = 1.0f;
            o[BT_OBS_V7_CONS_BASE + 2] = (s->conx[cbest] - s->px) / BT_ARENA_W;
            o[BT_OBS_V7_CONS_BASE + 3] = (s->cony[cbest] - s->py) / BT_ARENA_H;
            o[BT_OBS_V7_CONS_BASE + 4] = s->conkind[cbest] == 2u ? 1.0f : 0.0f;
        }
    }
    int tb = bt_weapon_observe_append(s, o, b);
    /* ---- Demon/endless block (v4 + v5 tail, BT_OBS_TARGET floats) --------
     * 161..164 stats/scale, 165..172 shop-owned state (offer lock flags, crate
     * offer), 173 level-up reroll price, 174..197 curated guide-item owned
     * counts, 198 the ban token budget and 199..202 the four level-up offer
     * presence flags (v5). */
    o[tb++] = s->harvest / 100.0f;             /* harvesting / 100 */
    o[tb++] = s->luck / 100.0f;                /* luck / 100 */
    {
        /* RunData.get_endless_factor(): 0 through wave 20, then the endless
         * scaling; squashed to [0,1) so the value stays bounded in endless. */
        double ef = bt_loot_endless_factor(s->wave);
        if (ef < 0.0f) ef = 0.0f;
        o[tb++] = ef / (1.0f + ef);
    }
    o[tb++] = (float)s->wave / 50.0f;         /* 1..1000: wave/50 = 0.02..20, wave/20 = 0.05..50, unclipped */
    /* shop-owned state (AuditShop): offer lock flags, the held crate offer and
     * the level-up reroll price.  shop_locked[i] is rank+1 (0 = unlocked), so
     * the observable is a 0/1 flag; the crate kind uses the same 0/1/2
     * encoding as the typed-offer block; ready == the crate offer exists (the
     * sim has no separate purchase-delay timer for it). */
    for (int li = 0; li < BT_OBS_T_LOCKS; li++) o[tb++] = s->shop_locked[li] ? 1.0f : 0.0f;
    o[tb++] = (float)s->crate_kind;
    o[tb++] = (s->crate_kind == BT_SHOP_ITEM || s->crate_kind == BT_SHOP_WEAPON)
        ? (float)((s->crate_id & BT_OBS_ID_LO_MASK) + 1u) : 0.0f;
    o[tb++] = s->crate_kind != BT_SHOP_NONE ? (float)s->crate_cursed : 0.0f;
    o[tb++] = s->crate_kind != BT_SHOP_NONE ? 1.0f : 0.0f;
    o[tb++] = (float)s->lvl_reroll_price;
    /* Only write nonzero counts; o[] was zero-filled at entry, avoiding ~280
     * float divisions per env step on unowned items. Also fuse M8 mutation sums. */
    {
        int mut_total = 0, mutatable_copies = 0;
        for (int gi = 0; gi < BT_OBS_T_ITEMS; gi++) {
            int owned = s->item_owned[gi];
            if (owned) {
                o[tb + gi] = (float)owned / (float)(owned + 4u);
                mutatable_copies += bt_mut_item_copies(s, gi);
            }
            int mut = s->item_mutant_owned[gi];
            if (mut > 0) mut_total += mut;
        }
        o[BT_OBS_V8_MUT_BASE + 0] = (float)s->tumor_mutations / 20.0f;
        o[BT_OBS_V8_MUT_BASE + 1] = (float)mut_total / 20.0f;
        o[BT_OBS_V8_MUT_BASE + 2] = (float)mutatable_copies / 20.0f;
        o[BT_OBS_V8_MUT_BASE + 3] = bt_obs_v8_evo_camp_lock(s);
    }
    tb += BT_OBS_T_ITEMS;
    o[tb++] = s->ban_mode ? (float)s->ban_tokens / (float)BT_BAN_MAX_TOKEN : 0.0f;
    for (int i = 0; i < BT_OBS_T_LVLOFF; i++)
        o[tb++] = bt_lvl_offer_present(s, i) ? 1.0f : 0.0f;
    /* High 7-bit buckets for categorical IDs > 128 so bf16 casts remain lossless. */
    for (int i = 0; i < BT_WEAPON_SLOTS; i++)
        o[tb++] = s->wpn_id[i] != BT_WEAPON_NONE ? (float)(s->wpn_id[i] >> BT_OBS_ID_HI_SHIFT) : 0.0f;
    for (int i = 0; i < 4; i++)
        o[tb++] = (s->shop_kind[i] == BT_SHOP_ITEM || s->shop_kind[i] == BT_SHOP_WEAPON)
            ? (float)(s->shop_id[i] >> BT_OBS_ID_HI_SHIFT) : 0.0f;
    o[tb++] = (s->crate_kind == BT_SHOP_ITEM || s->crate_kind == BT_SHOP_WEAPON)
        ? (float)(s->crate_id >> BT_OBS_ID_HI_SHIFT) : 0.0f;
    /* Gangster steal state (base_shop.gd:57,697-730; item_service.gd:1354-1359). */
    o[tb++] = (s->phase == 1 && s->shop_item_steals > 0) ? (float)s->shop_item_steals : 0.0f;
    for (int i = 0; i < 4; i++) {
        o[tb++] = (s->phase == 1 && bt_action_legal(s, BT_ACT_STEAL0 + i))
            ? bt_shop_steal_caught_chance(s, i) : 0.0f;
    }

    /* v7 observation completeness block (H1..H10, indices 489..586).
     * H5 (enext), H7 (projvel), H9 (consext) were already written during their
     * selection passes above; write H1, H2, H3, H4, H6, H8, H10 here. */
    for (int k = 0; k < BT_OBS_T_V7_STATS; k++)
        o[BT_OBS_V7_STATS_BASE + k] = bt_obs_v7_stat(s, k);
    for (int k = 0; k < BT_OBS_T_V7_CAPS; k++)
        o[BT_OBS_V7_CAPS_BASE + k] = bt_obs_v7_cap(s, k);
    o[BT_OBS_V7_HIT_BASE] = bt_obs_v7_hitprot(s);
    for (int i = 0; i < 4; i++) {
        o[BT_OBS_V7_LVL_BASE + 2 * i + 0] = bt_obs_v7_lvlext(s, i, 0);
        o[BT_OBS_V7_LVL_BASE + 2 * i + 1] = bt_obs_v7_lvlext(s, i, 1);
    }
    {
        /* H6: top-2 live boss/elite targets by (is_boss desc, dist_sq asc, slot asc). */
        int chosen0 = -1;
        for (int slot = 0; slot < 2; slot++) {
            int best = -1, best_pr = 2;
            float bd = 1e18f;
            for (int i = bt_enemy_next(s, 0, 1); i < (int)s->e_used; i = bt_enemy_next(s, i + 1, 1)) {
                if (i == chosen0 || !bt_obs_enemy(s, i)) continue;
                unsigned char el = s->eelite[i];
                if (el != 1u && el != 2u) continue;
                int pr = el == 2u ? 0 : 1;
                float dx = s->ex[i] - s->px, dy = s->ey[i] - s->py;
                float d = dx * dx + dy * dy;
                if (best < 0 || pr < best_pr || (pr == best_pr && d < bd)) {
                    best = i; best_pr = pr; bd = d;
                }
            }
            if (best < 0) break;
            int bb = BT_OBS_V7_BOSS_BASE + 5 * slot;
            o[bb + 0] = 1.0f;
            o[bb + 1] = s->eelite[best] == 2u ? 1.0f : 0.0f;
            o[bb + 2] = (s->ex[best] - s->px) / BT_ARENA_W;
            o[bb + 3] = (s->ey[best] - s->py) / BT_ARENA_H;
            o[bb + 4] = s->ehp[best] / s->emax[best];
            chosen0 = best;
        }
    }
    {
        /* H8: nearest floor material + floor count & total value. */
        int best = -1; float bd = 1e18f;
        int cnt = 0, val_sum = 0;
        for (int i = 0; i < BT_MAX_MAT; i++) {
            if (!s->matalive[i]) continue;
            cnt++;
            val_sum += (int)s->matval[i];
            float dx = s->matx[i] - s->px, dy = s->maty[i] - s->py;
            float d = dx * dx + dy * dy;
            if (d < bd) { bd = d; best = i; }
        }
        if (best >= 0) {
            o[BT_OBS_V7_MAT_BASE + 0] = (s->matx[best] - s->px) / BT_ARENA_W;
            o[BT_OBS_V7_MAT_BASE + 1] = (s->maty[best] - s->py) / BT_ARENA_H;
        }
        o[BT_OBS_V7_MAT_BASE + 2] = (float)cnt / 50.0f;
        o[BT_OBS_V7_MAT_BASE + 3] = (float)val_sum / 100.0f;
    }
    for (int k = 0; k < BT_OBS_T_V7_WAVEEXT; k++)
        o[BT_OBS_V7_WAVE_BASE + k] = bt_obs_v7_wave_ext(s, k);
    {
        /* H11: nearest 4 enemy birth red-cross warnings by (dist_sq asc, idx asc). */
        int nb = s->n_births;
        if (nb < 0) nb = 0;
        if (nb > BT_MAX_BIRTHS) nb = BT_MAX_BIRTHS;
        int chosen[4] = { -1, -1, -1, -1 };
        for (int slot = 0; slot < 4; slot++) {
            int best = -1;
            float bd = 0.0f;
            for (int i = 0; i < nb; i++) {
                if (i == chosen[0] || i == chosen[1] || i == chosen[2] || i == chosen[3]) continue;
                if (!bt_obs_v7_birth_is_enemy(&s->births[i])) continue;
                float dx = s->births[i].x - s->px, dy = s->births[i].y - s->py;
                float d = dx * dx + dy * dy;
                if (best < 0 || d < bd) { best = i; bd = d; }
            }
            if (best < 0) break;
            chosen[slot] = best;
            int bb = BT_OBS_V7_BIRTH_BASE + 4 * slot;
            float rem = s->births[best].timer;
            if (rem < 0.0f) rem = 0.0f;
            o[bb + 0] = 1.0f;
            o[bb + 1] = (s->births[best].x - s->px) / BT_ARENA_W;
            o[bb + 2] = (s->births[best].y - s->py) / BT_ARENA_H;
            o[bb + 3] = rem / 60.0f;
        }
    }
    {
        /* H13: nearest 4 terrain hazards (Hole / AcidPuddle / PetrolPuddle). */
        int chosen[4] = { -1, -1, -1, -1 };
        for (int slot = 0; slot < 4; slot++) {
            int best = -1;
            float bd = 0.0f;
            float btype = 0.0f, bx = 0.0f, by = 0.0f, br = 0.0f;
            for (int idx = 0; idx < BT_OBS_V7_HAZARD_TOTAL; idx++) {
                if (idx == chosen[0] || idx == chosen[1] || idx == chosen[2] || idx == chosen[3]) continue;
                float ht, hx, hy, hr;
                if (!bt_obs_v7_hazard_at(s, idx, &ht, &hx, &hy, &hr)) continue;
                float dx = hx - s->px, dy = hy - s->py;
                float d = dx * dx + dy * dy;
                if (best < 0 || d < bd) {
                    best = idx; bd = d;
                    btype = ht; bx = hx; by = hy; br = hr;
                }
            }
            if (best < 0) break;
            chosen[slot] = best;
            int hb = BT_OBS_V7_HAZARD_BASE + 4 * slot;
            o[hb + 0] = btype;
            o[hb + 1] = (bx - s->px) / BT_ARENA_W;
            o[hb + 2] = (by - s->py) / BT_ARENA_H;
            o[hb + 3] = br / 200.0f;
        }
    }
    /* P1 W12: per-slot weapon combine legality (bt_weapon_can_combine). */
    for (int k = 0; k < BT_OBS_T_V7_WPNCANCOMB; k++)
        o[BT_OBS_V7_CANCOMB_BASE + k] = bt_weapon_can_combine(s, k) ? 1.0f : 0.0f;
    {
        /* P1 E10 (8-sector live enemy threat density) + T01 (nearest tree & count)
         * + v8 M3 charmed allies summary. */
        int sec[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
        int tbest = -1, tcnt = 0;
        float tbd = 0.0f;
        int cbest = -1, ccnt = 0;
        float cbd = 0.0f;
        for (int i = bt_enemy_next(s, 0, 1); i < (int)s->e_used; i = bt_enemy_next(s, i + 1, 1)) {
            float dx = s->ex[i] - s->px, dy = s->ey[i] - s->py;
            if (s->eneutral[i]) {
                tcnt++;
                float d = dx * dx + dy * dy;
                if (tbest < 0 || bt_obs_key_less(d, i, tbd, tbest)) { tbest = i; tbd = d; }
            } else if (bt_obs_enemy(s, i)) {
                sec[bt_obs_v7_sector(dx, dy)]++;
            } else {
                ccnt++;
                float d = dx * dx + dy * dy;
                if (cbest < 0 || bt_obs_key_less(d, i, cbd, cbest)) { cbest = i; cbd = d; }
            }
        }
        for (int k = 0; k < 8; k++)
            o[BT_OBS_V7_ENSECTOR_BASE + k] = (float)sec[k] / 20.0f;
        if (tbest >= 0) {
            o[BT_OBS_V7_TREES_BASE + 0] = (s->ex[tbest] - s->px) / BT_ARENA_W;
            o[BT_OBS_V7_TREES_BASE + 1] = (s->ey[tbest] - s->py) / BT_ARENA_H;
        }
        o[BT_OBS_V7_TREES_BASE + 2] = (float)tcnt / 20.0f;
        if (ccnt > 0) {
            o[BT_OBS_V8_ENEXT_BASE + 12] = 1.0f;
            o[BT_OBS_V8_ENEXT_BASE + 13] = (float)ccnt / 10.0f;
            o[BT_OBS_V8_ENEXT_BASE + 14] = (s->ex[cbest] - s->px) / BT_ARENA_W;
            o[BT_OBS_V8_ENEXT_BASE + 15] = (s->ey[cbest] - s->py) / BT_ARENA_H;
        }
    }
    /* P1 U05: pending level-ups & pending crates. */
    o[BT_OBS_V7_PENDING_BASE + 0] = (s->pending_upgrades > 0 ? (float)s->pending_upgrades : 0.0f) / 5.0f;
    o[BT_OBS_V7_PENDING_BASE + 1] = (s->pending_items > 0 ? (float)s->pending_items : 0.0f) / 5.0f;
    /* P1 U06: open crate recycling value / 100. */
    o[BT_OBS_V7_CRATEREC_BASE] = (float)bt_obs_v7_crate_recycle_value(s) / 100.0f;
    /* P1 S10: 9 combat core secondary stats. */
    for (int k = 0; k < BT_OBS_T_V7_SECSTATS; k++)
        o[BT_OBS_V7_SECSTATS_BASE + k] = bt_obs_v7_secstat(s, k);
    /* DLC2 Meca block: P12 (2), SH11 (4x7), W13 (6x8), U07 (5). */
    o[BT_OBS_V7_MECARES_BASE + 0] = (float)s->meca_parts / 10.0f;
    o[BT_OBS_V7_MECARES_BASE + 1] = (float)s->pending_mutations / 5.0f;
    for (int i = 0; i < 4; i++)
        for (int f = 0; f < 7; f++)
            o[BT_OBS_V7_SHOPMECA_BASE + 7 * i + f] = bt_obs_v7_shop_meca(s, i, f);
    for (int i = 0; i < BT_SLOTS; i++)
        for (int f = 0; f < 8; f++)
            o[BT_OBS_V7_WPNMECA_BASE + 8 * i + f] = bt_obs_v7_wpn_meca(s, i, f);
    for (int k = 0; k < BT_OBS_T_V7_CRATE_MECA; k++)
        o[BT_OBS_V7_CRATEMECA_BASE + k] = bt_obs_v7_crate_meca(s, k);

    /* v8 M1 (friendly structures) + M6 (compact pets): single scan over pet_n. */
    {
        int pn = s->pet_n;
        if (pn < 0) pn = 0;
        if (pn > BT_MAX_PET) pn = BT_MAX_PET;
        if (pn > 0) {
            int st_total = 0, st_turrets = 0, st_gardens = 0, st_traps = 0;
            int st_idx[4];
            float st_d2[4];
            int st_n = 0;
            int pet_cnt = 0, pet_best = -1;
            float pet_bd = 0.0f;
            for (int p = 0; p < pn; p++) {
                if (!s->pet_alive[p]) continue;
                float dx = s->pet_x[p] - s->px, dy = s->pet_y[p] - s->py;
                float d = dx * dx + dy * dy;
                if (s->pet_isstruct[p]) {
                    if (s->pet_pool_pending[p]) continue;
                    st_total++;
                    int ty = bt_obs_v8_struct_type(s, p);
                    if (ty == 1 || ty == 2) st_turrets++;
                    else if (ty == 3) st_gardens++;
                    else st_traps++;
                    if (st_n == 4 && !bt_obs_key_less(d, p, st_d2[3], st_idx[3])) continue;
                    int pos = st_n < 4 ? st_n++ : 3;
                    while (pos > 0 && bt_obs_key_less(d, p, st_d2[pos - 1], st_idx[pos - 1])) {
                        st_d2[pos] = st_d2[pos - 1];
                        st_idx[pos] = st_idx[pos - 1];
                        pos--;
                    }
                    st_d2[pos] = d;
                    st_idx[pos] = p;
                } else {
                    pet_cnt++;
                    if (pet_best < 0 || bt_obs_key_less(d, p, pet_bd, pet_best)) {
                        pet_best = p;
                        pet_bd = d;
                    }
                }
            }
            o[BT_OBS_V8_STRUCT_BASE + 0] = (float)st_total / 20.0f;
            o[BT_OBS_V8_STRUCT_BASE + 1] = (float)st_turrets / 12.0f;
            o[BT_OBS_V8_STRUCT_BASE + 2] = (float)st_gardens / 8.0f;
            o[BT_OBS_V8_STRUCT_BASE + 3] = (float)st_traps / 12.0f;
            for (int sl = 0; sl < st_n; sl++) {
                int p = st_idx[sl];
                int sb = BT_OBS_V8_STRUCT_BASE + 4 + 4 * sl;
                o[sb + 0] = (float)bt_obs_v8_struct_type(s, p);
                o[sb + 1] = (s->pet_x[p] - s->px) / BT_ARENA_W;
                o[sb + 2] = (s->pet_y[p] - s->py) / BT_ARENA_H;
                o[sb + 3] = bt_obs_v8_struct_cd(s, p);
            }
            if (pet_cnt > 0) {
                o[BT_OBS_V8_PET_BASE + 0] = (float)pet_cnt / 10.0f;
                o[BT_OBS_V8_PET_BASE + 1] = (s->pet_x[pet_best] - s->px) / BT_ARENA_W;
                o[BT_OBS_V8_PET_BASE + 2] = (s->pet_y[pet_best] - s->py) / BT_ARENA_H;
                o[BT_OBS_V8_PET_BASE + 3] = bt_obs_v8_pet_state(s, pet_best);
            }
        }
        o[BT_OBS_V8_STRUCT_BASE + 20] = bt_get_structure_attack_speed(s) / 100.0f;
        o[BT_OBS_V8_STRUCT_BASE + 21] = bt_structure_range(s) / 200.0f;
    }
    /* v8 M2: bonus_gold, wave time_left_s, economy & enemy difficulty scalars. */
    for (int k = 0; k < BT_OBS_T_V8_ECON; k++)
        o[BT_OBS_V8_ECON_BASE + k] = bt_obs_v8_econ(s, k);
    /* v8 M3 tail: global enemy time-shift state. */
    o[BT_OBS_V8_ENEXT_BASE + 16] = s->enemy_time_factor;
    o[BT_OBS_V8_ENEXT_BASE + 17] = (float)s->enemy_slow_frames / 300.0f;
    /* v8 M4: movement stance, real survival resource, half-wave & step progress. */
    for (int k = 0; k < BT_OBS_T_V8_STANCE; k++)
        o[BT_OBS_V8_STANCE_BASE + k] = bt_obs_v8_stance(s, k);
    /* v8 M5: general weapon summary + extra weapon slots 7..24 aggregate. */
    bt_obs_v8_weapon_summary(s, o + BT_OBS_V8_WPNSUM_BASE);
    /* v8 M7a: compact dig sites (Archaeologist + Zone 2). */
    if (s->dig_site_n > 0) {
        int nd = (int)s->dig_site_n;
        if (nd > BT_MAX_DIG_SITES) nd = BT_MAX_DIG_SITES;
        int rem = 0, best = -1;
        float bd = 0.0f;
        for (int i = 0; i < nd; i++) {
            if (!s->dig_sites[i].active || s->dig_sites[i].dug_up) continue;
            rem++;
            float dx = s->dig_sites[i].x - s->px, dy = s->dig_sites[i].y - s->py;
            float d = dx * dx + dy * dy;
            if (best < 0 || bt_obs_key_less(d, i, bd, best)) { best = i; bd = d; }
        }
        if (rem > 0) {
            o[BT_OBS_V8_DIG_BASE + 0] = (float)rem / 4.0f;
            o[BT_OBS_V8_DIG_BASE + 1] = (s->dig_sites[best].x - s->px) / BT_ARENA_W;
            o[BT_OBS_V8_DIG_BASE + 2] = (s->dig_sites[best].y - s->py) / BT_ARENA_H;
            float dt = s->dig_sites[best].dig_time;
            o[BT_OBS_V8_DIG_BASE + 3] = dt > 0.0f
                ? bt_clampf(s->dig_sites[best].progress / dt, 0.0f, 1.0f) : 0.0f;
        }
    }
    /* v8 M7b: compact poacher zones (Poacher). */
    if (s->poacher_zone_n > 0) {
        int np = (int)s->poacher_zone_n;
        if (np > BT_MAX_POACHER_ZONES) np = BT_MAX_POACHER_ZONES;
        int best = -1, in_zone = 0;
        float bd = 0.0f;
        for (int i = 0; i < np; i++) {
            if (!s->poacher_zones[i].active) continue;
            float dx = s->poacher_zones[i].x - s->px, dy = s->poacher_zones[i].y - s->py;
            float d = dx * dx + dy * dy;
            if (d <= 350.0f * 350.0f) in_zone = 1;
            if (best < 0 || bt_obs_key_less(d, i, bd, best)) { best = i; bd = d; }
        }
        if (best >= 0) {
            o[BT_OBS_V8_POACHER_BASE + 0] = in_zone ? 1.0f : 0.5f;
            o[BT_OBS_V8_POACHER_BASE + 1] = (s->poacher_zones[best].x - s->px) / BT_ARENA_W;
            o[BT_OBS_V8_POACHER_BASE + 2] = (s->poacher_zones[best].y - s->py) / BT_ARENA_H;
        }
    }
    o[BT_OBS_V8_POACHER_BASE + 3] = bt_obs_v8_poacher_kill_progress(s);
    /* v8 M9: compact special counters (Gangster, Time Shifter, Explorer/Old, Fisherman). */
    for (int k = 0; k < BT_OBS_T_V8_SPEC; k++)
        o[BT_OBS_V8_SPEC_BASE + k] = bt_obs_v8_spec(s, k);
}

/* Per-phase action mask for Agent.action_mask (one byte per id, 1 = legal).
 * The head is phase-factored (brotato_state.h), so the mask has to name the same
 * conditions the game's own handlers refuse on; it is defined at the END of this
 * header, where every predicate it needs is visible. */
BT_HD void bt_action_mask(BT_DEVICE BtState* s, BT_DEVICE unsigned char* mask);
BT_HD void bt_core_reset(BT_DEVICE BtState* s);
BT_HD static void bt_progress_piggy_bank(BT_DEVICE BtState* s);

/* Configure a fresh run; profile and selected starting weapon persist on reset. */
/* audio_rng is explicit so this header compiles as C (the emscripten/web build
 * compiles the environment translation unit as C, where default arguments do not
 * exist).  C++ callers that historically omitted it keep the old 6-arg form via
 * the inline wrapper below; C callers use bt_core_init_rng(..., 1u). */
BT_CORE_LINKAGE BT_HD void bt_core_init_rng(BT_DEVICE BtState* s, bt_u64 seed, int zone, int shop_steps,
        unsigned short character, unsigned short starting_weapon,
        unsigned char audio_rng);
#if defined(__cplusplus)
BT_CORE_LINKAGE BT_HD void bt_core_init(BT_DEVICE BtState* s, bt_u64 seed, int zone, int shop_steps,
        unsigned short character, unsigned short starting_weapon) {
    bt_core_init_rng(s, seed, zone, shop_steps, character, starting_weapon, (unsigned char)1);
}
#endif
BT_CORE_LINKAGE BT_HD void bt_core_configure(BT_DEVICE BtState* s, bt_u64 seed, int zone, int shop_steps,
        unsigned short character, unsigned short starting_weapon,
        unsigned char audio_rng) {
    /* Init accepts uninitialized storage; subsequent resets only clear slots
     * that have actually been allocated. */
    s->e_used = BT_MAX;
    for (int word = 0; word < (BT_MAX + 31) / 32; word++)
        s->e_live_bits[word] = s->e_dying_bits[word] = s->e_hidden_bits[word] = 0u;
    s->pr_used = BT_MAX_PROJ;
    s->con_used = BT_MAX_CONS;
    s->mat_used = BT_MAX_MAT;
    s->wproj.used = BT_MAX_WPROJ;
    s->expl.used = BT_MAX_EXPL;
    s->character = character;
    s->starting_weapon = starting_weapon;
    s->audio_rng = audio_rng;   /* 1 = source audio draws; 0 = bridge-neutralized */
    /* both DLCs active (the v1.2 run this core models); brotato.h's optional
     * `evolution` key turns the DLC 2 rules off */
    s->evo_active = 1;
    s->disabled_shop_dlcs = 0;
    s->spawn_evo = 0;
    s->player_speed = BT_PLAYER_SPEED;
    s->wave_ovr = 0.0f;   /* table wave durations unless a replay hook sets it */
    /* Particle-RNG model: 1 (legacy) = the sim consumes the source's
     * CPUParticles2D per-particle draws; 0 = the bridge cleared every
     * CPUParticles2D's emitting flag.  bt_core_reset never clears it, so a
     * caller (env/harness/replay) sets 0 once after bt_core_init; the prologue
     * draws none of them (the player's running-smoke node only emits after a
     * landed run), and the exported bt_core_init arity stays unchanged. */
    s->particles_rng = 1;
    /* DebugService.invulnerable: campaign off by default.  The host puf_init /
     * harness sets it from the optional `invulnerable` [env] key AFTER
     * bt_core_init, and bt_core_reset never clears it (like `endless`), so it
     * persists across episodes. */
    s->invulnerable = 0;
    s->order_hurts = 1;
    s->spawn_rate = 3.0f;
    /* shop_items_container.gd:27-28 `_buy_delay_timer.wait_time = 0.05`: after a
     * completed purchase the container refuses every buy/steal for that Timer's
     * life, so the shop's post-purchase dead window is bt_timer_frames(0.05) = 4
     * frames (0.05 s at 60 Hz; the same value tests/brotato_determinism_hash.cpp
     * uses).  shop_steps <= 0 therefore selects the SOURCE delay, and an explicit
     * positive value overrides it. */
    s->shop_steps = shop_steps < 1 ? BT_SHOP_BUY_DELAY_TICKS : shop_steps;
    s->shop_action_budget = 0;
    s->shop_lock_toggle_cap = 0;
    s->ban_mode = 1;   /* rl_env.gd:34 default_settings() forces
                        * ProgressData.settings.ban_mode_toggled = true for every RL
                        * run, and rl_run.gd:467 copies that into uses_ban, so the
                        * game's ban button is live (the trace's shop_state shows
                        * ban_tokens 8 and an applied ban).  A caller that wants the
                        * ban UI off must clear it explicitly. */
    s->lock_default_items = 0;   /* fully unlocked profile (see the field comment) */
    s->zone = (zone < 0 || zone >= BT_ZONES) ? 0 : zone;
    s->seed = seed;
    s->rng_ready = 0;
    /* Endless is a run option (RunData.is_endless_run); campaign by default.
     * The host puf_init / puf_vec_create set it from the `endless` [env] key
     * AFTER bt_core_init, and bt_core_reset never clears it. */
    s->endless = 0;
    /* constant_projectile_option (progress_data.gd:479 default 1); the host sets
     * the optional [env] key after bt_core_init and bt_core_reset keeps it. */
    s->constant_projectile = 1;
    /* Starting wave: campaign wave 1 by default (DebugService.starting_wave).
     * The host puf_init / puf_vec_create set it from the optional `start_wave`
     * [env] key AFTER bt_core_init, and bt_core_reset never clears it. */
    s->start_wave = 1;
    s->endless_max_wave = 0;
    s->all_last_wave_bosses_killed = 0;
    s->generation.map_size = 0;
    s->generation.trees_start_wave = 0;
    s->generation.dig_sites = 0;
    s->generation.dig_period_n = 0;
    for (int i = 0; i < BT_MAX_DIG_PERIODS; i++) {
        s->generation.dig_period_count[i] = 0;
        s->generation.dig_period_wave[i] = 0;
    }
    for (int i = 0; i < BT_MAX_GENERATION_PLAYERS; i++) {
        s->generation.poacher_count[i] = 0;
        s->generation.poacher_materials_modifier[i] = 0.0f;
    }
    bt_capacity_clear(s);   /* a fresh run configuration starts with a clean latch */
    /* RunData.current_difficulty.  This core models the Danger-5 profile
     * (BT_RUN_DIFFICULTY) unless a harness overrides it; bt_core_reset never
     * clears it, like `endless`. */
    s->difficulty = BT_RUN_DIFFICULTY;
    s->pending_difficulty = 0;
    s->defer_reset = 0;
    s->defer_step_shaping = 0;
    for (int i = 0; i < BT_RW_NTERMS; i++) s->ep_phi0[i] = 0.0f;
    s->log.perf = 0.0f; s->log.score = 0.0f; s->log.episode_return = 0.0f;
    s->log.episode_length = 0.0f; s->log.n = 0.0f;
    s->log.endless_wave = 0.0f;
    s->log.rw_total = 0.0f;
    for (int i = 0; i < BT_RW_NTERMS; i++) s->log.rw[i] = 0.0f;
    s->log.start_wave = 0.0f;
    s->log.snapshot_starts = 0.0f;
    s->log.perf_snapshot = 0.0f;
    s->log.episode_return_snapshot = 0.0f;
    s->log.entity_truncations = s->log.elite_slot_warnings = 0.0f;
    s->log.projectile_truncations = s->log.enemy_queue_wraps = s->log.summon_queue_wraps = 0.0f;
    s->log.shop_actions = 0.0f;
    s->log.shop_visits = 0.0f;
    s->log.shop_budget_hits = 0.0f;
    s->log.rew_kill = 0.0f;
    s->log.rew_wave = 0.0f;
    s->log.rew_death = 0.0f;
    s->log.rew_buy = 0.0f;
    s->log.rew_upgrade = 0.0f;
    s->log.rew_shaping = 0.0f;
    s->log.rew_gold = 0.0f;
    /* Keep rew fields deterministic across CPU/CUDA/Metal before any host
     * bt_reward_cfg_init runs; default scale 1.0 preserves bare-core tests. */
    s->rew.gamma = 0.99f;
    s->rew.hp = s->rew.harvest = s->rew.luck = 0.0f;
    s->rew.materials = s->rew.items = s->rew.pivot = 0.0f;
    s->rew.wave_scale = 0.0f;
    s->rew.wave = R_WAVE;
    s->rew.damage = 0.0f;
    s->rew.auto_role = 0.0f;
    s->rew.scale = 1.0f;
    s->rew.decay_mult = 1.0f;
    s->rew.kill = R_KILL;
    s->rew.herd = R_HERD;
    s->rew.dmg = R_DMG;
    s->rew.regen = R_REGEN;
    s->rew.win = R_WIN;
    s->rew.death = R_DEATH;
    s->rew.buy = R_BUY;
    s->rew.upgrade = R_UPGRADE;
    s->rew.dodge = R_DODGE;
    s->rew.gold = 0.0f;
    s->rew.wave_drip_max = 0.0f;
    s->rew.terminal_phi_cap = 0.0f;
    s->rew.dmg_norm = 0;
    s->rew.concave = 0;
    s->rew.anchor_init = 0;
    s->rew.rw_pad[0] = 0;
    s->rew.decay_steps = (bt_u64)0;
    for (int k = 0; k < BT_RW_NITEMS; k++) s->rew.item_w[k] = 0.0f;
    for (int k = 0; k < BT_RW_NPIVOT; k++) s->rew.pivot_family[k] = 0xFFFFu;
    s->rew.guide_char = (unsigned short)BT_RW_GUIDE_ALL;
    s->rew.harvest_max_wave = 0;
    s->rew.late_wave = BT_WAVES;
    s->rew.on = 0;
}

BT_CORE_LINKAGE BT_HD void bt_core_init_rng(BT_DEVICE BtState* s, bt_u64 seed, int zone, int shop_steps,
        unsigned short character, unsigned short starting_weapon,
        unsigned char audio_rng) {
    bt_core_configure(s, seed, zone, shop_steps, character, starting_weapon, audio_rng);
    bt_core_reset(s);
}

/* Enter wave `w` (1-based): duration, groups, elite schedule, extras.
 *
 * Out of line on every GPU backend, not just Metal: the body is huge (~74k PTX
 * lines) and every call site is cold (bt_core_reset once per episode, and
 * bt_core_step once per wave).  Without it nvcc inlines a full second and third
 * copy into bt_gpu_init_kernel and bt_gpu_reset_kernel, so ptxas optimizes and
 * register-allocates the same cold code three times: that was ~22 min of ptxas
 * per brotato CUDA compile on this host (and the build was OOM-killed).  The
 * call boundary changes no arithmetic (fmad=false / -ffp-contract=off pinning
 * is untouched), and the call site in bt_core_step is already a call today. */
#if defined(__METAL_VERSION__) || defined(__CUDACC__)
__attribute__((noinline))
#endif
BT_HD static void bt_enter_wave(BT_DEVICE BtState* s, int w) {
    s->wave = w;
    s->enemy_time_factor = 1.0f;
    s->enemy_slow_frames = 0;
    s->low_hp_slow_triggered = 0;
    s->last_damage_second = 0;
    s->burn_used = s->burn_free = 0;
    for (int i = 0; i < BT_MAX; i++) s->burn_head[i] = 0;
    if (w > s->endless_max_wave) s->endless_max_wave = w;
    s->evo_mut_dropped = 0; s->evo_meca_dropped = 0;   /* run_data.gd:627-628 */
    s->shop_effects_checked = 0;                       /* run_data.gd:286 */
    bt_puddle_reset(s);   /* a fresh main.tscn: no puddle, a fresh Player */
    bt_item_fire_puddle_reset(s);
    s->items_spawned_this_wave = 0;
    /* main.gd:154,164 draws the background before the first wave mapping. */
    (void)bt_rng_next(&s->rng);
    if (s->scalar_effect[BT_ISTR_EFFECT_MIXING_UP_WAVE] > 0.0f &&
        !s->time_shifter_wave_mapping[0])
        bt_init_time_shifter_wave_mapping(s);
    s->wave_duration = bt_wave_duration(s->zone, w > BT_WAVES ? w : bt_wave_resource_index(s) + 1);
    if (s->wave_ovr > 0.0f) s->wave_duration = s->wave_ovr;   /* instant_waves trace */
    if (s->wave_duration <= 0.0f) s->wave_duration = 90.0f;
    s->time_left = s->wave_duration;
    s->tick_in_wave = 0;
    s->half_wave_converted = 0;
    s->group_last_second = -1;
    /* A fresh arena scene builds a fresh WaveTimer/TickTimer pair; the clock
     * starts it on its first sub-6 s frame (see bt_wave_tick_sound). */
    s->tick_sound_left = 0;
    bt_enemy_pool_reset(s);
    s->hot_cursor = 0; s->hot_pending = 0;
    for (int i = 0; i <= BT_HOT_MAX_FRAMES; i++) s->hot_due[i] = 0;
    for (int g = 0; g < s->n_gwb; g++) { s->gwb_kills[g] = 0; s->gwb_grants[g] = 0; }
    /* TempStats.reset() ran at the previous wave's end (bt_progress_end_wave ->
     * bt_core_stat_reset_temp); this wave only resets the consumable-stat
     * counters and drops stale decaying-stat bookkeeping. */
    for (int i = 0; i < BT_NITEM_EFF_ROWS; i++) s->cs_count[i] = 0;
    /* the per-row var_cs runs are exactly var_cs[0..rvar_used) */
    for (int q = 0; q < (int)s->rvar_used; q++) s->var_cs[q] = 0;
    for (int d = 0; d < s->n_dt; d++) {
        s->dt_val[d] = 0.0f; s->dt_remain[d] = 0.0f;
    }
    /* A fresh Main creates the player: Unit.init rolls speed jitter even
     * though player.tscn's speed_randomization is zero (unit.gd:77). */
    (void)bt_rand_range(s, 0.0f, 0.0f);
    bt_player_visual_reset(s);
    bt_wfx_reset_wave(&s->wfx);
    /* The run's FIRST wave creates the starting-weapon copies (the game grants
     * add_starting_items_and_weapons() at boot, before any wave).  For a
     * campaign run that is wave 1; a recording that starts later (the endless
     * `starting_wave` boot, run_data.gd:549) grants them on its own first wave
     * instead of skipping the grant and ending up weaponless. */
    if (w == (s->start_wave > 0 ? (int)s->start_wave : 1)) bt_character_starting_apply(s);
    /* Other waves re-create every player weapon node from the RunData loadout
     * (a fresh game scene per wave), which draws each weapon's fresh
     * get_next_cooldown(at_wave_begin = true) in slot order.  Wave 1's copies are
     * created by bt_character_starting_apply above, which already draws. */
    else bt_weapon_wave_begin(s);
    /* player.gd:110 Player._ready: the per-wave hit_protection charges are
     * re-armed from the owned effect value (tardigrade; a run can own more
     * than one copy, max_nb -1). */
    {
        float hp_eff = s->scalar_effect[BT_ISTR_HIT_PROTECTION];
        int hp_n = (int)hp_eff;
        if (hp_n < 0) hp_n = 0;
        if (hp_n > 255) hp_n = 255;
        s->hit_prot = (unsigned char)hp_n;
    }
    bt_build_live_groups(s);
    /* #1 gain_random_primary_stats_on_go_to_next_wave: [count, chance%]
     * (main.gd:254-260: `chance = gain_stat[1]` then
     * `Utils.get_chance_success(float(chance) / 100)` for EVERY row, THEN
     * `gain_stat[0]` draws of RunData.get_random_primary_stats()). */
    for (int a = 0; a < s->n_bk_active; a++) {
        int r = (int)s->bk_active[a];
        BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[r];
        if (!bt_eff_is(E, BT_ISTR_GAIN_RANDOM_PRIMARY_STATS_ON_GO_TO_NEXT_WAVE)) continue;
        for (int c = 0, nown = bt_row_owned(s, r); c < nown; c++) {   /* per owned copy */
            int v, v2;
            if (!bt_row_get(s, r, E, c, &v, &v2)) break;
            if (!bt_chance_pct(s, v2)) continue;
            for (int k = 0; k < v; k++)
                /* RunData.add_stat (run_data.gd:1400-1406) writes the PERMANENT
                 * effects[stat] layer, not TempStats -- the gain survives the
                 * wave boundary.  RunData.get_random_primary_stats is the
                 * 16-entry uniform pick.  (main.gd:262 also bumps the candy bag
                 * tracked value per stat; the core has no tracked-value sink for
                 * a key no stat scaling reads.) */
                bt_core_stat_add(s, (int)BT_PRIMARY_STATS[bt_rng_bounded(&s->rng, 16u)], 1.0f);
        }
    }
    bt_temporal_apply_stats_next_wave(s);
    /* main.gd:134 chooses the next gold recipient even for one player. */
    (void)bt_rng_next(&s->utils_rng);
    // global/my_tile_map.gd:9-10 每格消耗一次 Utils 随机数。
    {
        int tiles = bt_map_columns(s) * bt_map_rows(s);
        for (int t = 0; t < tiles; t++) (void)bt_rng_next(&s->utils_rng);
    }
    /* entity_spawner.clean_up_room: a new room starts with empty queues and no
     * pending births (nothing carries over between waves), and every
     * structure/pet entity dies (a fresh main.tscn per wave restarts the
     * StructureTimer's _base_*_spawned flags). */
    s->n_pend_enemy = 0; s->n_pend_tree = 0; s->n_pend_boss = 0; s->n_pend_summons = 0;
    s->pend_overflow = 0;
    s->pend_drop_enemy = 0; s->pend_drop_tree = 0; s->pend_drop_boss = 0;
    s->pend_drop_summons = 0; s->pend_drop_birth = 0;
    s->pend_drop_struct = s->pend_drop_pet = s->pend_drop_cons = 0;
    s->pend_drop_mat = s->pend_drop_box = s->pend_drop_crate = 0;
    s->pr_overflow = 0;
    s->pr_dropped = 0;
    s->pr_cre_next = 0;
    s->n_births = 0;
    s->cur_spawn_delay = 0;
    bt_clear_wave_summons(s);
    bt_clear_enemy_projectiles(s);
    bt_restrict_turret_count(s);
    bt_zero_u8(s->ealive, s->e_used);
    s->enemies_removed_for_perf = 0;
    s->pool_cull_fallback = 0;
    s->elite_slot_pressure = 0;
    s->zone_used = s->zone_overflow = 0;
    /* the previous wave's dying nodes belong to the scene that change_scene()d
     * away (main.gd:1727 queue_frees the whole pool), and no deferred death
     * survives the reset. */
    bt_zero_u8(s->edying, s->e_used);
    for (int i = 0; i < (int)s->e_used; i++) { s->edpos[i] = 0.0f; s->edspd[i] = 0.0f; s->edidl[i] = 1.0f; }
    bt_zero_u8(s->epend_die, s->e_used);
    s->n_kill_q = 0;
    s->n_kill_tq = 0;
    bt_zero_u8(s->eneutral, s->e_used);
    bt_zero_u8(s->ehit, s->e_used);
    bt_zero_u8(s->ecurse, s->e_used);
    bt_zero_u8(s->eevo, s->e_used);
    s->epend = -1;                     /* no deferred contact survives a reset */
    bt_zero_u8(s->e_contact, s->e_used); /* nor a reported-contact set */
    bt_zero_u8(s->wrng_pend, BT_WEAPON_CAPACITY);  /* nor a decided-but-unfired shot */
    s->mhit_n = 0;                       /* nor a detected-but-undelivered hit */
    for (int i = 0; i < (int)s->e_used; i++) {
        s->phys.bodies[i].active = 0;
        s->e_hold_tick[i] = -1;   /* no newborn hold (see e_hold_tick) */
        s->e_acid_pud[i] = -1;
        /* the old arena's enemies are freed with their `_burning` state, so no
         * burn may leak into a reused slot (unit.gd:618-646) */
        s->eburn_spread[i] = 0;
        s->eburn[i] = 0.0f;
        s->eburndmg[i] = 0.0f;
        /* no boost size survives a reset: every slot starts from its kind row
         * (bt_kgeom reads egeom, so a stale scaled row must never leak) */
        s->eboost_n[i] = 0;
        s->mv_boost[i] = 0;
        s->egeom_kind[i] = 0xFFu; s->egeom_n[i] = 0xFFu;
        bt_egeom_refresh(s, i);
    }
    s->e_used = 0;
    for (int word = 0; word < (BT_MAX + 31) / 32; word++)
        s->e_live_bits[word] = s->e_dying_bits[word] = s->e_hidden_bits[word] = 0u;
    s->ecount = 0;
    bt_spawn_wave_extras(s);
}

/* Full episode reset. Seeds the PCG32 stream on the first call only
 * (rng_ready latch) and lets it run across episodes. Does not touch s->log.
 *
 * Out of line on every GPU backend for the same compile-time reason as
 * bt_enter_wave: bt_core_init calls this and bt_gpu_init_kernel inlines
 * bt_core_init, so without the attribute the whole reset path (bt_enter_wave
 * included) is expanded once into each of the two cold kernels. */
#if defined(__METAL_VERSION__) || defined(__CUDACC__)
__attribute__((noinline))
#endif
/* run_data.gd:944-948 applies the chosen difficulty's effects at run start; the
 * factors are the entity_service.gd / item_service.gd expressions over them. */
BT_HD static float bt_danger_factor(int percent) {
    double f = 1.0 + (double)percent / 100.0;   /* max(0.01, 1.0 + value / 100.0) */
    return (float)(f > 0.01 ? f : 0.01);
}
BT_HD static void bt_apply_difficulty(BT_DEVICE BtState* s) {
    BT_CONST_PTR(BtDifficulty) D = &BT_DIFFICULTIES[s->difficulty];
    s->danger_hp = bt_danger_factor(D->enemy_health);
    s->danger_dmg = bt_danger_factor(D->enemy_damage);
    s->danger_speed = bt_danger_factor(D->enemy_speed);
    s->base_inflation = D->inflation_modifier > 0
        ? (float)((1.0 + (double)D->inflation_modifier / 100.0) / 10.0) : 0.1f;
}

BT_HD static void bt_schedule_run(BT_DEVICE BtState* s) {
    // run_data.gd:895,957,1037–1042，默认背景与初始首领会消耗随机数，固定首领除外。
    (void)bt_rng_next(&s->rng);
    if (BT_ZONE_SINGLE_BOSS[s->zone] < 0)
        (void)bt_rng_bounded(&s->rng, (unsigned int)BT_ZONE_NBOSSES[s->zone]);
    bt_schedule_elites(s);
    s->oe_n = 0; s->oe_overflow = 0; s->oe_last_base = 0;
    s->nm_fog_mask = s->nm_bh_mask = 0u;
    s->nm_origin = 0; s->nm_last_base = 0;
    bt_schedule_nightmare(s, BT_ELITE_BASE_WAVE);
    bt_schedule_bosses(s);
}

#if defined(__CUDACC__)
__attribute__((noinline))
#endif
BT_CORE_LINKAGE BT_HD void bt_core_reset(BT_DEVICE BtState* s) {
    s->entity_truncations = s->elite_slot_warnings = 0;
    s->projectile_truncations = s->enemy_queue_wraps = s->summon_queue_wraps = 0;
    if (s->pending_difficulty > 0 && s->pending_difficulty <= BT_NDIFFICULTIES) {
        s->difficulty = (unsigned char)(s->pending_difficulty - 1);
        s->pending_difficulty = 0;
    }
    bt_apply_difficulty(s);
    if (!s->rng_ready) {
        bt_rng_seed(&s->rng, s->seed);
        bt_rng_seed(&s->utils_rng, s->seed);   /* Utils singleton stream */
        s->rng_ready = 1;
    }
    bt_birth_audio_reset(s);
    bt_main_audio_reset(s);
    bt_player_visual_reset(s);
    bt_wproj_reset(s);
    bt_wfx_reset(&s->wfx);
    /* brotato_weapon_set_runtime.h: no set is owned until a weapon set
     * item grants one (0xFF = unowned). */
    for (int ws = 0; ws < BT_NWEAPON_SETS; ws++) s->wpn_set_tier[ws] = 0xFF;
    bt_weapon_reset(s);
    bt_melee_reset(s);
    bt_ranged_reset(s);
    s->n_wtb = s->n_wcb = s->n_soh = s->n_wss = s->n_sip = 0;
    s->n_min_wcd = s->n_max_wcd = s->n_mxp = 0;
    /* item-related weapon bonuses are dropped WITHOUT unapply: the stat layers
     * are zeroed below, so the next refresh re-derives from an empty inventory
     * with nothing to undo (brotato_item_weapon_bonus.h). */
    s->n_iwb = 0;
    s->n_iwb_app = 0;
    for (int i = 0; i < 4; i++) s->iwb_count[i] = 0;
    for (int i = 0; i < (int)s->e_used; i++) {
        s->e_charmed[i] = 0; s->e_charm_by[i] = -1;
        s->e_charm_timer[i] = 0.0f; s->e_charm_shield[i] = 0;
    }
    for (int i = 0; i < 4; i++) s->charm_count[i] = 0;
    /* Preset derived health before the profile's first stat synchronization. */
    s->max_hp = 0.0f; s->hp = 0.0f; s->regen = 0.0f;
    for (int i = 0; i < BT_NSTATS; i++) {
        s->stat_raw[i] = 0.0f; s->temp_stat[i] = 0.0f; s->link_stat[i] = 0.0f;
        s->stat_gain[i] = 1.0f; s->stat_cap[i] = BT_STAT_CAP_NONE;
    }
    bt_temporal_reset(s);
    s->stat_raw[0] = BT_BASE_HP;
    s->stat_cap[4] = BT_DODGE_CAP_DEFAULT;   /* player_run_data.init_stats */
    bt_core_stat_sync(s);
    s->hp = s->max_hp;
    s->px = bt_generation_map_width(s) * 0.5f;
    s->py = bt_generation_map_height(s) * 0.5f;
    s->p_cmd_vx = 0.0f; s->p_cmd_vy = 0.0f;
    s->ticks = 0; s->kills = 0; s->waves_cleared = 0;
    s->elites_killed_this_run = 0;
    s->bosses_killed_this_run = 0;
    s->loot_aliens_killed_this_run = 0;
    s->done = 0; s->won = 0; s->cleared_game = 0;
    s->episode_return = 0.0f; s->dmg_taken = 0.0f;
    s->iframe = 0.0f; s->phase = 0; s->dmg_stat = 0.0f;
    s->p_hurtbox_frames = 0.0f;
    s->speed_bonus = 1.0f;
    s->regen_timer = bt_regen_period(s->regen);
    bt_zero_u8(s->pralive, s->pr_used);
    bt_zero_u8(s->prfriendly, s->pr_used);
    s->bh_active = 0; s->bh_n = 0; s->bh_wait = 0; s->bh_overflow = 0;
    bt_zero_u8(s->pr_pet, s->pr_used);
    bt_zero_u8(s->pr_evo, s->pr_used);
    s->pr_overflow = 0;
    s->pr_dropped = 0;
    for (int i = 0; i < (int)s->pr_used; i++) {
        s->pr_data[i].shot.burn_chance = 0.0f; s->pr_data[i].shot.burn_dmg = 0.0f; s->pr_data[i].shot.burn_dur = 0.0f;
        s->pr_data[i].shot.crit_chance = 0.0f; s->pr_data[i].shot.crit_dmg = 0.0f;
    }
    bt_zero_u8(s->conalive, s->con_used);
    bt_zero_u8(s->matalive, s->mat_used);
    s->matcount = 0;
    s->n_live_groups = 0;
    s->is_horde_wave = 0;

    /* Progression block: episode-1 (creation) values. The observable stat
     * fields were derived by bt_core_stat_sync() above; crit 3% / crit_dmg 1.5
     * are bull_explosion_stats.tres, the Bull's only damage source (the weapon
     * base crit is added on top of the player stat at the explosion). */
    s->materials = BT_START_MATERIALS;   /* DebugService.starting_gold = 30 */
    s->materials_depleted = 0;
    s->gain_explosion_damage = 1.0f;
    s->gain_piercing_damage = 1.0f;
    s->gain_bounce_damage = 1.0f;
    s->gain_damage_against_bosses = 1.0f;
    s->crates_collected = 0;
    s->character_xp_gain_link = 0.0f;
    s->character_explosion_size_link = 0.0f;
    s->character_structure_attack_speed_link = 0.0f;
    s->pet_n = 0;
    s->burn_chance = 0.0f; s->burn_dmg = 0.0f; s->burn_dur = 0.0f;
    for (int i = 0; i < BT_NITEM_EFF_ROWS; i++) s->lk_count[i] = 0;
    s->n_tsi = 0; s->n_gwb = 0;
    s->stat_reg_overflow = 0;
    for (int i = 0; i < 8; i++) { s->dt_dur[i] = 0.0f; }
    bt_enemy_hit_reset(s);   /* enemy_percent_damage_taken debuff records */
    s->n_exg_active = 0; s->n_bk_active = 0; s->n_dt = 0;
    s->curse_apply = 0;
    s->curse_maxmod = 0.0f;
    for (int i = 0; i < 4; i++) s->shop_cursed[i] = 0;
    for (int i = 0; i < 4; i++) {
        s->shop_meca[i] = 0;
        s->shop_mopt_stat[i][0] = s->shop_mopt_stat[i][1] = 0;
        s->shop_mopt_val[i][0] = s->shop_mopt_val[i][1] = 0;
    }
    for (int i = 0; i < 4; i++) s->shop_locked[i] = s->shop_carried[i] = s->shop_carried_kind[i] = 0;
    s->curse_locked_shop_items_pity = 0;
    s->crate_kind = BT_SHOP_NONE; s->crate_id = 0; s->crate_cursed = 0;
    s->crate_meca = 0;
    s->crate_mopt_stat[0] = s->crate_mopt_stat[1] = 0;
    s->crate_mopt_val[0] = s->crate_mopt_val[1] = 0;
    s->crate_extra_count = 0;
    s->lvl_reroll_count = 0; s->lvl_reroll_price = 0;
    s->ban_count = 0;
    s->ban_token_last_gain_wave = 0;
    /* run_data.gd:559-560: every run starts with BAN_MAX_TOKEN = 8 tokens; the
     * ban UI itself is gated by settings.ban_mode_toggled (run_data.gd:475,198). */
    s->ban_tokens = BT_BAN_MAX_TOKEN;
    s->shop_effects_checked = 0;
    for (int i = 0; i < BT_NITEM_EFF_ROWS; i++) {
        s->bk_count[i] = 0; s->exg_count[i] = 0; s->cs_count[i] = 0;
        s->nvar[i] = 0; s->rvar_off[i] = 0; s->rvar_cap[i] = 0;
    }
    s->rvar_used = 0;   /* the whole ragged variant pool is free again */
    s->curse_overflow = 0;
    s->link_refresh_timer = 0.5f;
    /* entity_spawner.gd clean_up_room + fresh wave: empty queues, no births */
    s->n_pend_enemy = 0; s->n_pend_tree = 0; s->n_pend_boss = 0; s->n_pend_summons = 0;
    s->pend_overflow = 0;
    s->pend_drop_enemy = 0; s->pend_drop_tree = 0; s->pend_drop_boss = 0;
    s->pend_drop_summons = 0; s->pend_drop_birth = 0;
    s->pend_drop_struct = s->pend_drop_pet = s->pend_drop_cons = 0;
    s->pend_drop_mat = s->pend_drop_box = s->pend_drop_crate = 0;
    s->pr_overflow = 0;
    s->pr_dropped = 0;
    s->n_births = 0;
    s->cur_spawn_delay = 0;
    /* item-granted structures/pets: nothing is owned and no StructureTimer tick
     * has run yet */
    s->n_summon_fx = 0;
    s->summon_overflow = 0;
    s->base_struct_spawned = 0;
    s->base_pet_spawned = 0;
    s->n_pend_struct = 0;
    s->n_pend_pet = 0;
    s->structure_attack_speed = 0.0f;
    s->guaranteed_bait_count = 0;
    s->bonus_gold_total = 0;
    s->bonus_gold_convert_row = BT_ITEM_EFF_NONE;
    s->gold_step_value = 0;
    s->gold_step_interval = 0;
    s->gold_step_count = 0;
    s->movement_steps = 0.0;
    s->n_scdr = 0;
    for (int i = 0; i < BT_NITEM_STRS; i++) s->scalar_effect[i] = 0.0f;
    s->remove_shop_tag_count = 0;
    s->scalar_effect[BT_ISTR_CAN_ATTACK_WHILE_MOVING] = 1.0f;
    /* player_run_data.gd:501 seeds can_burn_enemies = true */
    if ((int)BT_ISTR_CAN_BURN_ENEMIES < BT_NITEM_STRS)
        s->scalar_effect[BT_ISTR_CAN_BURN_ENEMIES] = 1.0f;
    s->player_facing = 1;
    s->disabled_shop_dlcs = 0;
    s->spawn_evo = 0;
    s->wave_elite_camp = 0;
    s->all_last_wave_bosses_killed = 0;
    s->generation.dig_period_n = 0;
    for (int i = 0; i < BT_MAX_DIG_PERIODS; i++) {
        s->generation.dig_period_count[i] = 0;
        s->generation.dig_period_wave[i] = 0;
    }
    bt_character_apply(s);
    bt_character_generation_apply(s);
    bt_recompute_links(s);
    bt_player_stats_reset(s);   /* fresh player: LiveStats == stat layer, full HP */
    s->hp = s->max_hp;
    s->regen_timer = bt_regen_period(s->regen);
    for (int i = 0; i < BT_NITEMS; i++) { s->item_owned[i] = 0; s->item_cursed_owned[i] = 0; s->item_mutant_owned[i] = 0; }
    s->meca_parts = 0; s->pending_mutations = 0;
    s->tumor_mutations = 0;
    for (int i = 0; i < BT_NITEM_EFF_ROWS; i++) s->row_mut_removed[i] = 0;
    s->evo_mut_misses = 0; s->evo_meca_misses = 0;   /* run_data.gd:967-968 */
    for (int i = 0; i < BT_MAX_PET; i++) {
        s->pet_alive[i] = 0; s->pet_perm[i] = 0; s->pet_isstruct[i] = 0;
        s->pet_double[i] = 0.0f; s->pet_lm_cd[i] = 0.0f; s->pet_lm_timer[i] = 0.0f;
        s->pet_burn_chance[i] = 0.0f; s->pet_burn_dmg[i] = 0.0f; s->pet_burn_dur[i] = 0.0f;
        s->pet_crit_chance[i] = 0.0f; s->pet_crit_dmg[i] = 0.0f;
        /* pet motion / interaction zones (bt_step_pet_motion rebuilds these the
         * first frame a slot is alive; zeroed here so a reset needs no slot pass) */
        s->pet_fx[i] = 0xFFFFu; s->pet_ai_row[i] = 0xFFFFu; s->pet_ai_init[i] = 0;
        s->pet_dead[i] = 0; s->pet_zone_in[i] = 0; s->pet_tree_in[i] = 0;
        s->pet_melee[i] = 0; s->pet_mad[i] = 0;
        s->pet_subclass[i] = 0; s->pet_weapon_ready[i] = 0;
        s->pet_weapon_ranged[i] = 0;
        s->pet_weapon_slot[i] = -1; s->pet_invulnerable_cd[i] = 0.0f;
        s->pet_speed[i] = 0.0f; s->pet_hp[i] = 0.0f; s->pet_maxhp[i] = 0.0f;
        s->pet_float_hp[i] = 0.0f; s->pet_hurt_cd[i] = 0.0f; s->pet_revive_dur[i] = 0.0f;
        s->pet_melee_cd[i] = 0.0f;
        s->pet_tx[i] = 0.0f; s->pet_ty[i] = 0.0f;
        s->pet_pangle[i] = 0.0f; s->pet_pphase[i] = 0.0f; s->pet_pradius[i] = 0.0f;
    }
    for (int i = 0; i < 4; i++) s->dino_egg_destroyed[i] = 0;
    for (int i = 0; i < (int)s->mat_used; i++) s->mat_by[i] = 0;
    /* the dropped-item lifecycle vectors (mat_arc/con_arc).  bt_core_reset is
     * defined above brotato_loot.h, so the row width is taken from the array
     * itself rather than BT_LOOT_ARC_N (same value, no include-order coupling). */
    {
        int arc_n = (int)(sizeof(s->mat_arc[0]) / sizeof(s->mat_arc[0][0]));
        for (int i = 0; i < (int)s->mat_used; i++) {
            s->mat_attr[i] = 0;
            for (int c = 0; c < arc_n; c++) s->mat_arc[i][c] = 0.0f;
        }
        for (int i = 0; i < (int)s->con_used; i++) {
            s->con_attr[i] = 0; s->conspd[i] = 0.0f;
            for (int c = 0; c < arc_n; c++) s->con_arc[i][c] = 0.0f;
        }
    }
    for (int i = 0; i < (int)s->e_used; i++) s->espeed_rand[i] = 0.0f;
    /* enemy lifecycle movement/source state (brotato_enemy_motion.h /
     * brotato_enemy_lifecycle.h) */
    for (int i = 0; i < (int)s->e_used; i++) {
        s->mv_lung[i] = (unsigned short)BT_POOL_NO_INST;
        s->mv_angry[i] = 0;
        s->e_source[i] = -1;
        s->emob_count[i] = 0;
        s->emob_evo[i] = 0;
        s->eboost_hp[i] = 0.0f; s->eboost_dmg[i] = 0.0f; s->eboost_spd[i] = 0.0f;
    }
    for (int i = 0; i < (int)s->e_used; i++) s->lk_q[i] = 0;
    s->n_lk_q = 0;
    /* main.gd:28/737/797 _active_golds ordering + RunData.bonus_gold */
    for (int i = 0; i < (int)s->mat_used; i++) {
        s->mat_seq[i] = 0u;
        s->mat_mob[i] = -1;
    }
    s->mat_seq_next = 0u;
    s->bonus_gold = 0;
    /* charm / Healer-Buffer BoostZone runtime + source-node identity */
    for (int i = 0; i < (int)s->e_used; i++) {
        s->e_charmed[i] = 0; s->e_charm_shield[i] = 0;
        s->e_charm_by[i] = -1; s->e_charm_timer[i] = 0.0f;
        s->e_object_uid[i] = 0u;
        for (int by = 0; by < BT_HEAL_BYTES; by++) s->heal_in[i][by] = 0;
    }
    s->pboost_active = 0; s->pboost_timer = 0.0f;
    s->pboost_hp = 0.0f; s->pboost_speed = 0.0f; s->pboost_aspeed = 0.0f;
    for (int i = 0; i < BT_MAX_PET; i++) {
        s->pstboost_active[i] = 0; s->pstboost_timer[i] = 0.0f;
        s->pstboost_dmg[i] = 0.0f; s->pstboost_rng[i] = 0.0f; s->pstboost_cd[i] = 0.0f;
    }
    for (int i = 0; i < 4; i++) s->charm_count[i] = 0;
    for (int i = 0; i < BT_POOL_ID_CAP; i++) s->pool_object_uid[i] = 0u;
    s->object_uid_next = 0u;
    s->object_uid_overflow = 0;
    for (int nk = 0; nk < BT_NNEUTRALS; nk++) {
        s->neutral_uid_n[nk] = 0;
        for (int i = 0; i < BT_MAX; i++) s->neutral_uid_pool[nk][i] = 0u;
    }
    s->ndly_head = s->ndly_count = 0;
    for (int r = 0; r < BT_POOL_DEATH_FRAMES; r++) s->ndly_n[r] = 0;
    /* item explosions + the landmine trigger + the carried-explosion rows
     * (brotato_item_explosions.h) */
    bt_item_expl_reset(s);
    bt_zero_u8(s->pet_lm_pressed, BT_MAX_PET);
    for (int i = 0; i < (int)s->pr_used; i++) s->pr_expl[i] = BT_ITEM_EFF_NONE;
    /* the pending item FIFO is a run-scoped queue (main.gd's consumed-item
     * bookkeeping): reset here, never at a wave boundary */
    for (int i = 0; i < BT_MAX_PENDING; i++) s->pending_item_kind[i] = 0;
    /* ShopCompletion G6: the next-wave elite purchase (candy bag) is armed by a
     * shop action and consumed by the next bt_spawn_wave_extras, so a fresh run
     * starts with none armed.  Set BEFORE bt_enter_wave(1) below. */
    s->pending_extra_elite = -1;
    s->shop_item_steals = 0;
    s->pending_steal_elite_count = 0;
    s->items_spawned_this_wave = 0;
    /* scalar-event player state (brotato_scalar_events.h) */
    s->n_death_events = 0;
    for (int i = 0; i < (int)s->mat_used; i++) s->mat_home[i] = 0;
    for (int i = 0; i < (int)s->pr_used; i++) s->prsrc[i] = 0xFFFFu;
    s->zone_hp_regen_bonus = 0.0f; s->zone_double_lifesteal = 0;
    s->zone_hp_regen_threshold = 100;
    bt_zero_u8(s->pet_alive, BT_MAX_PET);
    for (int i = 0; i < (int)s->e_used; i++) { s->eburn[i] = 0.0f; s->eburndmg[i] = 0.0f; }
    s->proc_chance = 0.0f; s->proc_dmg = 0.0f;
    for (int i = 0; i < 4; i++) {
        s->shop_kind[i] = BT_SHOP_NONE; s->shop_id[i] = 0;
        s->shop_price_wave[i] = 0;   /* 0 = unstamped (shop_item.gd:23 default is 1) */
        s->lvl_offers[i] = s->lvl_prev[i] = 0;
    }
    s->shop_bought = 0; s->shop_timer = 0; s->reroll_count = 0;
    s->shop_actions_used = 0;
    s->shop_lock_toggles = 0;
    s->ep_shop_actions = 0;
    s->ep_shop_visits = 0;
    s->ep_shop_budget_hits = 0;
    s->ep_rew_kill = 0.0f;
    s->ep_rew_wave = 0.0f;
    s->ep_rew_death = 0.0f;
    s->ep_rew_buy = 0.0f;
    s->ep_rew_upgrade = 0.0f;
    s->ep_rew_shaping = 0.0f;
    s->ep_rew_gold = 0.0f;
    s->pending_wave_rew = 0.0f;
    s->shop_go_pending = 0; s->shop_go_wave_reset = 0;
    s->paid_rerolls = 0; s->free_rerolls_remaining = 0;
    s->initial_free_rerolls = 0; s->has_bonus_free_reroll = 0;
    for (int i = 0; i < 4; i++) { s->shop_copy_head[i] = 0; s->shop_copy_count[i] = 0; }
    s->pending_items = 0;
    s->pending_upgrades = 0;
    s->shop_available = 0;
    s->xp = 0.0f; s->level = 0;
    s->consumable_heal_remainder = 0.0f;
    s->xp_need = bt_xp_needed_pct(s->character, 0);   /* (3+0+1)^2 * (1+pct/100) */
    s->end_wave_active = 0;
    s->end_wave_timer = 0; s->harvest_timer = 0;
    s->label_timer = 0; s->label_chars = 0;
    for (int i = 0; i < (int)s->con_used; i++) s->con_seq[i] = 0u;
    s->con_seq_next = 0u;
    s->pr_used = s->con_used = s->mat_used = 0;
    /* pinned canonical camera configuration for the gold-bag flight (the host
     * may override it with bt_loot_set_bag_view to match the bridge's meta) */
    s->bag_view_w = BT_LOOT_BAG_VIEW_W; s->bag_view_h = BT_LOOT_BAG_VIEW_H;
    s->bag_zoom = BT_LOOT_BAG_ZOOM;
    s->bag_hud_x = BT_LOOT_BAG_HUD_X; s->bag_hud_y = BT_LOOT_BAG_HUD_Y;

    s->hole_n = 0;
    s->hole_layout = 0;
    s->hole_overflow = 0;
    bt_phys_world_init(&s->phys, BT_DT, BT_PHYS_SOLVER_ITERATIONS);
    bt_phys_walls(s);
    s->phys.gap_end = BT_MAX;
    bt_schedule_run(s);
    s->burned_weapon = 0;
    for (int i = 0; i < BT_WAVES; i++) s->time_shifter_wave_mapping[i] = 0;
    s->endless_max_wave = 0;
    /* RunData.reset() enters the configured starting wave (run_data.gd:549);
     * campaign boots have start_wave == 1, so this is the historical call. */
    bt_enter_wave(s, s->start_wave > 0 ? (int)s->start_wave : 1);
    bt_progress_piggy_bank(s);
    /* The recorded row 0 is written at the top of the game's first bridge frame,
     * i.e. before that frame's arena `_physics_process` walk but AFTER the
     * previously created Main scene's own IDLE phase: Godot's Timer defaults to
     * TIMER_PROCESS_IDLE, so the freshly started WaveTimer has already ticked
     * once (measured: the v5 s1 row-0 clock is duration - 1/60 and every later
     * row stays one frame ahead of an un-ticked clock).  The run prologue
     * consumes that same frame here, so s->time_left tracks the game's timer 1:1
     * from row 0 on and no observation compensates.  Nothing arena-side has run
     * at row 0 -- in particular the starting Weapon nodes are only created (by
     * bt_character_starting_apply, inside bt_enter_wave above), so their fresh
     * get_next_cooldown(true) draw is still whole (v5 s1 row 0 reads 1.0 and row
     * 1 the first decrement); the first bt_core_step is the wave's first arena
     * frame.  This is the same one-frame split every later wave gets from its GO
     * transition (bt_core_step's shop_go_pending exit). */
    s->time_left -= (bt_clock_t)BT_DT;
    if (s->time_left < (bt_clock_t)0.0f) s->time_left = (bt_clock_t)0.0f;
    /* The fresh Main scene's player runs update_player_stats(true): the wave's
     * first LiveStats snapshot equals the stat layer (after every wave-entry
     * stat add above) at full health. */
    bt_player_stats_reset(s);
    s->ep_start_wave = (unsigned short)(s->wave > 0 ? s->wave : 1);
    s->snap_last_wave = 0;
    s->ep_from_snapshot = 0;
    bt_reward_anchor_reset(s);
}

BT_CORE_LINKAGE BT_HD void bt_core_add_log(BT_DEVICE BtState* s) {
    /* Primary objective: the wave REACHED.  The game records a run as
     * ProgressData's DifficultyScore (difficulty + wave): run_data.gd:1819
     * max_difficulty_beaten.set_info(current_difficulty, current_wave, ...) and,
     * past wave 20, main.gd:944 max_endless_wave_beaten.set_info(...,
     * RunData.current_wave, ...).  Log.perf therefore reports s->wave itself
     * (1..20 in the campaign, >20 in endless) so the sweep/eval metric IS the
     * game's record, instead of a waves/20 fraction that saturates at 1.0 and
     * cannot rank two endless runs.  score stays the kill count (the run
     * summary stat, not the record). */
    s->log.perf += (float)s->wave;
    if ((float)s->endless_max_wave > s->log.endless_wave)
        s->log.endless_wave = (float)s->endless_max_wave;
    s->log.entity_truncations += (float)s->entity_truncations;
    s->log.elite_slot_warnings += (float)s->elite_slot_warnings;
    s->log.projectile_truncations += (float)s->projectile_truncations;
    s->log.enemy_queue_wraps += (float)s->enemy_queue_wraps;
    s->log.summon_queue_wraps += (float)s->summon_queue_wraps;
    s->log.score += (float)s->kills;
    s->log.episode_return += s->episode_return;
    s->log.episode_length += (float)s->ticks;
    s->log.n += 1.0f;
    s->log.start_wave += (float)(s->ep_start_wave > 0 ? s->ep_start_wave : 1);
    if (s->ep_from_snapshot) {
        s->log.snapshot_starts += 1.0f;
        s->log.perf_snapshot += (float)s->wave;
        s->log.episode_return_snapshot += s->episode_return;
    }
    s->log.shop_actions += (float)s->ep_shop_actions;
    s->log.shop_visits += (float)s->ep_shop_visits;
    s->log.shop_budget_hits += (float)s->ep_shop_budget_hits;
    s->log.rew_kill += s->ep_rew_kill;
    s->log.rew_wave += s->ep_rew_wave;
    s->log.rew_death += s->ep_rew_death;
    s->log.rew_buy += s->ep_rew_buy;
    s->log.rew_upgrade += s->ep_rew_upgrade;
    s->log.rew_shaping += s->ep_rew_shaping;
    s->log.rew_gold += s->ep_rew_gold;
}
/* spawner.gd:9-18: a spawner's death emits its child spawns (forward decl). */
BT_HD static void bt_spawn_death_children(BT_DEVICE BtState* s, float x, float y, int kind, int src,
                                         int charmed_by);
/* Drop a gold material entity at (x,y) (items/materials/gold.gd, dropped by
 * main.gd spawn_gold from a kill's stats.value). */
BT_HD static void bt_spawn_material(BT_DEVICE BtState* s, float x, float y, int value) {
    if (value <= 0) return;
    int slot = -1;
    for (int i = 0; i < BT_MAX_MAT; i++) if (!s->matalive[i]) { slot = i; break; }
    if (slot < 0) return;
    /* main.gd:720-731 spawn_gold: a pooled coin is Gold.INITIAL_VALUE (1); while
     * RunData.bonus_gold > 0 it absorbs min(value, bonus_gold) and the ORIGINAL
     * value is removed from bonus_gold (run_data.gd:697-706 clamps to >= 0). */
    if (s->bonus_gold > 0) {
        int orig = value;
        int add = orig < s->bonus_gold ? orig : s->bonus_gold;
        s->bonus_gold -= orig;
        if (s->bonus_gold < 0) s->bonus_gold = 0;
        value = orig + add;
    }
    s->matx[slot] = x; s->maty[slot] = y;
    /* item.gd:26-45: a pooled/fresh Item is reset() before drop(), and only
     * drop() sets `rotation`; bt_loot_spawn_gold writes the drawn drop angle
     * into mat_rot AFTER this call, so a caller that creates a slot without the
     * drop draws (a fixture, or a future non-gold material) gets the defined
     * unrotated box instead of a stale angle. */
    s->mat_rot[slot] = 0.0f;
    s->matval[slot] = value;
    s->matspd[slot] = BT_ATTRACT_SPEED;
    s->mat_by[slot] = 0;                 /* item.gd: attracted_by = null */
    s->mat_attr[slot] = 0;               /* ... and no attractor yet        */
    s->mat_mob[slot] = -1;               /* not owned by an evil_mob yet */
    /* main.gd:737 push_back ordering for _active_golds */
    s->mat_seq[slot] = s->mat_seq_next++;
    s->mat_home[slot] = (unsigned char)bt_scalar_gold_spawn_attract(s);
    if (s->mat_home[slot]) {
        /* main.gd:740-746: the instant_gold_attracting roll, when the player
         * owns `stat_has_lootworm` AND a Lootworm node exists, hands the gold to
         * the LOOTWORM (attracted_by = lootworms[player_index]), not the player.
         * The gold is then pet-owned exactly like a claimed one: mat_by holds
         * slot+1 and mat_attr must be 2 so bt_pet_gold_step/bt_pet_gold_query step and pick it and the
         * player's own magnet pass keeps skipping it (mat_by != 0). */
        for (int p = s->pet_n - 1; p >= 0; p--) {
            if (!s->pet_alive[p] || s->pet_opcode[p] != BT_ITEMEFF_LOOTWORM) continue;
            s->mat_by[slot] = (unsigned char)(p + 1);
            s->mat_attr[slot] = 2;
            s->mat_home[slot] = 0;
            break;
        }
    }
    s->matalive[slot] = 1;
    if (slot >= (int)s->mat_used) s->mat_used = (unsigned short)(slot + 1);
    s->matcount++;
}

/* The (k+1)-th live gold in the source's insertion order.  main.gd:737
 * push_back / :797 erase keeps `_active_golds` insertion-ordered, and
 * bt_spawn_material records each gold's spawn sequence, so the k-th smallest
 * mat_seq is the source list's k-th entry.  The (seq, slot) key is total, so a
 * fixture that never wrote a sequence still gets a deterministic order.
 * Precondition: k < the number of live golds.  Shared by the player's
 * MAX_GOLDS boost pick (bt_loot_spawn_gold) and target_rand_gold_pos. */
BT_HD static int bt_loot_gold_ordered_slot(BT_DEVICE BtState* s, int k) {
    unsigned int last_seq = 0u;
    int last_slot = -1;
    int found = 0;
    for (int n = 0; n <= k; n++) {
        unsigned int best_seq = 0xFFFFFFFFu;
        int best_slot = -1;
        for (int m = 0; m < (int)s->mat_used; m++) {
            if (!s->matalive[m]) continue;
            unsigned int seq = s->mat_seq[m];
            if (n > 0 && (seq < last_seq || (seq == last_seq && m <= last_slot))) continue;
            if (seq < best_seq || (seq == best_seq && (best_slot < 0 || m < best_slot))) {
                best_seq = seq; best_slot = m;
            }
        }
        if (best_slot < 0) break;
        last_seq = best_seq; last_slot = best_slot;
        found = best_slot;
    }
    return found;
}

/* unit.gd:67-71: a unit's BurningTimer starts at the 0.5 s wait_time of
 * unit.tscn, scaled once when the unit is spawned by the summed
 * burning_cooldown_increase/reduction player effects:
 *   wait_time = max(0.1, 0.5 * (1 + increase - reduction))
 * Both buckets are plain effects with no core stat id (eyes_surgery and
 * frozen_heart key them), so they live in scalar_effect under their EMITTED
 * keys. The result is quantised to whole 60 Hz frames (Godot's Timer fires on a
 * frame boundary; the fractional remainder is a sub-frame effect the fixed-step
 * core cannot express). The source freezes the value at unit spawn; the core
 * re-derives it when a burning starts because it keeps no per-enemy timer
 * field. */
BT_HD static float bt_burn_period_frames(BT_DEVICE BtState* s) {
    float red = 0.0f, inc = 0.0f;
    if ((int)BT_ISTR_BURNING_COOLDOWN_REDUCTION < BT_NITEM_STRS)
        red = s->scalar_effect[BT_ISTR_BURNING_COOLDOWN_REDUCTION];
    if ((int)BT_ISTR_BURNING_COOLDOWN_INCREASE < BT_NITEM_STRS)
        inc = s->scalar_effect[BT_ISTR_BURNING_COOLDOWN_INCREASE];
    float wt = 0.5f * (1.0f + (inc - red) / 100.0f);
    if (wt < 0.1f) wt = 0.1f;
    float f = bt_roundf(wt * 60.0f);
    return f < 1.0f ? 1.0f : f;
}

/* unit.gd:618-646 apply_burning: applying a burning while one is already active
 * does NOT restart the BurningTimer -- damage and duration keep the max of the
 * old and the new BurningData (chance/spread likewise). eburn therefore holds
 * the remaining FRAMES of the burning (duration ticks * the BurningTimer
 * period) and each timeout deals the damage once and decrements the duration by
 * one (unit.gd:661-707). `dur_ticks` is BurningData.duration. */
BT_HD static void bt_apply_shared_burn(BT_DEVICE BtState* s, int j, float dmg, float dur_ticks) {
    int period = (int)bt_burn_period_frames(s);
    float frames = dur_ticks * period;
    if (s->eburn[j] > 0.0f) {
        // unit.gd:790–814，刷新持续次数时保留下一次伤害的触发时点。
        int remaining = (int)s->eburn[j] % period;
        if (remaining) frames -= period - remaining;
        if (dmg > s->eburndmg[j]) s->eburndmg[j] = dmg;
        if (frames > s->eburn[j]) s->eburn[j] = frames;
    } else {
        bt_combat_audio_enemy_burn_apply(s, (int)s->ekind[j], (int)s->eneutral[j]);
        s->eburn[j] = frames;
        s->eburndmg[j] = dmg;
    }
}

#include "brotato_burn_sources.h"

/* main.gd:484-491: when the PLAYER kills a Boss -- an elite counts, its scene
 * instances boss.tscn and lives in the same `bosses` list -- on the final wave
 * and at most one boss/elite is still alive, the run's ending is decided:
 *   is_endless_run -> ZoneService.get_additional_groups(int((wave/10.0)*3), 90)
 *                     is appended LAST in the wave's group list with
 *                     spawn_timing = int(elapsed + i) per copy, and
 *                     RunData.all_last_wave_bosses_killed = true;
 *   else           -> the wave timer restarts with wait_time 0.1 s, i.e. the
 *                     wave ends ~0.1 s later (the campaign win path).
 * get_additional_groups(nb, wave_duration = 60, bonus_enemies_per_group = 1):
 * with those defaults it is nb = int((20/10.0)*3) = 6 copies at duration 90 and
 * bonus 1 (NOT nb/5), each copy still drawing its unit kind / area / edge /
 * interval, and only THEN is spawn_timing overwritten.
 * `elapsed` is the same wave-clock bt_fire_groups uses
 * (wave_timer.wait_time - wave_timer.time_left, one frame ahead in this core). */
BT_HD static void bt_last_wave_boss_transition(BT_DEVICE BtState* s) {
    int alive = 0;
    for (int i = bt_enemy_next(s, 0, 1); i < (int)s->e_used; i = bt_enemy_next(s, i + 1, 1))
        if (s->ealive[i] && !s->eneutral[i] && s->eelite[i] != 0) alive++;
    if (alive > 1) return;                 /* get_nb_bosses_and_elites_alive() <= 1 */
    if (s->endless) {
        int nb = (int)(((float)s->wave / 10.0f) * 3.0f);   /* 6 at wave 20 */
        bt_clock_t elapsed = (bt_clock_t)s->wave_duration - s->time_left;
        int before = s->n_live_groups;
        int n = before;
        bt_build_endless_groups(s, nb, 90, 0, 1, 0, &n);   /* main.gd:549: default roster */
        for (int g = before; g < n; g++) {
            s->lg_timing[g] = (unsigned short)(int)(elapsed + (float)(g - before));
            s->group_fired[g] = 0;
            s->group_repeating[g] = 0;
            s->group_interval[g] = 0.0f;
            s->group_next_elapsed[g] = 0.0f;
            s->live_mult[g] = 1;
        }
        s->n_live_groups = n;
        s->all_last_wave_bosses_killed = 1;
    } else {
        s->time_left = 0.1f;               /* _wave_timer.wait_time = 0.1; start() */
    }
}

/* Drop gold/consumable + credit materials/XP for one killed enemy. Gold and XP
 * are 1:1 at pickup (main.gd:844-854) and derive from stats.value with the
 * kill drop chance (main.gd:604-620). Consumable rolls use the per-kind
 * item_drop_chance damped by items spawned this wave. */
BT_HD static void bt_fire_shot(BT_DEVICE BtState* s, int i, BtAttack A, float mvx, float mvy);

BT_HD static void bt_enemy_death_fire_at(BT_DEVICE BtState* s, int j, BtAttack A,
                                          float x, float y) {
    float old_x = s->ex[j], old_y = s->ey[j];
    unsigned char shots = s->eshots[j];
    s->ex[j] = x; s->ey[j] = y;
    bt_fire_shot(s, j, A, 0.0f, 0.0f);
    s->eshots[j] = shots;
    s->ex[j] = old_x; s->ey[j] = old_y;
}

/* dimetrodon.gd:39-55 / pufferfish.gd:33-42 die(): with more than 0.5 s on the
 * wave timer and no cleaning_up, a unit fires its configured immediate death
 * rounds before Enemy.die.  bloated_pufferfish.gd:62-79 queues a third round
 * after PENDING_BEFORE_DIE_DURATION and keeps its death position. */
BT_HD static void bt_enemy_death_shot(BT_DEVICE BtState* s, int j, int cleaning_up) {
    if (s->eneutral[j] || cleaning_up) return;
    int kind = s->ekind[j];
    short ds = BT_KIND_DEATH_SHOT[kind];
    short dc = BT_KIND_DEATH_CROSS_SHOT[kind];
    short dd = BT_KIND_DEATH_DELAYED_SHOT[kind];
    if ((ds < 0 && dc < 0) || !(s->time_left > (bt_clock_t)0.5)) return;
    s->e_death_shot_x[j] = s->ex[j];
    s->e_death_shot_y[j] = s->ey[j];
    if (s->e_death_shot[j] && ds >= 0)
        bt_enemy_death_fire_at(s, j, BT_DEATH_SHOTS[ds], s->ex[j], s->ey[j]);
    if (s->e_death_cross_shot[j] && dc >= 0)
        bt_enemy_death_fire_at(s, j, BT_DEATH_SHOTS[dc], s->ex[j], s->ey[j]);
    if (s->e_death_shot[j] && !s->e_death_cross_shot[j] && dd >= 0)
        s->e_death_shot_delay[j] = BT_KIND_DEATH_DELAY_FRAMES[kind];
}

BT_HD static void bt_burning_kill_stats(BT_DEVICE BtState* s);

BT_HD static void bt_resolve_enemy_death(BT_DEVICE BtState* s, int j, int allow_loot, int cleaning_up,
                                          int burn_kill) {
    if (!s->ealive[j]) return;
    bt_enemy_death_shot(s, j, cleaning_up);
    if (!s->eneutral[j]) bt_orbit_free(s, j);
    int kind = s->ekind[j];
    BT_CONST_PTR(BtUnitKind) K = bt_kunit(s, j);
    /* main.gd's died handlers read enemy.global_position before the body step
     * is synchronized back to its Node. Keep the corpse's integrated ex/ey,
     * but originate loot, death explosions and children at that Node pose. */
    float x = s->ehx[j], y = s->ehy[j];
    int burning = burn_kill || s->eburn[j] > 0.0f;
    /* enemy.gd:25 `_idle_playback_speed = rand_range(1, 3)` is drawn ONCE per
     * NODE (the member initializer), so it lives in the slot's pool ledger row,
     * not in a per-life field.  Sample it here -- the only consumer is the
     * death clip's playback_speed, and bt_enemy_pool_release below retires
     * e_instance[j], after which the row is no longer resolvable. */
    {
        bt_u64 idle_bits;
        if (bt_enemy_init_find(s, j, BT_INITDEST_IDLE_PLAYBACK, BT_INIT_ROOT_STATE, &idle_bits))
            s->edidl[j] = bt_rng_f64_to_float_bits(idle_bits);
    }
    /* a neutral's node identity is retired only when its death animation ends */
    if (s->eneutral[j]) bt_neutral_uid_retire(s, j);
    /* enemy-specific death linkage (brotato_enemy_lifecycle.h): clear
     * source_spawner, release the gold an evil_mob owned, kill a stargazer's
     * linked lung, enrage the stargazers linked to a lung that dies not full.
     * Runs BEFORE the pool release so the dying unit's instance is resolvable. */
    bt_enemy_lifecycle_on_death(s, j);
    if (!s->eneutral[j]) {
        /* The engine delivers a hit kill in the idle pass AFTER that frame's
         * physics step, so the node still took that step as a LIVE body -- and
         * the arrival snap (unit.gd:_integrate_forces; for a follow-target enemy
         * the movement behavior's target IS the player's global_position) is part
         * of that step and REPLACES its displacement.  This tick registers the
         * kill before the enemy pass, so the enemy never takes that step here:
         * reproduce it now, applying only the snap's teleport.  Must run before
         * the pool release below, because bt_enemy_force_target refuses a
         * released instance (measured: inserting it after the release is inert).
         * Engine evidence (retail_order/s1 tick 629): the killed enemy 27519 is
         * reported at the player's exact position (2023.924194, 1471.782715),
         * and the next row at that position minus the cached-command
         * displacement (2020.505615 = 2023.924194 - 205.65/60).  With this step
         * reproduced, that capture's first divergence moves from 629 to 872. */
        if (s->ealive[j] && s->edying[j] == 0) {
            BtVec2 sn_tg = bt_v2zero();
            int sn_ht = bt_enemy_force_target(s, j, &sn_tg);
            if (sn_ht) {
                BtIntegrateResult sn = bt_integrate_forces(
                    bt_v2(s->ex[j], s->ey[j]), bt_v2(s->e_cmdvx[j], s->e_cmdvy[j]), BT_DT,
                    0.0f, 0.0f, bt_generation_map_width(s), bt_generation_map_height(s), BT_KIND_BORDER_CLAMP[s->ekind[j]],
                    sn_ht, sn_tg, 1, 0);
                if (sn.snapped) { s->ex[j] = sn.origin.x; s->ey[j] = sn.origin.y; }
            }
        }
        unsigned short instance = s->e_instance[j];
        if (instance != BT_POOL_NO_INST) s->pool_shots[instance] = s->eshots[j];
        bt_enemy_pool_release(s, instance);
        s->e_instance[j] = (unsigned short)BT_POOL_NO_INST;
        /* the node keeps this identity while its death clip runs: the frozen
         * Unit._integrate_forces_velocity is written back to the instance
         * (pool_lastvx/vy) when free_entity() parks it, 60 frames from here. */
        s->e_dead_inst[j] = instance;
    }
    if (s->zone_n[j]) bt_zone_remove(s, j, 0, s->zone_n[j]);
    bt_enemy_set_alive(s, j, 0);
    s->phys.bodies[j].active = 0;
    /* The node stays in the scene: entity.gd:88-100 plays the death animation
     * and free_entity()/add_node_to_pool only remove it BT_POOL_DEATH_FRAMES
     * frames later (one more for a death the engine registers from its IDLE
     * pass, BT_POOL_DEATH_IDLE_EXTRA -- see bt_enemy_clean_up_room), so the
     * observation still sees it.  edkx/edky is die()'s stored knockback
     * (unit.gd:348, seeded from this hit's raw amount floored
     * at MIN_DEATH_KNOCKBACK_AMOUNT) and edvx/edvy continues the velocity the
     * slot had cached for the step after the death (the live body's
     * phys.bodies[j].vel, which bt_enemy_dying_step stops replacing only once
     * the death knockback takes over). */
    if (s->edying[j] == 0) {
        bt_enemy_set_dying(s, j, (unsigned char)BT_POOL_DEATH_FRAMES);
        /* entity.gd:73 die() plays the `death` clip at playback_speed 1.  A hit
         * kill is registered from the deferred boundary at the END of the
         * physics pass, so the SAME frame's idle pass still advances the freshly
         * started clip once: the node's first observable position is 1/60
         * (measured: a weapon kill's kill row reports current_animation_position
         * 0.016667).  bt_enemy_clean_up_room zeroes it for its idle-pass kills. */
        s->edpos[j] = BT_DT;
        s->edspd[j] = 1.0f;
        s->edkx[j] = s->edkbx[j];
        s->edky[j] = s->edkby[j];
        /* the corpse's first step: the command the node still carried
         * (Unit._integrate_forces_velocity), NOT the body's current velocity
         * (see e_cmdvx/e_cmdvy). */
        s->edvx[j] = s->e_cmdvx[j];
        s->edvy[j] = s->e_cmdvy[j];
    }
    s->epend_die[j] = 0;
    bt_burn_sources_clear(s, j);
    s->ecount--;
    s->kills++;
    /* entity.gd:63, main.gd:539-618,675: can_drop_loot gates only spawn_loot. */
    if (!cleaning_up && !s->eneutral[j]) {
        int cls = bt_kind_class(kind);
        if (cls == 1) s->elites_killed_this_run++;
        else if (cls == 2) s->bosses_killed_this_run++;
        if (bt_kind_is_loot_alien(s, kind)) s->loot_aliens_killed_this_run++;
    }
    // spawner.gd:9、bloated_spawner.gd:9、blobfish.gd:31、infected_blobfish.gd:31，清场不抽取子代位置。
    if (cleaning_up) return;
    /* main.gd:477-496 _on_enemy_died, in source order: the Boss branch of the
     * `enemy_killed_by_player` block runs BEFORE dmg_when_death / projectiles /
     * explode.  The spawner's `_on_boss_died` already erased the dying boss from
     * `bosses` (it connected first), and ealive[j] is already 0 here, so the
     * alive count below excludes it -- exactly the source's
     * get_nb_bosses_and_elites_alive(). */
    if (!s->eneutral[j] && bt_kind_class(kind) != 0 && s->wave == BT_WAVES)
        bt_last_wave_boss_transition(s);
    if (!s->eneutral[j]) {
        /* entity.die() emits "died" BEFORE the subclass extras, so main.gd's
         * handler -- explode_on_death at the DYING ENEMY's position
         * (main.gd:525-536 handle_explode_effect(explode_on_death,
         * enemy.global_position, ...)) -- runs before spawn_loot and before a
         * spawner's own child emits.  Only a player-owned row of that key
         * produces anything, and the call only queues a pool slot: the
         * explosion ticks later, so a chain of deaths never recurses.  A neutral
         * runs main.gd's tree branch instead. */
        (void)bt_item_expl_on_key(s, BT_ISTR_EXPLODE_ON_DEATH, x, y);
        /* main.gd:599-601: then explode_on_evolved_death for a meca/mutant one */
        if (s->eevo[j]) (void)bt_item_expl_on_key(s, BT_ISTR_EXPLODE_ON_EVOLVED_DEATH, x, y);
        // main.gd:543,603–615，最后一次燃烧伤害结算时，燃烧计时器可能已经归零。
        if (!cleaning_up && burning) {
            if (bt_chance_pct(s, (int)s->character_fire_puddle_chance))
                bt_item_fire_puddle_spawn(s, x, y, s->character_fire_puddle_burning, 1.6f, 1.6f);
            bt_burning_kill_stats(s);
        }
    }
    if (allow_loot && K->can_drop_consumables) {
        double item_chance = bt_loot_item_chance(s, K, s->items_spawned_this_wave, s->wave);
        int boss = !s->eneutral[j] && bt_loot_is_boss(kind);
        int dug = !s->eneutral[j] && !K->always_drop_consumables && s->crate_dig[j] &&
                  bt_chance(s, (float)s->crate_dig[j] / 10000.0f);
        int consumable = dug ? bt_loot_consumable_for_tier(s, 1 /* Tier.UNCOMMON */)
                             : bt_loot_roll_consumable(s, K, item_chance, boss, s->wave);
        if (consumable >= 0) {
            if (bt_loot_counts_toward_wave(consumable)) s->items_spawned_this_wave++;
            int slot = -1;
            for (int c = 0; c < BT_MAX_CONS; c++) {
                if (!s->conalive[c]) { slot = c; break; }
            }
            if (slot < 0) { s->pend_overflow = 1; s->pend_drop_cons++; }
            else {
                s->conx[slot] = x; s->cony[slot] = y;
                s->conkind[slot] = (unsigned char)consumable;
                s->conalive[slot] = 1;
                if (slot >= (int)s->con_used) s->con_used = (unsigned short)(slot + 1);
                s->con_seq[slot] = s->con_seq_next++;
                /* consumable.gd is an Item: the same reset()+drop() state, the
                 * spawn draws of main.gd:631-645 (dist + push_back_destination,
                 * no rotation/sprite draw) and _current_speed = 500. */
                s->conspd[slot] = BT_ATTRACT_SPEED;
                s->con_attr[slot] = 0;                 /* attracted_by = null */
                bt_loot_consumable_arc(s, x, y, (int)K->gold_spread, s->con_arc[slot]);
            }
        }
        bt_evo_loot(s, j, x, y, (int)K->gold_spread);
    }
    if (allow_loot && bt_loot_gold_drop(s, K, s->eneutral[j], s->wave, s->is_horde_wave)) {
        float base_value = bt_enemy_death_gold_value(s, j, (float)K->value);
        double value = bt_loot_gold_value(s, s->eneutral[j], base_value);
        /* main.gd:777-780: the dying unit's effect-behavior gold modifier
         * (curse_enemy_effect_behavior.gd:20-21 -> +33%) multiplies the drop,
         * BEFORE gold_spread (main.gd:618). */
        value *= bt_enemy_curse_gold_value_mult(s, j);
        value *= bt_generation_poacher_material_factor(s, x, y);
        bt_loot_spawn_gold(s, value, x, y, bt_loot_gold_spread(K, value));
    }
    if (!s->eneutral[j]) {
        bt_spawn_death_children(s, x, y, kind, j, bt_enemy_lifecycle_charmed_by(s, j));
        if (s->n_death_events >= BT_MAX) { s->stat_reg_overflow = 1; return; }
        int event = s->n_death_events++;
        s->death_stack[event] = (unsigned short)j;
        s->death_phase[event] = 0;
    }
}

/* entity_spawner.gd:683-705 sets cleaning_up before killing the room, so
 * dead enemies can remain in the spawner arrays (lines 498-509). rl_obs.gd
 * excludes them immediately. Only slot reuse waits for the death animation
 * (entity.gd:72-80,111-121). */
BT_HD static void bt_enemy_clean_up_room(BT_DEVICE BtState* s) {
    s->bh_active = 0;   /* main.gd:1226 frees _enemy_projectiles with the BulletHell */
    int kills0 = s->kills;
    int pe = s->n_pend_enemy, pt = s->n_pend_tree;
    int pb = s->n_pend_boss, ps = s->n_pend_summons;
    for (int i = bt_enemy_next(s, 0, 1); i < (int)s->e_used; i = bt_enemy_next(s, i + 1, 1)) {
        if (!s->ealive[i]) continue;
        bt_mark_enemy_dead(s, i, 0, 1);
        /* this death came from the idle pass: its node misses the kill frame's
         * AnimationPlayer advance and retains its slot one frame longer. */
        if (s->edying[i] == (unsigned char)BT_POOL_DEATH_FRAMES) {
            bt_enemy_set_dying(s, i, (unsigned char)(BT_POOL_DEATH_FRAMES + BT_POOL_DEATH_IDLE_EXTRA));
            /* play("death") ran in the WaveTimer's `timeout`, i.e. AFTER this
             * frame's AnimationPlayer pass: the clip starts at 0, one advance
             * behind a hit kill's. */
            s->edpos[i] = 0.0f;
        }
    }
    /* cleaning_up credits no kill and lets no spawn out (the queue tails the
     * deaths appended are dropped; the next wave start clears them anyway). */
    s->kills = kills0;
    s->n_pend_enemy = pe; s->n_pend_tree = pt;
    s->n_pend_boss = pb; s->n_pend_summons = ps;
}

BT_HD static void bt_mark_enemy_dead(BT_DEVICE BtState* s, int j, int allow_loot, int cleaning_up) {
    bt_resolve_enemy_death(s, j, allow_loot, cleaning_up, 0);
}

BT_HD static void bt_credit_kill(BT_DEVICE BtState* s, int j, int allow_loot) {
    bt_mark_enemy_dead(s, j, allow_loot, 0);
    bt_drain_death_events(s);
}

/* unit.gd:344-356: a LETHAL hit does NOT run die() inline -- it call_deferred()s
 * it, and that deferred call is drained later in the SAME MessageQueue flush
 * (message_queue.cpp flush() swaps buffers at entry, so a call pushed while the
 * flush is running is picked up by the same flush).  Everything a hit does
 * (damage, the crit/burn rolls, hitbox.killed_something, heal/gold-on-kill)
 * therefore finishes for EVERY target of the flush before the first die() body
 * runs, and the die() bodies then run in the order the hits landed: loot drops,
 * gold, XP, the death-spawn children -- all of that frame's loot RNG.
 *
 * bt_queue_kill records the slot in that order; bt_drain_kill_q runs the kills
 * once, at the end of the frame's hit phases (the sim's equivalent of the
 * single flush).  epend_die is unit.gd:266-267: a lethal hit already queued
 * makes take_damage return [0, 0, false] for every later hit of the same
 * flush, and it also keeps a slot from being queued twice. */
BT_HD static void bt_queue_kill(BT_DEVICE BtState* s, int j) {
    if (j < 0 || j >= BT_MAX) return;
    if (s->epend_die[j] || !s->ealive[j]) return;
    s->epend_die[j] = 1;
    if (s->n_kill_q >= BT_MAX) { s->stat_reg_overflow = 1; return; }
    s->ekill_q[s->n_kill_q++] = (unsigned short)j;
}

/* unit.tscn's BurningTimer (unit.gd:661-707) fires in SceneTree::iteration's
 * "physics_process_internal" group, which runs BEFORE the "physics_process"
 * group and before that iteration's MessageQueue::flush (scene_tree.cpp:603-609).
 * Its take_damage therefore pushes the deferred die() into the READ buffer of
 * the coming flush, while the area hits' die()s are pushed INTO THE WRITE buffer
 * by the flush itself (each hurt_area_entered_deferred runs and queues its own
 * die).  The flush drains the read buffer first, so the order inside one frame is
 *   every area hit  ->  every burn die()  ->  every area die()
 * (unit.gd:344-356).  bt_queue_burn_kill records the first rank. */
BT_HD static void bt_queue_burn_kill(BT_DEVICE BtState* s, int j) {
    if (j < 0 || j >= BT_MAX) return;
    if (s->epend_die[j] || !s->ealive[j]) return;
    s->epend_die[j] = 1;
    if (s->n_kill_tq >= BT_MAX) { s->stat_reg_overflow = 1; return; }
    s->ekill_tq[s->n_kill_tq++] = (unsigned short)j;
}

/* Run every queued die() body: the Timer rank (burning) first, then the area
 * hits in hit order. */
BT_HD static void bt_drain_kill_q(BT_DEVICE BtState* s) {
    int tn = s->n_kill_tq;
    s->n_kill_tq = 0;
    for (int i = 0; i < tn; i++) {
        int j = (int)s->ekill_tq[i];
        bt_resolve_enemy_death(s, j, 1, 0, 1);
        bt_drain_death_events(s);
    }
    int n = s->n_kill_q;
    s->n_kill_q = 0;
    for (int i = 0; i < n; i++) bt_credit_kill(s, (int)s->ekill_q[i], 1);
}

/* Bull explode_on_hit (player.gd:443-485): the CHARACTER's own
 * ItemExplodingEffect row (bull_effect_4.tres) -- fires on ANY damage taken, no
 * cooldown.  It now runs through the SAME deferred PlayerExplosion pool and
 * lifecycle as every item explosion (brotato_item_explosions.h
 * bt_item_expl_char_explode -> bt_item_expl_spawn_geom -> bt_item_expl_tick):
 * explosion.tscn's Hitbox CircleShape2D 147.34 @ (0,3) scaled by the node scale,
 * damage (30 + 3*stat) * the exploding multiplier, the source's two Utils._rng
 * offset draws, the node's own explosion_sounds once per freshly instantiated
 * node, and the crit rolled PER TARGET inside the tick through the one shared
 * enemy-explosion primitive.  No immediate per-target loop, no separate crit
 * policy and no count fold remain.
 *
 * Returns the pool slot (>= 0) or -1, like bt_item_expl_spawn. */
#if defined(__METAL_VERSION__)
__attribute__((noinline))
#endif
BT_HD static int bt_explode(BT_DEVICE BtState* s) {
    return bt_item_expl_char_explode(s);
}

/* item_service.gd:313-450: profile restrictions shared by shops and crates. */
BT_HD static int bt_item_shop_ok(unsigned short character, unsigned short it) {
    BT_CONST_PTR(BtItem) item = &BT_ITEMS[it];
    if (item->max_nb == 0) return 0;
    /* NOTE: template is_cursed is NOT a shop ban -- the DLC duplicates/curses
     * offers during generation (BT_DLC1_CURSE_*). Curse is tracked as a real
     * stat elsewhere; this filter only removes permanent pool members. */
    if (item->group_mask & bt_character_ban_group_mask(character)) return 0;
    if (bt_character_item_banned(character, it)) return 0;
    return 1;
}


/* Apply one item's stat effects to the player (shop buy / deferred item box). */
/* BT_ISTR_* interned stat key -> core stat id (0..18); 255 = unmapped. */
BT_HD static int bt_core_id_from_istr(unsigned short k) {
    switch (k) {
    case BT_ISTR_STAT_MAX_HP: return 0;
    case BT_ISTR_STAT_HP_REGENERATION: return 1;
    case BT_ISTR_STAT_ARMOR: return 2;
    case BT_ISTR_STAT_SPEED: return 3;
    case BT_ISTR_STAT_DODGE: return 4;
    case BT_ISTR_STAT_PERCENT_DAMAGE: return 5;
    case BT_ISTR_STAT_MELEE_DAMAGE: return 6;
    case BT_ISTR_STAT_RANGED_DAMAGE: return 7;
    case BT_ISTR_STAT_ELEMENTAL_DAMAGE: return 8;
    case BT_ISTR_STAT_CRIT_CHANCE: return 9;
    case BT_ISTR_STAT_LUCK: return 10;
    case BT_ISTR_STAT_HARVESTING: return 12;
    case BT_ISTR_STAT_CURSE: return 13;   /* DLC curse stat */
    case BT_ISTR_STAT_EVOLUTION: return BT_STAT_EVOLUTION;
    /* Source upgrade-only stats. The shipped pool (UpgradePool measurement:
     * 16 stats x 4 tiers) covers ids 0..10, 12, 15, 16, 17, 18; accuracy (14)
     * and crit_damage (11) are NOT pooled, so id 14 currently has no producer
     * anywhere in the recovered sources (Keys.accuracy_hash == "accuracy" is a
     * weapon-effect key, and the "stat_accuracy" upgrade key is not interned
     * here because no item effect uses it). The interned "accuracy" key is still
     * mapped so item rows carrying it feed id 14.
     * NOTE: "stat_crit_damage" (-> core id 11) is likewise NOT interned by
     * extract_items.py -- the recovered items never key on it (only the
     * non-pooled crit_damage upgrade effect resources do), so no
     * BT_ISTR_STAT_CRIT_DAMAGE constant exists to add here. If a future
     * generation interns it, add `case ...: return 11;`. */
    case BT_ISTR_ACCURACY: return 14;               /* "accuracy" */
    case BT_ISTR_STAT_ATTACK_SPEED: return 15;
    case BT_ISTR_STAT_ENGINEERING: return 16;
    case BT_ISTR_STAT_LIFESTEAL: return 17;
    case BT_ISTR_STAT_RANGE: return 18;
    default: return 255;
    }
}

/* Core stat id 0..18 accessors (max_hp, regen, armor, speed, dodge, dmg_pct,
 * melee, ranged, elemental, crit, luck, crit_dmg, harvest, curse, accuracy,
 * attack_speed, engineering, lifesteal, range). Used by the generated stat
 * links and item effects.
 *
 * Source layering (run_data.gd:1305-1313, temp_stats.gd:37-42,
 * linked_stats.gd:12-78): Utils.get_stat = RunData.get_stat + TempStats.get_stat
 * + LinkedStats.get_stat, each of which is `raw * get_stat_gain`. The core
 * stores the three raw layers in stat_raw/temp_stat/link_stat and the gain
 * multiplier in stat_gain; bt_core_stat_read returns that UNGAINED-in-storage,
 * gained-on-read effective value (uncapped -- get_capped_stat is applied by
 * bt_core_stat_capped and the observable-field sync). */
BT_HD static float bt_core_stat_read(BT_DEVICE BtState* s, int id) {
    if (id < 0 || id >= BT_NSTATS) return 0.0f;
    return (s->stat_raw[id] + s->temp_stat[id] + s->link_stat[id]) * s->stat_gain[id];
}

/* utils.gd:469-484 get_capped_stat: only hp/speed/dodge/crit have a *_cap
 * effect (crit_chance_cap defaults to LARGE and no item keys it here). */
BT_HD static float bt_core_stat_capped(BT_DEVICE BtState* s, int id) {
    float v = bt_core_stat_read(s, id);
    switch (id) {
    case 0: case 3: case 4: case 9: {
        return bt_cap_apply(v, bt_stat_cap(id, s->stat_cap[id]));
    }
    case BT_STAT_CURSE:
        return 0.0f;
    default: return v;
    }
}

/* Derive every observable stat field from the raw/temp/link/gain layers. This
 * is player.gd:349-368 update_player_stats: max_hp = max(1, capped), speed uses
 * the capped speed stat, dodge the capped dodge /100, armor the plain stat; the
 * crit field carries the weapon's base crit_chance (bull_explosion_stats 3%)
 * plus the capped player stat, exactly as weapon_service.gd:253 does. Storage is
 * never clamped, so lowering a cap or expiring a temp restores the value. */
BT_HD static void bt_core_stat_sync(BT_DEVICE BtState* s) {
    float eff[BT_NSTATS];
    for (int i = 0; i < BT_NSTATS; i++)
        eff[i] = (s->stat_raw[i] + s->temp_stat[i] + s->link_stat[i]) * s->stat_gain[i];

    /* run_data.gd:301-302: get_player_max_health = max(1, get_capped_stat) as int
     * (truncated); the raw/gain layers stay float.  This is the IMMEDIATE
     * stat-layer value the observation reads (obs[1] max_hp/64, obs[0] the
     * denominator); the player's max_stats.health snapshot lives in p_max_hp and
     * is only moved by bt_player_stats_refresh (player.gd:349-368). */
    float m = bt_minf(eff[0], bt_stat_cap(0, s->stat_cap[0]));
    if (m < 1.0f) m = 1.0f;
    s->max_hp = (float)(int)m;

    float old_regen = s->regen;
    s->regen = eff[1];
    if (s->regen != old_regen) s->regen_timer = bt_regen_period(s->regen);
    /* player.gd:353: max_stats.armor = Utils.get_stat(armor) as int (truncated). */
    s->armor = (float)(int)eff[2];
    s->speed_pct = bt_core_stat_capped(s, 3);
    s->dodge = bt_core_stat_capped(s, 4) / 100.0f;
    s->dmg_pct = eff[5];
    s->melee = eff[6];
    s->ranged = eff[7];
    s->elemental = eff[8];
    s->dmg_stat = s->melee + s->ranged + s->elemental;
    s->crit = BT_BASE_CRIT + bt_core_stat_capped(s, 9) * 0.01f;
    /* crit_dmg is the weapon's crit_damage (bull_explosion_stats x1.5); the
     * player stat_crit_damage has no producer in the recovered sources (only the
     * unreachable crit_damage upgrade resources key it) and no reader. */
    s->crit_dmg = BT_BASE_CRIT_DMG;
    s->luck = eff[10];
    s->harvest = eff[12];
    s->curse = eff[13];
    s->accuracy = eff[14];
    s->attack_speed = eff[15];
    s->engineering = eff[16];
    s->lifesteal = eff[17];
    s->range_stat = eff[18];
    /* RunData.add_stat/remove_stat end with _are_player_stats_dirty[p] = true
     * (run_data.gd:1405/1414): every stat-layer change schedules the deferred
     * player stat refresh.  bt_player_stat_sync_step drains it. */
    s->stat_dirty = 1;
}

/* player.gd:349-368 update_player_stats(reset_current_health = false), the
 * deferred pass the StatsManager runs: the player's LiveStats are copied from
 * the CURRENT stat-layer values and, when max_stats.health grew, current health
 * follows by the increase (player.gd:361-363).  LiveStats.copy(max_stats,
 * set_health = false) does NOT clamp current health when the max shrinks
 * (unit/live_stats.gd:9-13), so a max decrease is left alone here too -- the
 * core's own `if (s->hp > s->p_max_hp)` in bt_player_stats_reset is only for the
 * fresh-player reset. */
BT_HD static void bt_player_stats_refresh(BT_DEVICE BtState* s) {
    float old_max = s->p_max_hp;
    s->p_max_hp = s->max_hp;
    s->p_speed_pct = s->speed_pct;
    s->p_armor = s->armor;
    s->p_dodge = s->dodge;
    if (s->p_max_hp > old_max) s->hp += s->p_max_hp - old_max;
    /* player.gd:368 check_hp_regen() closes update_player_stats; the regen gate
     * below reads p_max_hp/s->hp directly, so nothing is stored here. */
}

/* Fresh-player reset (player.gd:349-350 update_player_stats(true), run from
 * Player._ready and apply_items_effects at every wave's scene rebuild):
 * reset_current_health = true copies health from max_stats.health and applies no
 * heal, so the LiveStats snapshot equals the stat layer exactly. */
BT_HD static void bt_player_stats_reset(BT_DEVICE BtState* s) {
    s->p_max_hp = s->max_hp;
    s->p_speed_pct = s->speed_pct;
    s->p_armor = s->armor;
    s->p_dodge = s->dodge;
    s->hp = s->p_max_hp;
    s->stat_dirty = 0;
    s->stat_refresh_queued = 0;
}

/* One frame of the deferred player-stat pipeline.  Ordered exactly as the game
 * runs it, across two frame boundaries:
 *   1. run_data.gd:221-222 RunData._physics_process queues
 *      call_deferred("_emit_stats_updated") every physics frame; the deferred
 *      queue flushes after node callbacks and before the physics step. A dirty
 *      flag set before that flush is drained at the next frame boundary.
 *   2. run_data.gd:1418-1427 _emit_stats_updated emits "stats_updated" for every
 *      dirty player and clears the flag; main.gd:339 on_stats_updated ->
 *      stats_manager.gd:105-126 reload_stats enqueues the player.
 *   3. stats_manager.gd:20-31 StatsManager._physics_process walks the queue on
 *      the NEXT physics frame and calls player.update_player_stats().
 * So a change made in frame T is visible in the player's LiveStats on frame T+2:
 * the drain lands at the top of T+1 and the refresh at the top of T+2, exactly
 * the two-row lag measured on v4_demon_s1/probe_s1/probe_s2 (demon_effect_1
 * conversion raises max HP at row 179, current health heals at row 181). */
BT_HD static void bt_player_stat_sync_step(BT_DEVICE BtState* s) {
    if (s->stat_refresh_queued) {
        bt_player_stats_refresh(s);
        s->stat_refresh_queued = 0;
    }
    if (s->stat_dirty) {
        s->stat_refresh_queued = 1;
        s->stat_dirty = 0;
    }
}

/* Permanent stat gain (RunData.add_stat / get_player_effect): item effects,
 * upgrades, end-of-wave and harvest bonuses. Storage stays raw: the observable
 * fields pick the new value up through bt_core_stat_sync. */
BT_HD static void bt_core_stat_add(BT_DEVICE BtState* s, int id, float v) {
    if (id < 0 || id >= BT_NSTATS) return;
    s->stat_raw[id] += v;
    s->wpn_dirty = 1;   /* a weapon-feeding stat changed: clamp cooldowns at bt_core_step */
    bt_core_stat_sync(s);
}

/* Temporary stat gain (TempStats.add_stat / remove_stat): TempStatsPerInterval,
 * DecayingStats (on hit / on consumable), PercentDamage stacks, "stats next
 * wave" and the pet boost zone. Held in a separate layer so it can expire and
 * so perm_stats_only links can ignore it. */
BT_HD static void bt_core_stat_add_temp(BT_DEVICE BtState* s, int id, float v) {
    if (id < 0 || id >= BT_NSTATS) return;
    s->temp_stat[id] += v;
    s->wpn_dirty = 1;   /* a weapon-feeding TEMP stat changed: clamp cooldowns too */
    bt_core_stat_sync(s);
}

/* TempStats.reset(): drop every temporary contribution at a wave boundary. */
BT_HD static void bt_core_stat_reset_temp(BT_DEVICE BtState* s) {
    for (int i = 0; i < BT_NSTATS; i++) s->temp_stat[i] = 0.0f;
    bt_core_stat_sync(s);
}

#include "brotato_character_runtime.h"

/* --- item-granted structures/pets: registration + instantiation ------------
 * global/entity_spawner.gd never instantiates a structure/pet when the item is
 * acquired: StructureEffect.apply / PetEffect.apply only append the effect
 * INSTANCE to Keys.structures_hash / Keys.stat_pets_hash, and
 * _on_StructureTimer_timeout (StructureTimer = main.tscn Timer, autostart,
 * default wait_time 1 s; the whole main.tscn -- spawner included -- is reloaded
 * at every wave, so the two _base_*_spawned flags restart false) then queues the
 * entities. This core keeps that split: bt_register_summon records the instance
 * (+ its curse-transformed fields) and bt_spawn_summon_row instantiates one
 * entity from an effect row, exactly as spawn_entity does for the scene. */

/* Effect classes whose `apply` targets Keys.stat_pets_hash rather than
 * Keys.structures_hash (PetEffect and every subclass). */
BT_HD static int bt_eff_is_pet_class(int opcode) {
    switch (opcode) {
    case BT_ITEMEFF_HUNGRY_HUNGRY_DINOSAUR:
    case BT_ITEMEFF_MOSQUITOR:
    case BT_ITEMEFF_PET:
    case BT_ITEMEFF_LOOTWORM:
    case BT_ITEMEFF_DOC_MOTH:
    case BT_ITEMEFF_SCAPEGOAT:
    case BT_ITEMEFF_BONK_DOG:
    case BT_ITEMEFF_CATLING_GUN:
    case BT_ITEMEFF_RATZILLA:
    case BT_ITEMEFF_BOT_O_MINE:
    case BT_ITEMEFF_BLAZEMANDER:
        return 1;
    default:
        return 0;
    }
}

/* Register one owned structure/pet effect instance for item `it`. `mod` is the
 * per-effect curse modifier dlc_1_data.curse_item drew for this effect (0 = not
 * cursed). The spawnable scene must exist: PetEffect.apply() ignores an effect
 * whose scene is null (jellyshield_effect_1 is a pure stat item), and a
 * StructureEffect always ships a scene. */
BT_HD static void bt_register_summon_row(BT_DEVICE BtState* s, unsigned short row, float mod) {
    int cursed = (mod != 0.0f);
    /* one-shot loop so the row body's early `continue`s behave as before */
    for (int bt_once = 0; bt_once < 1; bt_once++) {
        BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[row];
        int op = (int)E->opcode;
        int is_pet;
        if (op == BT_ITEMEFF_DART_TRAP || op == BT_ITEMEFF_STRUCTURE || op == BT_ITEMEFF_TURRET || op == BT_ITEMEFF_BUILDER_TURRET)
            is_pet = 0;
        else if (bt_eff_is_pet_class(op))
            is_pet = 1;
        else
            continue;
        if (E->scene == BT_ISTR_NONE) continue;   /* PetEffect.apply: scene == null */
        if (s->n_summon_fx >= BT_MAX_SUMMON_FX) { s->summon_overflow = 1; continue; }
        int fi = s->n_summon_fx++;
        s->summon_fx[fi].row = row;
        s->summon_fx[fi].opcode = (unsigned char)op;
        s->summon_fx[fi].is_pet = (unsigned char)is_pet;
        s->summon_fx[fi].is_turret =
            (unsigned char)(op == BT_ITEMEFF_TURRET || op == BT_ITEMEFF_BUILDER_TURRET);
        s->summon_fx[fi].cursed = (unsigned char)cursed;
        s->summon_fx[fi].copies = (unsigned char)(E->value > 0 ? (E->value > 255 ? 255 : E->value) : 0);
        s->summon_fx[fi].spawn_cd = 0;
        s->summon_fx[fi].mod = 0.0f;
        s->summon_fx[fi].boost_zone_scale = E->boost_zone_scale;
        s->summon_fx[fi].double_chance = E->double_chance;
        s->summon_fx[fi].revive_duration = E->revive_duration;
        s->summon_fx[fi].health_boost = E->health_boost;
        s->summon_fx[fi].fruits_eaten = 0;
        s->summon_fx[fi].wuid = BT_WEAPON_UID_NONE;
        s->summon_fx[fi].meca = 0;
        if (!is_pet) {
            /* dlc_1_data.gd:71-97 StructureEffect branch order. A wandering_bot
             * only gains the extra stat_speed (applied by the caller) and a
             * positive spawn_cooldown is cursed in place, so neither carries
             * `mod`; every remaining case (weapon stats, the nested
             * BurningEffect's scaling, the structure's own cooldown) hands the
             * modifier to bt_spawn_summon_row, which picks the branch from the
             * row's own scaling/burning fields exactly as the source does. */
            if (E->key == BT_ISTR_WANDERING_BOT) {
                s->summon_fx[fi].mod = 0.0f;
            } else if (E->spawn_cooldown > 0) {
                s->summon_fx[fi].spawn_cd = bt_apply_atk_spd_mod_cd(E->spawn_cooldown, cursed ? mod : 0.0f);
                s->summon_fx[fi].mod = 0.0f;
            } else {
                s->summon_fx[fi].mod = cursed ? mod : 0.0f;
            }
        } else {
            /* dlc_1_data.gd:99-134 PetEffect branch. */
            if (op == BT_ITEMEFF_DOC_MOTH) {
                s->summon_fx[fi].boost_zone_scale = E->boost_zone_scale * (1.0f + (cursed ? mod : 0.0f));
            } else if (op == BT_ITEMEFF_LOOTWORM) {
                s->summon_fx[fi].double_chance = E->double_chance * (1.0f + (cursed ? mod : 0.0f));
            } else if (op == BT_ITEMEFF_SCAPEGOAT) {
                s->summon_fx[fi].revive_duration = E->revive_duration / (1.0f + (cursed ? mod : 0.0f));
                s->summon_fx[fi].health_boost = E->health_boost + (cursed ? mod : 0.0f);
            } else if (op == BT_ITEMEFF_BOT_O_MINE) {
                /* weapon_stats damage boosted + the nested landmine effect's
                 * spawn_cooldown cursed (the pet's own landmine cadence). */
                s->summon_fx[fi].mod = cursed ? mod : 0.0f;
                if (E->child != BT_ITEM_EFF_NONE) {
                    BT_CONST_PTR(BtItemEff) C = &BT_ITEM_EFF_ROWS[E->child];
                    if (C->spawn_cooldown > 0)
                        s->summon_fx[fi].spawn_cd =
                            bt_apply_atk_spd_mod_cd(C->spawn_cooldown, cursed ? mod : 0.0f);
                }
            } else {
                if (op == BT_ITEMEFF_BONK_DOG || op == BT_ITEMEFF_CATLING_GUN ||
                    op == BT_ITEMEFF_RATZILLA || op == BT_ITEMEFF_BLAZEMANDER ||
                    op == BT_ITEMEFF_MOSQUITOR || op == BT_ITEMEFF_HUNGRY_HUNGRY_DINOSAUR)
                    s->summon_fx[fi].mod = cursed ? mod : 0.0f;
            }
        }
    }

/* Fold an owned copy's summon-class effect rows into summon_fx[]: one per
 * ITEM copy (`RunData.add_item` -> apply_item_effects) and -- the same
 * aggregation in the source, which has no item/weapon distinction for the
 * player's effect bucket -- one per WEAPON copy carrying the row
 * (`run_data.gd:905-915 add_weapon` -> apply_item_effects ->
 * update_item_related_effects folds WeaponData.effects into the player's
 * effects too).  Shipped producer of the weapon half: weapon_pruner_1/2/3/4,
 * whose `effects = [ items/all/garden/garden_effect_1.tres ]` (a TurretEffect
 * spawning entities/structures/turret/garden/garden.tscn) is the garden that
 * the StructureTimer then spawns ~1 s into every wave -- v5_demon_s1's frame
 * 1914 module draws (entity_spawner.gd:537/544) come from exactly that, and the
 * core owned no garden because only items were scanned. */
}

BT_HD static void bt_register_summon(BT_DEVICE BtState* s, unsigned short it, float mod) {
    BT_CONST_PTR(BtItem) item = &BT_ITEMS[it];
    for (int e = 0; e < (int)item->eff_count; e++)
        bt_register_summon_row(s, (unsigned short)BT_ITEM_EFF_INDEX[item->eff_first + e], mod);
}

/* The weapon half of the same aggregation, one call per owned copy.  The rows
 * carry the copy's uid so its removal withdraws them, and its meca_power
 * (dlc_2_data.gd:253-273 apply_meca_power boosts the copy's StructureEffects;
 * the spawn_cooldown branch of _boost_evolved_structure_effect is applied here,
 * the stats branches at instantiation). */
BT_HD static void bt_weapon_register_summons(BT_DEVICE BtState* s, unsigned short wid, float mod,
                                             unsigned int uid, int meca) {
    if (wid >= BT_NWEAPONS) return;
    int first = s->n_summon_fx;
    for (int e = 0; e < (int)BT_WEAPONS[wid].fx_count; e++) {
        int row = bt_weapon_effect_row(wid, (unsigned short)e);
        if (row == BT_WEAPON_NONE || row >= BT_NITEM_EFF_ROWS) continue;
        bt_register_summon_row(s, (unsigned short)row, mod);
    }
    for (int k = first; k < s->n_summon_fx; k++) {
        s->summon_fx[k].wuid = uid;
        s->summon_fx[k].meca = meca;
        BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[s->summon_fx[k].row];
        if (meca > 0 && !s->summon_fx[k].is_pet && E->spawn_cooldown > 0 &&
            E->stats != BT_ITEM_EFF_NONE && E->stats < BT_NITEM_WSTATS)
            s->summon_fx[k].spawn_cd = bt_apply_atk_spd_mod_cd(
                E->spawn_cooldown, bt_meca_power_mod(meca));
    }
}

/* after_weapon_removed -> unapply_item_effects: the removed copy's rows leave
 * the effect bucket.  Queued births/pets keep pointing at the instance they were
 * made from, so their summon_fx[] indices follow the compaction. */
BT_HD static void bt_weapon_unregister_summons(BT_DEVICE BtState* s, unsigned int uid) {
    int w = 0;
    for (int i = 0; i < s->n_summon_fx; i++) {
        if (s->summon_fx[i].wuid == uid) {
            for (int b = 0; b < s->n_births; b++)
                if ((s->births[b].bclass == 1 || s->births[b].bclass == 2) && s->births[b].kind != 0xFFFFu) {
                    if ((int)s->births[b].kind == i) s->births[b].kind = 0xFFFFu;
                }
            for (int p = 0; p < s->pet_n; p++) if ((int)s->pet_fx[p] == i) s->pet_fx[p] = 0xFFFFu;
            continue;
        }
        if (w != i) {
            s->summon_fx[w] = s->summon_fx[i];
            for (int b = 0; b < s->n_births; b++)
                if ((s->births[b].bclass == 1 || s->births[b].bclass == 2) && (int)s->births[b].kind == i)
                    s->births[b].kind = (unsigned short)w;
            for (int p = 0; p < s->pet_n; p++) if ((int)s->pet_fx[p] == i) s->pet_fx[p] = (unsigned short)w;
            for (int q = 0; q < s->n_pend_struct; q++)
                if ((int)s->pend_struct[q].kind == i) s->pend_struct[q].kind = (unsigned short)w;
            for (int q = 0; q < s->n_pend_pet; q++)
                if ((int)s->pend_pet[q].kind == i) s->pend_pet[q].kind = (unsigned short)w;
        }
        w++;
    }
    s->n_summon_fx = w;
}

/* Child effect row of `E`'s effects[]/sub_effects[] array (sub_first is a slot in
 * BT_ITEM_EFF_INDEX). dlc_1_data.gd:92 tests `effect.effects[0] is BurningEffect`
 * for a cursed structure, so the source's effects[0] is read through this. */
BT_HD static BT_CONST_PTR(BtItemEff) bt_eff_sub(BT_CONST_PTR(BtItemEff) E, int i) {
    if (E->sub_count == BT_ITEM_EFF_NONE || i < 0 || i >= (int)E->sub_count) return 0;
    int idx = (int)E->sub_first + i;
    if (idx < 0 || idx >= BT_NITEM_EFF_INDEX) return 0;
    return &BT_ITEM_EFF_ROWS[BT_ITEM_EFF_INDEX[idx]];
}

/* Stats that have no core stat id live in scalar_effect under the effect key the
 * generator emits for them (see bt_apply_item's unmapped-key branch), so these
 * reads never hardcode an index and need no new state:
 *   structure_percent_damage  weapon_service.gd:241-243 (structures only)
 *   structure_range           weapon_service.gd:51,85 (structure range add)
 *   explosion_damage          weapon_service.gd:245-247,284-286 (+ bt_explode)
 *   structures_can_crit       weapon_service.gd:252 (get_player_effect_bool)
 * Every one of them is keyed by shipped items (dynamite/explosive_shells/honey,
 * pile_of_books) and stays 0 with none owned. */
BT_HD static float bt_structure_percent_damage(BT_DEVICE BtState* s) {
    return s->scalar_effect[BT_ISTR_STRUCTURE_PERCENT_DAMAGE];
}
BT_HD static float bt_structure_range(BT_DEVICE BtState* s) {
    return s->scalar_effect[BT_ISTR_STRUCTURE_RANGE];
}
BT_HD static float bt_explosion_damage(BT_DEVICE BtState* s) {
    float gain = s->gain_explosion_damage > 0.0f ? s->gain_explosion_damage : 1.0f;
    return s->scalar_effect[BT_ISTR_EXPLOSION_DAMAGE] * gain;
}
BT_HD static int bt_structures_can_crit(BT_DEVICE BtState* s) {
    return s->scalar_effect[BT_ISTR_STRUCTURES_CAN_CRIT] > 0.0f;
}

#include "brotato_summon_stats.h"

/* init_base_stats builds new_stats from args.effects (weapon_service.gd:190-196):
 * an ExplodingEffect in that array sets is_exploding, and ItemExplodingEffect /
 * ItemExplodingWhenBelowHPEffect subclass it, so any of the three opcodes counts.
 * The rows that carry one are the rocket turret (:342), the landmines' and
 * BotOMine's nested exploding effects, and the Bull's own explode_on_hit stats
 * (player.gd:795 passes [ExplodingEffect.new()]). */
BT_HD static int bt_eff_is_exploding(BT_CONST_PTR(BtItemEff) E) {
    int n = (E->sub_count == BT_ITEM_EFF_NONE) ? 0 : (int)E->sub_count;
    for (int i = 0; i < n; i++) {
        BT_CONST_PTR(BtItemEff) C = bt_eff_sub(E, i);
        if (C == 0) break;
        if (C->opcode == BT_ITEMEFF_EXPLODING ||
            C->opcode == BT_ITEMEFF_ITEM_EXPLODING ||
            C->opcode == BT_ITEMEFF_ITEM_EXPLODING_WHEN_BELOW_HP) return 1;
    }
    return 0;
}

/* init_base_stats percent-damage bonus (weapon_service.gd:237-249):
 *   structure (StructureEffect is_pet false, TurretEffect, BuilderTurretEffect):
 *       1 + structure_percent_damage/100 in PLACE OF stat_percent_damage
 *   structure-pet (init_structure_pet_stats: StructureEffect.is_pet,
 *       BotOMineEffect and its landmine):
 *       1 + (stat_percent_damage + structure_percent_damage)/100
 *   every other pet and the ProjectileEffect: 1 + stat_percent_damage/100 */
BT_HD static float bt_summon_percent_bonus(BT_DEVICE BtState* s, int is_struct, int is_struct_pet) {
    if (is_struct && !is_struct_pet) return 1.0f + bt_structure_percent_damage(s) * 0.01f;
    float sp = is_struct ? bt_structure_percent_damage(s) : 0.0f;
    /* Utils.get_stat(stat_percent_damage): the layered raw+temp+link+gain read */
    return 1.0f + (bt_core_stat_read(s, 5) + sp) * 0.01f;
}

/* dlc_1_data.gd:71-97 StructureEffect curse branch, in source order:
 *   0 effect.key == wandering_bot   (+stat_speed only; no weapon/burning change)
 *   1 effect.spawn_cooldown > 0     (spawn cadence; applied by the caller)
 *   2 not effect.stats.scaling_stats.empty()  (_boost_weapon_stats_damage)
 *   3 effect.effects[0] is BurningEffect       (boost that burning's scaling)
 *   4 else                                     (the structure's own cooldown)
 * The row alone decides, so registration and instantiation share one rule. */
BT_HD static int bt_struct_curse_branch(BT_CONST_PTR(BtItemEff) E, BT_CONST_PTR(BtItemWeaponStats) W) {
    if (E->key == BT_ISTR_WANDERING_BOT) return 0;
    if (E->spawn_cooldown > 0) return 1;
    if (W != 0 && W->scaling_count > 0) return 2;
    BT_CONST_PTR(BtItemEff) C = bt_eff_sub(E, 0);
    if (C != 0 && C->opcode == BT_ITEMEFF_BURNING) return 3;
    return 4;
}

/* The BurningData a summoned entity's shots carry (weapon_service.gd:296-333
 * init_burning_data). The base is the row's own `burning` (BlazemanderEffect) or
 * the row's nested BurningEffect (turret_flame); the player's global burn bucket
 * contributes its RAW damage (global_burning.damage, :320), the entity's own
 * scaling stats scale the sum (their ratios are * (1+mod) under curse,
 * dlc_1_data.gd:90-93) and the init-time percent bonus is applied
 * (apply_structure_damage_bonus :330 for a structure, apply_damage_bonus :332
 * otherwise). Returns 0 when the entity carries no burning; chance and duration
 * come straight from the BT_ITEM_BURNING row. */
BT_HD static int bt_summon_burning(BT_DEVICE BtState* s, BT_CONST_PTR(BtItemEff) E,
                                   int is_struct, int is_struct_pet, float mod,
                                   BT_THREAD float* chance, BT_THREAD float* dmg,
                                   BT_THREAD float* dur) {
    int bi = BT_ITEM_EFF_NONE;
    if (E->burning != BT_ITEM_EFF_NONE) {
        bi = (int)E->burning;
    } else {
        BT_CONST_PTR(BtItemEff) C = bt_eff_sub(E, 0);
        if (C != 0 && C->opcode == BT_ITEMEFF_BURNING) bi = (int)C->burning;
    }
    if (bi == BT_ITEM_EFF_NONE || bi >= BT_NITEM_BURNING) return 0;
    BT_CONST_PTR(BtItemBurning) B = &BT_ITEM_BURNING[bi];
    /* global_burning.damage: the merge-additive raw damage of every owned burn
     * row, kept under the bucket's own emitted key (BT_ISTR_BURN_CHANCE). */
    float raw = (float)B->damage;
    if ((int)BT_ISTR_BURN_CHANCE < BT_NITEM_STRS) raw += s->scalar_effect[BT_ISTR_BURN_CHANCE];
    float v = (float)bt_scaling_damage(s, (int)raw, B->scaling_first, B->scaling_count, mod,
                                       E->opcode == BT_ITEMEFF_BLAZEMANDER);
    v = bt_roundf(v * bt_summon_percent_bonus(s, is_struct, is_struct_pet));
    if (v < 1.0f) v = 1.0f;
    *chance = B->chance;
    *dmg = v;
    *dur = (float)B->duration;
    return 1;
}

/* Instantiate ONE structure/pet entity from effect row `row`, at the already
 * resolved spawn position. Mirrors WeaponService.init_structure_stats /
 * init_structure_pet_stats / init_melee|ranged_pet_stats + BT_ITEM_SCENES
 * geometry: the real WeaponStats (damage/cooldown/range/speed/count/spread),
 * the item scene's body radius and the projectile scene's hit radius.
 * `mod` is the instance's curse modifier; weapon_service.gd:221-226 zeroes the
 * attack-speed term for structures and pets, so apply_attack_speed_mod_to_cooldown
 * only enforces MIN_COOLDOWN. `is_struct` selects the structures_hash slot
 * (MAX_STRUCTURES accounting) vs the pets slot.
 * The source's own class choice and the dlc_1_data.gd:71-97 curse branch are
 * both derived from the row here: init_structure_stats / _structure_pet_stats for
 * a structures_hash effect (StructureEffect.is_pet) and for the BotOMine
 * effect + landmine, init_melee|ranged_pet_stats for the PetEffect subclasses
 * and init_ranged_stats for the ProjectileEffect; the branch is
 * bt_struct_curse_branch(row). */
#if defined(__METAL_VERSION__)
__attribute__((noinline))
#endif
BT_HD static int bt_spawn_summon_row(BT_DEVICE BtState* s, unsigned short row, float x, float y,
                                     int is_struct, float mod, float double_chance,
                                     float lm_cd, int meca) {
    BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[row];
    /* doc_moth/lootworm/scapegoat ship no WeaponStats row (their item effect
     * carries no `stats`): they are still real pets in the source, they just do
     * not shoot enemies, so they are created inert (no damage, no cooldown) and
     * only their own field-driven behaviour applies. */
    int has_w = (E->stats != BT_ITEM_EFF_NONE && E->stats < BT_NITEM_WSTATS);
    int op = (int)E->opcode;
    int pet_class = bt_eff_is_pet_class(op);
    /* structures_hash effect classes (StructureEffect/TurretEffect/
     * BuilderTurretEffect): the dlc_1_data.gd:71-97 StructureEffect curse branch
     * applies to these and only these. */
    int struct_hash = (!pet_class && (op == BT_ITEMEFF_DART_TRAP || op == BT_ITEMEFF_STRUCTURE ||
                                      op == BT_ITEMEFF_TURRET ||
                                      op == BT_ITEMEFF_BUILDER_TURRET));
    /* is_structure for the source's init choice: every structures_hash effect
     * plus the BotOMineEffect (a PetEffect with is_structure, bot_o_mine_effect
     * .gd:12), and is_pet = StructureEffect.is_pet or the BotOMine effect. */
    int struct_like = struct_hash || op == BT_ITEMEFF_BOT_O_MINE;
    int struct_pet = struct_like && (pet_class || E->is_pet);
    BT_CONST_PTR(BtItemWeaponStats) W = bt_summon_base(s, E);
    int branch = bt_struct_curse_branch(E, W);
    /* dlc_2_data.gd:1189-1226 _boost_evolved_structure_effect, StructureEffect
     * rows with stats only: 1 spawn_cooldown > 0 (the cadence was boosted at
     * registration) and 2 scaling stats both boost the WeaponStats, 3 no nested
     * effects shortens the stats cooldown, 4 a nested BurningEffect grows its
     * scaling; 0 leaves the row as it is. */
    int mb = 0;
    float mm = 0.0f;
    if (meca > 0 && struct_hash && has_w) {
        BT_CONST_PTR(BtItemEff) C0 = bt_eff_sub(E, 0);
        if (E->spawn_cooldown > 0) mb = 1;
        else if (W->scaling_count > 0) mb = 2;
        else if (C0 == 0) mb = 3;
        else if (C0->opcode == BT_ITEMEFF_BURNING) mb = 4;
        mm = bt_meca_power_mod(meca);
    }
    /* entity_spawner.gd:346-359: this scene's own pooled node (respawn path) or
     * a fresh scene.instance() (the class-member initializers and `_ready`). */
    int fresh = 1;
    int p = bt_struct_pool_acquire(s, E->scene, &fresh);
    if (p < 0) { s->summon_overflow = 1; return -1; }
    s->pet_alive[p] = 1;
    s->pet_isstruct[p] = (unsigned char)(is_struct ? 1 : 0);
    s->pet_lm_pressed[p] = 0;   /* landmine trigger: a fresh mine has met no body */
    if (op == BT_ITEMEFF_DART_TRAP)
        for (int w = 0; w < (BT_MAX + 31) / 32; w++) s->dart_inside[p][w] = 0;
    s->pet_perm[p] = 0;
    s->pet_opcode[p] = (unsigned char)op;
    s->pet_row[p] = row;
    /* wandering_bot.gd:4-8 class-member initializers (`distance = rand_range
     * (100,200)`, `rotation_speed = rand_range(2,2.5)`, `_angle = rand_range
     * (0, 2*PI)`) run at scene.instance(), BEFORE entity.init(...) -- so these
     * three global draws precede every init draw, and a REUSED node (the pool's
     * respawn() branch) does NOT draw them at all: it still carries the values
     * its class-member initializers picked when it was first instantiated. */
    if (E->key == BT_ISTR_WANDERING_BOT && fresh) {
        s->pet_wb_dist[p] = bt_rand_range(s, 100.0f, 200.0f);
        s->pet_wb_rots[p] = bt_rand_range(s, 2.0f, 2.5f);
        s->pet_wb_angle[p] = bt_rand_range(s, 0.0f, 6.2831853f);
    }
    if (!has_w) {
        s->pet_dmg[p] = 0.0f;
        s->pet_range[p] = 0.0f;
        s->pet_cd[p] = 1.0e9f;
        s->pet_timer[p] = 1.0e9f;
        s->pet_pspeed[p] = 0.0f;
        s->pet_spread[p] = 0.0f;
        s->pet_nproj[p] = 0;
        s->pet_sap[p] = E->spawn_around_player;
        s->pet_sic[p] = E->spawn_in_center;
        s->pet_x[p] = x; s->pet_y[p] = y;
        s->pet_hx[p] = x; s->pet_hy[p] = y;
        /* Body geometry from the owning ITEM's scene (BT_ITEM_SCENES), or the
         * row's own scene for a WEAPON-granted row (`BtItemEff.item ==
         * BT_ITEM_NONE`, e.g. the Pruner's garden TurretEffect): indexing
         * BT_ITEMS with the none sentinel read OOB and crashed the first time a
         * weapon-granted structure was spawned (v5 s1 tick 1974). */
        unsigned short geom = (E->item < BT_NITEMS) ? (unsigned short)BT_ITEMS[E->item].scene_geom
                                                    : (unsigned short)E->scene;
        s->pet_body_r[p] = (geom < BT_NITEM_SCENES) ? BT_ITEM_SCENES[geom].body_radius : 0.0f;
        s->pet_proj_r[p] = BT_PROJ_R_DEFAULT;
        s->pet_double[p] = double_chance;
        s->pet_lm_cd[p] = lm_cd;
        s->pet_lm_timer[p] = lm_cd;
        /* an inert pet (no WeaponStats) can still carry burning_data; no shipped
         * row does, but the source's init_burning_data is unconditional */
        float bch0 = 0.0f, bdm0 = 0.0f, bdu0 = 0.0f;
        bt_summon_burning(s, E, struct_like, struct_pet, mod + (mb == 4 ? mm : 0.0f), &bch0, &bdm0, &bdu0);
        s->pet_burn_chance[p] = bch0;
        s->pet_burn_dmg[p] = bdm0;
        s->pet_burn_dur[p] = bdu0;
        s->pet_crit_chance[p] = 0.0f;
        s->pet_crit_dmg[p] = 0.0f;
        /* Pet.init/Unit.init run at instantiation (unit.gd:63-76, pet.gd:32-40):
         * the pet's movement-behaviour/health/patrol fields must exist before its
         * first _physics_process, exactly as for the shooting path below. */
        {
            int pai = bt_pet_ai_index_row(op, row);
            if (pai >= 0) { s->pet_fx[p] = bt_pet_pick_fx(s, p); bt_pet_slot_init(s, p, &BT_PET_AI[pai]); }
        }
        return p;
    }
    /* dlc_1_data.gd:71-97: only branch 2 hands the modifier to
     * _boost_weapon_stats_damage; branch 3 grows the nested BurningEffect's
     * scaling ratios and branch 4 shortens the structure's own cooldown. Pets
     * keep the PetEffect branch behaviour and the Blazemander only ever gets its
     * RANGED stats touched (:175-178). */
    float wmod = mod;
    if (mod != 0.0f) {
        if (struct_hash) {
            if (branch != 2) wmod = 0.0f;
        } else if (op == BT_ITEMEFF_BLAZEMANDER) {
            wmod = 0.0f;
        }
    }
    int base_dmg = (int)W->damage;
    int cd_ticks = (int)W->cooldown;
    float base_range = (float)W->max_range;
    float crit_dmg = W->crit_damage;
    if (mb == 1 || mb == 2) {
        /* _boost_evolved_weapon_stats: damage and scaling * (1 + 0.03 p), crit
         * damage * (1 + 0.02 p) stepped to 0.1 */
        base_dmg = bt_meca_boost_damage(base_dmg, meca);
        wmod = mm;
        crit_dmg = bt_meca_boost_crit(W->crit_damage, meca);
    }
    if (mb == 3) cd_ticks = bt_apply_atk_spd_mod_cd(cd_ticks, mm);
    if (mod != 0.0f) {
        if (wmod != 0.0f) base_dmg = bt_curse_stat((float)base_dmg, wmod);  /* ceil(dmg*(1+mod)) */
        if (op == BT_ITEMEFF_BLAZEMANDER) {                   /* dlc_1_data.gd:175-178 */
            cd_ticks = cd_ticks / 2;
            base_range = base_range / (1.0f + mod);
        }
    }
    if (mod != 0.0f && struct_hash && branch == 4) {
        /* dlc_1_data.gd:94-96: cooldown = apply_attack_speed_mod_to_cooldown(
         * cooldown / TICKS_PER_SECOND, mod) * TICKS_PER_SECOND -- the whole-second
         * conversion happens BEFORE the modulo, then back to ticks. */
        cd_ticks = bt_apply_atk_spd_mod_cd(cd_ticks / 60, mod) * 60;
    }
    BtSummonWeapon resolved;
    bt_summon_weapon(s, W, op, struct_like, pet_class || struct_pet, bt_eff_is_exploding(E),
                     base_dmg, cd_ticks, base_range, wmod, &resolved);
    cd_ticks = resolved.cooldown;
    s->pet_dmg[p] = E->is_burning ? 1.0f : (float)resolved.damage; // flame_turret.gd:11-13
    s->pet_range[p] = (float)resolved.range;
    s->pet_pspeed[p] = (float)resolved.speed;
    s->pet_spread[p] = resolved.spread;
    s->pet_nproj[p] = (unsigned char)bt_minf(255, bt_maxf(0, (float)resolved.projectiles));
    s->pet_cd[p] = (float)cd_ticks / 60.0f;
    /* the burning this entity's shots carry (weapon_service.gd:296-333) */
    {
        float bch = 0.0f, bdm = 0.0f, bdu = 0.0f;
        bt_summon_burning(s, E, struct_like, struct_pet, mod + (mb == 4 ? mm : 0.0f), &bch, &bdm, &bdu);
        s->pet_burn_chance[p] = bch;
        s->pet_burn_dmg[p] = bdm;
        s->pet_burn_dur[p] = bdu;
    }
    /* weapon_service.gd:251-253: the player's stat_crit_chance is added unless the
     * entity is a structure and structures_can_crit is not owned; the weapon's own
     * crit_chance/crit_damage always apply. unit.gd:285-300 rolls it per hit and
     * multiplies the value BEFORE armor. */
    float crit = W->crit_chance;
    if (!struct_like || bt_structures_can_crit(s)) {
        crit += bt_core_stat_capped(s, 9) * 0.01f;
        crit_dmg += s->scalar_effect[BT_ISTR_BONUS_CRIT_DAMAGE] * 0.01f;
    }
    s->pet_crit_chance[p] = crit;
    s->pet_crit_dmg[p] = crit_dmg;
    /* Turret.gd: `var _cooldown: float = 0.0` -- a FRESH turret starts ready and
     * starts shooting when a target is in range.  `_cooldown` is a class-member
     * initializer, so a REUSED node keeps whatever its previous life left there
     * (turret.gd:39 decrements it every frame it lives, so it is still <= 0 and
     * still ready -- the carry matters only for the value itself).  A non-turret
     * entity keeps a full first cooldown from the stats it just re-initialised
     * (Blazemander.gd:30 `_current_cooldown = _current_weapon_stats.cooldown`,
     * bot_o_mine.gd:37, catling_gun.gd:42-43, ratzilla.gd:23) on BOTH branches. */
    if (fresh || (op != BT_ITEMEFF_TURRET && op != BT_ITEMEFF_BUILDER_TURRET)) {
        s->pet_timer[p] = (op == BT_ITEMEFF_TURRET || op == BT_ITEMEFF_BUILDER_TURRET) ? 0.0f : s->pet_cd[p];
        if (op == BT_ITEMEFF_TURRET && E->is_spawning)
            s->pet_timer[p] = (1.0f + 12.0f / E->shooting_animation_speed) / 60.0f;
    }
    /* An is_spawning turret's fruit/cooldown phase mark (brotato_structures.h);
     * 0 = the shot is pending.  A garden's row carries no landmine stats, so this
     * is its spawn value anyway -- set explicitly so the phase never depends on an
     * unrelated row field. */
    if (op == BT_ITEMEFF_TURRET && E->is_spawning) s->pet_lm_timer[p] = 0.0f;
    if (op == BT_ITEMEFF_MOSQUITOR)
        s->pet_timer[p] = bt_rand_range(s, (float)(cd_ticks / 4), (float)cd_ticks) / 60.0f;
    /* entity_spawner.gd:546-549: structures/pets are spawned at a random point
     * around the player (spawn_around_player) or the map centre (spawn_in_center),
     * else a random edge point; the position was resolved by the caller. */
    s->pet_sap[p] = E->spawn_around_player;
    s->pet_sic[p] = E->spawn_in_center;
    s->pet_x[p] = x; s->pet_y[p] = y;
    s->pet_hx[p] = x; s->pet_hy[p] = y;
    /* geometry from BT_ITEM_SCENES (body) + the wstats projectile scene */
    {
        unsigned short geom = (E->item < BT_NITEMS) ? (unsigned short)BT_ITEMS[E->item].scene_geom
                                                    : (unsigned short)E->scene;
        s->pet_body_r[p] = (geom < BT_NITEM_SCENES) ? BT_ITEM_SCENES[geom].body_radius : 0.0f;
    }
    s->pet_proj_r[p] = BT_PROJ_R_DEFAULT;
    for (int q = 0; q < BT_NITEM_SCENES; q++)
        if (BT_ITEM_SCENES[q].scene == W->projectile_scene && BT_ITEM_SCENES[q].hit_radius > 0.0f) {
            s->pet_proj_r[p] = BT_ITEM_SCENES[q].hit_radius;
            break;
        }
    /* LootwormEffect.double_chance in force + BotOMineEffect's landmine cadence
     * (initialised to the curse-transformed landmine spawn_cooldown, then
     * restarted to it on every landmine -- bot_o_mine.gd:53-54,107-113). */
    s->pet_double[p] = double_chance;
    s->pet_lm_cd[p] = lm_cd;
    s->pet_lm_timer[p] = lm_cd;
    if (op == BT_ITEMEFF_TURRET) s->pet_tx[p] = 0.0f;
    /* Pet.init/Unit.init at instantiation (see the inert path above): resolve the
     * owned instance's curse-transformed fields BEFORE deriving health/patrol. */
    {
        int pai = bt_pet_ai_index_row(op, row);
        if (pai >= 0) { s->pet_fx[p] = bt_pet_pick_fx(s, p); bt_pet_slot_init(s, p, &BT_PET_AI[pai]); }
    }
    return p;
}

/* entity_spawner.gd:292-303: before a structure birth is created, random live
 * structures are removed while structures.size() > MAX_STRUCTURES.  The source
 * picks with Utils.get_rand_element, out of structures_to_remove_in_priority
 * whenever that array is non-empty (entity_spawner.gd:301-308) -- only
 * landmine.tscn sets StructureEffect.to_be_removed_in_priority -- else out of
 * `structures`.  A Landmine then dies at once while any other structure
 * deferred_dies; BOTH leave the `structures` array before the birth is created
 * (the deferred one emits `died` immediately, structure.gd:72-76), so it no
 * longer counts here, but its node stays alive 3.0 s and reaches the pool
 * 4.0 s after the eviction (bt_struct_pool_release's `deferred`). */
BT_HD static void bt_enforce_structure_cap(BT_DEVICE BtState* s) {
    int n = 0;
    for (int i = 0; i < s->pet_n; i++)
        if (s->pet_alive[i] && s->pet_isstruct[i] && !s->pet_pool_pending[i]) n++;
    while (n > BT_MAX_STRUCTS) {
        int prio = 0;
        for (int i = 0; i < s->pet_n; i++)
            if (s->pet_alive[i] && s->pet_isstruct[i] && !s->pet_pool_pending[i] &&
                bt_struct_pool_is_landmine(s, i)) prio++;
        int pick = (int)bt_rng_bounded(&s->rng, (unsigned int)(prio > 0 ? prio : n));
        int seen = 0, slot = -1;
        for (int i = 0; i < s->pet_n; i++) {
            if (!s->pet_alive[i] || !s->pet_isstruct[i] || s->pet_pool_pending[i]) continue;
            if (prio > 0 && !bt_struct_pool_is_landmine(s, i)) continue;
            if (seen++ == pick) { slot = i; break; }
        }
        if (slot < 0) break;
        int mine = bt_struct_pool_is_landmine(s, slot);
        bt_struct_pool_release(s, slot, mine ? 0 : 1);
        n--;
    }
}

/* entity_service.gd:115-119,130-138 excludes gardens and wandering bots. */
enum { BT_TURRET_RANK_COUNT = 8 };
BT_HD static int bt_turret_rank(BT_DEVICE BtState* s, int i) {
    if (!s->summon_fx[i].is_turret) return -1;
    switch (BT_ITEM_EFF_ROWS[s->summon_fx[i].row].text_key) {
    case BT_ISTR_EFFECT_BUILDER_TURRET_ALT: return 0;
    case BT_ISTR_EFFECT_TURRET_ROCKET:      return 1;
    case BT_ISTR_EFFECT_TURRET_LASER:       return 2;
    case BT_ISTR_EFFECT_TYLER:              return 3;
    case BT_ISTR_EFFECT_TURRET_FLAME:       return 4;
    case BT_ISTR_EFFECT_TURRET:             return 5;
    case BT_ISTR_EFFECT_TURRET_HEALING:     return 6;
    case BT_ISTR_EFFECT_TURRET_DAMAGE_TAKEN: return 7;
    default:                                return -1;
    }
}

/* entity_spawner.gd:113,606-620 truncates effects before their copies spawn.
 * No live slots reference summon_fx after the wave reset. */
BT_HD static void bt_restrict_turret_count(BT_DEVICE BtState* s) {
    int limit = (int)s->scalar_effect[BT_ISTR_MAX_TURRET_COUNT];
    if (limit <= 0 || limit >= s->n_summon_fx) return;
    int counts[BT_TURRET_RANK_COUNT] = {0};
    for (int i = 0; i < s->n_summon_fx; i++) {
        int rank = bt_turret_rank(s, i);
        if (rank >= 0) counts[rank]++;
    }
    for (int rank = 0; rank < BT_TURRET_RANK_COUNT; rank++) {
        if (counts[rank] > limit) counts[rank] = limit;
        limit -= counts[rank];
    }
    int kept = 0;
    for (int i = 0; i < s->n_summon_fx; i++) {
        int rank = bt_turret_rank(s, i);
        if (rank >= 0 && counts[rank]-- <= 0) continue;
        if (kept != i) s->summon_fx[kept] = s->summon_fx[i];
        kept++;
    }
    if (kept == s->n_summon_fx) return;
    s->n_summon_fx = kept;
    bt_recompute_links(s);
}

BT_HD static int bt_struct_slot(BT_DEVICE BtState* s, int k) {
    int seen = 0;
    for (int rank = -1; rank < BT_TURRET_RANK_COUNT; rank++)
        for (int i = 0; i < s->n_summon_fx; i++) {
            if (s->summon_fx[i].is_pet || bt_turret_rank(s, i) != rank) continue;
            if (seen++ == k) return i;
        }
    return -1;
}

BT_HD static void bt_summon_pos(BT_DEVICE BtState* s, int fi, int is_pet,
                                float base_x, float base_y, float spawn_radius,
                                BT_THREAD float* ox, BT_THREAD float* oy) {
    BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[s->summon_fx[fi].row];
    if (is_pet || (s->scalar_effect[BT_ISTR_GROUP_STRUCTURES] > 0.0f && E->can_be_grouped))
        bt_pos_in_area(s, base_x, base_y, spawn_radius, 0.0f, 0, ox, oy);
    else
        bt_rand_pos(s, BT_EDGE_MAP_DIST * 2.5f, ox, oy);
    if (is_pet) return;
    /* entity_spawner.gd:643-648 draws the first position even for overrides. */
    if (E->spawn_around_player != -1)
        bt_pos_in_area(s, s->px, s->py, (float)E->spawn_around_player, 0.0f, 0, ox, oy);
    else if (E->spawn_in_center != -1)
        bt_pos_in_area(s, bt_generation_map_width(s) * 0.5f, bt_generation_map_height(s) * 0.5f, (float)E->spawn_in_center, 0.0f, 0, ox, oy);
}

/* global/entity_spawner.gd:526-567 _on_StructureTimer_timeout. main.tscn's
 * StructureTimer is an autostart Timer with the default wait_time 1 s, so it
 * fires once per whole second of wave time; cur_time is
 * (wave_timer.wait_time - wave_timer.time_left) as int == tick_in_wave / 60 for
 * the exact 60 Hz tick. A brand-new main.tscn (and EntitySpawner) is instantiated
 * for every wave, so _base_structures_spawned / _base_pets_spawned start false
 * each wave and are set at the END of the wave's first timeout: every owned
 * structure (Effect.value copies) is created on that first tick, structures with
 * a positive spawn_cooldown again whenever cur_time % spawn_cooldown == 0, and
 * every owned pet exactly once on the first tick. */
BT_HD static void bt_structure_timer(BT_DEVICE BtState* s) {
    /* IDLE-phase Timer phase.  main.tscn's StructureTimer is an autostart Timer
     * with wait_time 1.0 whose internal process runs in the IDLE phase, so its
     * first timeout lands EARLIER than a physics-phase count of tick_in_wave.
     * With the scene created during the GO frame (tick_in_wave == 0 there) the
     * faithful second boundary is, on the sim's step index, two frames before
     * the plain `tick_in_wave % 60 == 0` gate: measured on v5_demon_s1's
     * per-frame RNG counters, the +2 phase moves the garden's StructureTimer
     * spawn draws from core rows 1915 (game: 1913) onto the game's row and takes
     * the whole 1990-row counter diff from 8 mismatching rows to 2 (the two
     * leftovers are the garden's FRUIT spawns, still unmodelled).  The same +2
     * applies to cur_time, which indexes the structure's own spawn_cooldown. */

    int cur_time = (s->tick_in_wave + 2) / 60;
    int n_struct = 0;
    for (int i = 0; i < s->n_summon_fx; i++) if (!s->summon_fx[i].is_pet) n_struct++;
    float radius = 400.0f + (float)n_struct * 10.0f;
    if (radius > 600.0f) radius = 600.0f;
    int n_pet_fx = 0;
    for (int i = 0; i < s->n_summon_fx; i++)
        if (s->summon_fx[i].is_pet && s->summon_fx[i].copies > 0) { n_pet_fx = 1; break; }
    /* entity_spawner.gd:636 draws once per timer tick even if no spawn is due. */
    float sbx = 0.0f, sby = 0.0f;
    if (n_struct > 0) {
        bt_pos_in_area(s, bt_generation_map_width(s) * 0.5f, bt_generation_map_height(s) * 0.5f,
                       (float)((int)(bt_generation_map_width(s) / 3.0f)), 0.0f, 0, &sbx, &sby);
    }
    for (int k = 0; ; k++) {
        int fi = bt_struct_slot(s, k);
        if (fi < 0) break;
        if (s->summon_fx[fi].copies == 0) continue;
        int spawn_cd = bt_apply_structure_attack_speed(s, s->summon_fx[fi].spawn_cd);
        int repeat = (spawn_cd > 0 && cur_time % spawn_cd == 0);
        if (!repeat && s->base_struct_spawned) continue;
        for (int c = 0; c < (int)s->summon_fx[fi].copies; c++) {
            float x, y;
            bt_summon_pos(s, fi, 0, sbx, sby, radius, &x, &y);
            bt_queue_struct(s, fi, s->summon_fx[fi].row, x, y);
        }
    }
    /* entity_spawner.gd:558-560: the pet base_pos is drawn EVERY tick the player
     * owns any pet effect (not only on the first spawn tick); only the queueing
     * is gated on _base_pets_spawned. */
    if (n_pet_fx) {
        float pbx, pby;
        bt_pos_in_area(s, bt_generation_map_width(s) * 0.5f, bt_generation_map_height(s) * 0.5f,
                       (float)((int)(bt_generation_map_width(s) / 3.0f)), 0.0f, 0, &pbx, &pby);
        if (!s->base_pet_spawned) {
            for (int i = 0; i < s->n_summon_fx; i++) {
                if (!s->summon_fx[i].is_pet || s->summon_fx[i].copies == 0) continue;
                for (int c = 0; c < (int)s->summon_fx[i].copies; c++) {
                    float x, y;
                    bt_summon_pos(s, i, 1, pbx, pby, radius, &x, &y);
                    bt_queue_pet(s, i, s->summon_fx[i].row, x, y);
                }
            }
        }
    }
    s->base_struct_spawned = 1;
    s->base_pet_spawned = 1;
}

/* Drop every dead pet/structure slot, preserving the live ones' order. */
BT_HD static void bt_pet_compact(BT_DEVICE BtState* s) {
    int w = 0;
    for (int i = 0; i < s->pet_n; i++) {
        if (!s->pet_alive[i]) continue;
        if (w != i) {
            s->pet_alive[w] = 1;
            s->pet_x[w] = s->pet_x[i]; s->pet_y[w] = s->pet_y[i];
            s->pet_hx[w] = s->pet_hx[i]; s->pet_hy[w] = s->pet_hy[i];
            s->pet_dmg[w] = s->pet_dmg[i]; s->pet_range[w] = s->pet_range[i];
            s->pet_cd[w] = s->pet_cd[i]; s->pet_timer[w] = s->pet_timer[i];
            s->pet_pspeed[w] = s->pet_pspeed[i]; s->pet_spread[w] = s->pet_spread[i];
            s->pet_sap[w] = s->pet_sap[i]; s->pet_sic[w] = s->pet_sic[i];
            s->pet_nproj[w] = s->pet_nproj[i];
            s->pet_body_r[w] = s->pet_body_r[i]; s->pet_proj_r[w] = s->pet_proj_r[i];
            s->pet_isstruct[w] = s->pet_isstruct[i]; s->pet_perm[w] = s->pet_perm[i];
            s->pet_opcode[w] = s->pet_opcode[i]; s->pet_row[w] = s->pet_row[i];
            s->pet_subclass[w] = s->pet_subclass[i];
            s->pet_weapon_ready[w] = s->pet_weapon_ready[i];
            s->pet_weapon_ranged[w] = s->pet_weapon_ranged[i];
            s->pet_weapon_slot[w] = s->pet_weapon_slot[i];
            s->pet_invulnerable_cd[w] = s->pet_invulnerable_cd[i];
            s->pet_double[w] = s->pet_double[i];
            s->pet_lm_cd[w] = s->pet_lm_cd[i]; s->pet_lm_timer[w] = s->pet_lm_timer[i];
            s->pet_burn_chance[w] = s->pet_burn_chance[i];
            s->pet_burn_dmg[w] = s->pet_burn_dmg[i];
            s->pet_burn_dur[w] = s->pet_burn_dur[i];
            s->pet_crit_chance[w] = s->pet_crit_chance[i];
            s->pet_crit_dmg[w] = s->pet_crit_dmg[i];
            s->pet_lm_pressed[w] = s->pet_lm_pressed[i];   /* landmine trigger state */
            /* the node pool's per-slot identity moves with the slot (the pool
             * itself is discarded right after, in bt_clear_wave_summons) */
            s->pet_pool_set[w] = s->pet_pool_set[i];
            s->pet_pool_scene[w] = s->pet_pool_scene[i];
            s->pet_pool_seq[w] = s->pet_pool_seq[i];
            s->pet_pool_avail[w] = s->pet_pool_avail[i];
            s->pet_pool_pending[w] = s->pet_pool_pending[i];
            s->pet_pool_die_at[w] = s->pet_pool_die_at[i];
            s->pet_alive[i] = 0;
        }
        w++;
    }
    s->pet_n = w;
}

/* entity_spawner.gd:580-608 clean_up_room: every structure/pet entity dies at
 * wave end (the next wave reloads main.tscn) and both queues are cleared. A
 * ProjectileEffect emitter is a PLAYER effect (Keys.projectiles_hash), not an
 * entity, so it has pet_perm set and survives. */
BT_HD static void bt_clear_wave_summons(BT_DEVICE BtState* s) {
    for (int i = 0; i < s->pet_n; i++)
        if (s->pet_alive[i] && !s->pet_perm[i]) s->pet_alive[i] = 0;
    bt_pet_compact(s);
    s->n_pend_struct = 0;
    s->n_pend_pet = 0;
    s->base_struct_spawned = 0;
    s->base_pet_spawned = 0;
    /* a fresh main.tscn per wave (see below) means a fresh main._explosions pool:
     * no explosion node of the old room survives, and every mine of the old room
     * is gone with its structure slot.  Dropped items DO persist (their arcs are
     * per slot and are re-armed on creation), so nothing else is cleared here. */
    bt_item_expl_reset(s);
    bt_wproj_reset(s);
    /* the structure/pet node pool is discarded with the old Main too
     * (main.gd:1727-1737 _exit_tree): every node of the old room is gone, so the
     * next wave's structures are instantiated fresh. */
    bt_struct_pool_reset(s);
    /* the uid space is per wave: every source node of the old room is gone, so
     * the counter restarts and the retained per-descriptor / per-neutral-kind
     * uids are dropped. */
    for (int tk = 0; tk < BT_POOL_ID_CAP; tk++) s->pool_object_uid[tk] = 0u;
    for (int tk = 0; tk < (int)s->e_used; tk++) s->e_object_uid[tk] = 0u;
    s->object_uid_next = 0u;
    s->object_uid_overflow = 0;
    for (int nk = 0; nk < BT_NNEUTRALS; nk++) s->neutral_uid_n[nk] = 0;
    s->ndly_head = s->ndly_count = 0;
    for (int r = 0; r < BT_POOL_DEATH_FRAMES; r++) s->ndly_n[r] = 0;
    bt_zero_u8(s->pet_lm_pressed, BT_MAX_PET);
    bt_pet_world_init(s);
}

/* main.gd:1226 clean_up_room(): _enemy_projectiles.queue_free() destroys every
 * enemy projectile and the BulletHell child at wave end; also called from
 * bt_enter_wave as a safeguard without altering overflow/truncation counters. */
BT_HD static void bt_clear_enemy_projectiles(BT_DEVICE BtState* s) {
    bt_zero_u8(s->pralive, s->pr_used);
    bt_zero_u8(s->prfriendly, s->pr_used);
    bt_zero_u8(s->pr_pet, s->pr_used);
    bt_zero_u8(s->pr_evo, s->pr_used);
    s->pr_used = 0;
    s->hitq.np = 0;
    s->bh_active = 0;
    s->bh_n = 0;
    s->bh_wait = 0;
}

/* Merge one acquired item's BurningData into the player's global burning bucket.
 * `row` is the BurnChanceEffect/BurningEffect row carrying that BurningData and
 * `mod` is THAT effect's curse modifier (0 = not cursed; bt_apply_item draws
 * one per top-level effect, dlc_1_data.gd:82).
 * burn_chance_effect.gd:13 does effects[Keys.burn_chance_hash].merge(burning_data)
 * and BurningData.merge (burning_data.gd:20-24) ADDS chance and damage while
 * taking the MAX duration; merge() never rewrites scaling_stats, so the bucket
 * keeps BurningData.new()'s [["stat_elemental_damage", 1.0]] from
 * player_run_data.gd:515. init_burning_data's bucket path (weapon_service.gd:
 * 302-333) then puts the raw damage through apply_scaling_stats_to_damage and
 * applies the stat_percent_damage bonus (apply_damage_bonus). dlc_1_data.gd:
 * 196-208 ceil-boosts the cursed row's duration and damage before the merge.
 * The raw (pre-scaling) damage sum is kept in scalar_effect under the row's own
 * emitted key -- that key IS the bucket's Keys.burn_chance_hash -- so a
 * structure/pet burning can add global_burning.damage (weapon_service.gd:320)
 * without hardcoding an index. */
BT_HD static void bt_set_burn_from_item(BT_DEVICE BtState* s, unsigned short row, float mod) {
    BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[row];
    if (E->burning == BT_ITEM_EFF_NONE || E->burning >= BT_NITEM_BURNING) return;
    BT_CONST_PTR(BtItemBurning) B = &BT_ITEM_BURNING[E->burning];
    int dmg = (int)B->damage, dur = (int)B->duration;
    if (mod != 0.0f) {
        dmg = (int)bt_ceilf((float)dmg * (1.0f + mod));
        dur = (int)bt_ceilf((float)dur * (1.0f + mod));
    }
    int key = (E->key != BT_ISTR_NONE) ? (int)E->key : BT_ISTR_BURN_CHANCE;
    if (key >= BT_NITEM_STRS) return;                 /* never write out of bounds */
    s->scalar_effect[key] += (float)dmg;              /* merge: damage adds */
    s->burn_chance += B->chance;                      /* merge: chance adds */
    if ((float)dur > s->burn_dur) s->burn_dur = (float)dur;   /* merge: duration max */
    float scaled = s->scalar_effect[key] + bt_core_stat_read(s, 8);   /* bucket scaling: elemental 1:1 */
    if (scaled < 1.0f) scaled = 1.0f;
    float dmgf = bt_roundf(scaled * (1.0f + bt_core_stat_read(s, 5) * 0.01f));
    if (dmgf < 1.0f) dmgf = 1.0f;
    s->burn_dmg = dmgf;
}

/* ProjectileEffect (op25): an item-granted periodic projectile emitter. It uses
 * the same WeaponStats-driven firing as pets (damage/cooldown/range/speed/
 * spread/count -> real friendly projectiles). ProjectileEffect is a plain
 * Effect (Keys.projectiles_hash), NOT a structures_hash/stat_pets_hash entry, so
 * it is created immediately on acquisition and survives every wave (pet_perm);
 * `value` is the projectiles-per-emission count, so one emitter is created.
 * dlc_1_data.gd:210-211 boosts the projectile weapon stats damage on curse.
 * bt_spawn_summon_row already applies init_ranged_stats' terms (percent damage,
 * crit, max(MIN_RANGE, max_range + stat_range)); the remaining
 * _set_common_ranged_stats terms (projectile_spread + projectiles_effect*0.1,
 * nb_projectiles + projectiles_effect, piercing/bounce from the player's
 * piercing/bounce effects) have NO reachable producer in this sim -- the only
 * `projectiles` effect resource belongs to a character that is not in the pool,
 * and both shipped op25 rows (alien_eyes, baby_with_a_beard's
 * projectiles_on_death) are consumed by bt_scalar_bucket_register
 * (brotato_scalar_events.h) instead of here, where their shot count and aim come
 * from the effect value (player.gd:850-875 / main.gd:507-525). */
BT_HD static int bt_add_projectile_emitter_row(BT_DEVICE BtState* s, unsigned short row, float mod) {
    BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[row];
    if (E->opcode != BT_ITEMEFF_PROJECTILE) return 0;
    if (E->stats == BT_ITEM_EFF_NONE || E->stats >= BT_NITEM_WSTATS) return 0;
    float x, y;
    bt_rand_pos(s, BT_EDGE_MAP_DIST * 2.5f, &x, &y);
    int slot = bt_spawn_summon_row(s, row, x, y, 0, mod, 0.0f, 0.0f, 0);
    if (slot >= 0) s->pet_perm[slot] = 1;
    return 1;
}
BT_HD static void bt_add_projectile_emitter(BT_DEVICE BtState* s, unsigned short it, float mod) {
    BT_CONST_PTR(BtItem) item = &BT_ITEMS[it];
    for (int e = 0; e < (int)item->eff_count; e++) {
        unsigned short row = (unsigned short)BT_ITEM_EFF_INDEX[item->eff_first + e];
        if (bt_add_projectile_emitter_row(s, row, mod)) return;
    }
}

BT_HD static int bt_living_tree_count(BT_DEVICE BtState* s) {
    int n = 0;
    for (int i = 0; i < s->e_used; i++)
        if (s->ealive[i] && s->eneutral[i]) n++;
    return n;
}

/* linked_stats.gd:12-78 reads these counts before applying the link ratio. */
BT_HD static float bt_link_special_source(BT_DEVICE BtState* s, unsigned short key,
                                          BT_THREAD int* supported) {
    *supported = 1;
    if (key == BT_ISTR_KNOCKBACK) return s->scalar_effect[key];
    if (key == BT_ISTR_CRATES_COLLECTED) return (float)s->crates_collected;
    if (key == BT_ISTR_PERCENT_PLAYER_MISSING_HEALTH) {
        if (s->max_hp <= 0.0f) return 0.0f;
        float missing = 1.0f - s->hp / s->max_hp;
        return missing > 0.0f ? (float)bt_roundf(missing * 100.0f) : 0.0f;
    }
    if (key == BT_ISTR_FREE_WEAPON_SLOTS)
        return (float)(bt_weapon_slot_cap(s) - (int)s->wpn_count);
    if (key == BT_ISTR_ITEM_BAIT) return (float)s->item_owned[BT_ITEM_IDX_BAIT];
    if (key == BT_ISTR_DUPLICATE_ITEM) {
        int n = 0;
        for (int i = 0; i < BT_NITEMS; i++) if (s->item_owned[i] > 1) n += s->item_owned[i] - 1;
        return (float)n;
    }
    if (key == BT_ISTR_COMMON_ITEM || key == BT_ISTR_LEGENDARY_ITEM || key == BT_ISTR_DIFFERENT_ITEM) {
        int tier = key == BT_ISTR_COMMON_ITEM ? 0 : key == BT_ISTR_LEGENDARY_ITEM ? 3 : -1;
        int n = 0;
        for (int i = 0; i < BT_NITEMS; i++)
            if (i != BT_ITEM_IDX_TUMOR && s->item_owned[i] &&
                (tier < 0 || BT_ITEMS[i].tier == tier)) n++;
        return (float)n;
    }
    if (key == BT_ISTR_STRUCTURE || key == BT_ISTR_PET) {
        int n = 0;
        for (int i = 0; i < s->n_summon_fx; i++)
            if (s->summon_fx[i].copies > 0) {
                BT_CONST_PTR(BtItemEff) fx = &BT_ITEM_EFF_ROWS[s->summon_fx[i].row];
                int structure = !s->summon_fx[i].is_pet || fx->is_structure;
                if ((key == BT_ISTR_PET && (s->summon_fx[i].is_pet || fx->is_pet)) ||
                    (key == BT_ISTR_STRUCTURE && structure)) n++;
            }
        if (key == BT_ISTR_PET) n += (int)s->scalar_effect[BT_ISTR_JELLYSHIELD_COUNT];
        if (key == BT_ISTR_STRUCTURE && s->item_owned[BT_ITEM_IDX_POCKET_FACTORY] > 0)
            n += s->item_owned[BT_ITEM_IDX_POCKET_FACTORY];
        return (float)n;
    }
    if (key == BT_ISTR_LIVING_TREE) return (float)bt_living_tree_count(s);
    *supported = 0;
    return 0.0f;
}

BT_HD static void bt_recompute_links(BT_DEVICE BtState* s) {
    s->scalar_effect[BT_ISTR_XP_GAIN] -= s->character_xp_gain_link;
    s->scalar_effect[BT_ISTR_EXPLOSION_SIZE] -= s->character_explosion_size_link;
    s->structure_attack_speed -= s->character_structure_attack_speed_link;
    s->character_xp_gain_link = 0.0f;
    s->character_explosion_size_link = 0.0f;
    s->character_structure_attack_speed_link = 0.0f;
    for (int id = 0; id < BT_NSTATS; id++) s->link_stat[id] = 0.0f;
    for (int r = 0; r < BT_NITEM_EFF_ROWS; r++) {
        if (s->lk_count[r] == 0) continue;
        BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[r];
        int t = bt_core_id_from_istr(E->key);
        int src = bt_core_id_from_istr(E->aux_key);
        if (E->nb_stat_scaled == 0) continue;
        if (src == 255) {
            /* linked_stats.gd:37-42: a GainStatForEveryStatEffect whose scaled
             * stat is the live burning-enemy COUNT instead of a stat
             * (fried_rice, aux_key BT_ISTR_BURNING_ENEMY); the bonus formula
             * stays in bt_wfx_burning_enemy_link_bonus.  Any other
             * BT_STAT_NONE source is not a link. */
            /* linked_stats.gd:29-32 + run_data.gd:1856-1857 get_scaling_bonus: the
             * materials_hash source is the player's collected gold, an int.  Its
             * only shipped producer is Padding (+1 max_hp per 80 materials); the
             * every-half-second refresh above lands on the same half-second
             * cadence linked_stats.gd:33 requests for this source. */
            if (E->aux_key == BT_ISTR_MATERIALS || E->aux_key == BT_ISTR_FOSSIL_COUNT) {
                double gm = E->aux_key == BT_ISTR_MATERIALS ? s->materials
                                                           : s->scalar_effect[BT_ISTR_FOSSIL_COUNT];
                if (s->nvar[r] == 0) {
                    s->link_stat[t] += bt_stat_link_gain((float)E->value, gm,
                                                         (float)E->nb_stat_scaled)
                                       * (float)s->lk_count[r];
                } else {
                    for (int i = 0; i < (int)s->nvar[r]; i++)
                        s->link_stat[t] += bt_stat_link_gain((float)bt_rvar(s,r)[i].value, gm,
                                                             (float)E->nb_stat_scaled)
                                           * (float)bt_rvar(s,r)[i].count;
                }
                continue;
            }
            if (E->aux_key != BT_ISTR_BURNING_ENEMY) {
                int supported = 0;
                float special = bt_link_special_source(s, E->aux_key, &supported);
                if (!supported) continue;
                if (t == 255 && E->key == BT_ISTR_XP_GAIN) {
                    float gain = bt_stat_link_gain((float)E->value, special,
                                                   (float)E->nb_stat_scaled);
                    s->scalar_effect[BT_ISTR_XP_GAIN] += gain;
                    s->character_xp_gain_link += gain;
                    continue;
                }
                if (t == 255 && E->key == BT_ISTR_EXPLOSION_SIZE) {
                    float gain = bt_stat_link_gain((float)E->value, special,
                                                   (float)E->nb_stat_scaled);
                    s->scalar_effect[BT_ISTR_EXPLOSION_SIZE] += gain;
                    s->character_explosion_size_link += gain;
                    continue;
                }
                if (t == 255 && E->key == BT_ISTR_STRUCTURE_ATTACK_SPEED) {
                    float gain = bt_stat_link_gain((float)E->value, special,
                                                   (float)E->nb_stat_scaled);
                    s->structure_attack_speed += gain;
                    s->character_structure_attack_speed_link += gain;
                    continue;
                }
                if (t == 255) continue;
                s->link_stat[t] += bt_stat_link_gain((float)E->value, special,
                                                     (float)E->nb_stat_scaled)
                                   * (float)s->lk_count[r];
                continue;
            }
            if (s->nvar[r] == 0) {
                s->link_stat[t] += bt_wfx_burning_enemy_link_bonus(s, (unsigned short)r)
                                   * (float)s->lk_count[r];
            } else {
                /* per owned copy: the curse-transformed tuple is used and the
                 * int() truncation happens per copy, exactly like the
                 * stat-source branch below. */
                float bn = (float)bt_wfx_burning_enemies(s);
                for (int i = 0; i < (int)s->nvar[r]; i++)
                    s->link_stat[t] += bt_stat_link_gain((float)bt_rvar(s,r)[i].value, bn,
                                                         (float)E->nb_stat_scaled)
                                       * (float)bt_rvar(s,r)[i].count;
            }
            continue;
        }
        if (t == 255 && (E->key == BT_ISTR_EXPLOSION_SIZE ||
                         E->key == BT_ISTR_STRUCTURE_ATTACK_SPEED)) {
            float srcraw = s->stat_raw[src] +
                (E->perm_stats_only ? 0.0f : s->temp_stat[src]);
            float srcv = srcraw * s->stat_gain[src];
            float gain = bt_stat_link_gain((float)E->value, srcv,
                                           (float)E->nb_stat_scaled) *
                         (float)s->lk_count[r];
            if (E->key == BT_ISTR_EXPLOSION_SIZE) {
                s->scalar_effect[BT_ISTR_EXPLOSION_SIZE] += gain;
                s->character_explosion_size_link += gain;
            } else {
                s->structure_attack_speed += gain;
                s->character_structure_attack_speed_link += gain;
            }
            continue;
        }
        if (t == 255) continue;
        float srcraw = s->stat_raw[src] + (E->perm_stats_only ? 0.0f : s->temp_stat[src]);
        float srcv = srcraw * s->stat_gain[src];
        if (s->nvar[r] == 0) {
            s->link_stat[t] += bt_stat_link_gain((float)E->value, srcv, (float)E->nb_stat_scaled)
                               * (float)s->lk_count[r];
        } else {
            /* per owned copy: the source recomputes each instance's link and the
             * int() truncation happens per copy, so copies cannot be summed first */
            for (int i = 0; i < (int)s->nvar[r]; i++)
                s->link_stat[t] += bt_stat_link_gain((float)bt_rvar(s,r)[i].value, srcv,
                                                     (float)E->nb_stat_scaled)
                                   * (float)bt_rvar(s,r)[i].count;
        }
    }
    bt_character_query_links(s);
    bt_core_stat_sync(s);
}

/* dlc_1_data.gd:353-357 _get_cursed_item_effect_modifier + :365-379
 * _boost_effect_value_positively. A fresh random modifier is drawn per effect
 * (and once more for a cursed WeaponData's own stats). */
/* items/global/effect.gd Sign enum (0..5) */
#define BT_SIGN_POSITIVE   0
#define BT_SIGN_NEGATIVE   1
#define BT_SIGN_NEUTRAL    2
#define BT_SIGN_FROM_VALUE 3
#define BT_SIGN_FROM_ARG   4
#define BT_SIGN_OVERRIDE   5

/* items/global/effect.gd:227-240 get_sign */
BT_HD static int bt_eff_sign(int from_sign, int from_value) {
    if (from_sign == BT_SIGN_FROM_VALUE || from_sign == BT_SIGN_FROM_ARG)
        return from_value > 0 ? BT_SIGN_POSITIVE : (from_value < 0 ? BT_SIGN_NEGATIVE : BT_SIGN_NEUTRAL);
    return from_sign;
}

BT_HD static float bt_curse_modifier(BT_DEVICE BtState* s) {
    /* dlc_1_data.gd:353-357 _get_cursed_item_effect_modifier:
     *   Utils.randi_range(-cursed_item_random_percent_modifier,
     *                      cursed_item_random_percent_modifier)   == (-30, 30)
     * Utils.randi_range goes through the Utils singleton RNG (_rng => utils_rng). */
    int r = bt_rng_randi_range(&s->utils_rng, -30, 30);
    float w = (float)(s->wave - 1);
    if (w > 20.0f) w = 20.0f;
    float p = BT_DLC1_CURSE_CURSED_ITEM_BASE_PERCENT_MODIFIER +
              BT_DLC1_CURSE_CURSED_ITEM_PERCENT_MODIFIER_INCREASE_EACH_WAVE * w + (float)r;
    if (p < 0.0f) p = 0.0f;
    return p / 100.0f;
}

/* dlc_1_data.gd:365-379 _boost_effect_value_positively: sign of `value` (or of
 * `override_sign` when the caller forces good/bad) decides whether the curse
 * magnifies (good: ceil(|v|*(1+mod))) or dampens (bad: max(1, floor(|v|/(1+mod))))
 * the magnitude; NEUTRAL is returned untouched. */
BT_HD static int bt_curse_value(int value, int eff_sign, float mod, int override_sign, int overridden_sign) {
    int sg = override_sign ? overridden_sign : bt_eff_sign(eff_sign, value);
    int is_good = (sg == BT_SIGN_POSITIVE || sg == BT_SIGN_OVERRIDE);
    int vsign = value > 0 ? 1 : (value < 0 ? -1 : 0);
    if (is_good) return vsign * (int)bt_ceilf(bt_fabsf((float)value) * (1.0f + mod));
    if (sg == BT_SIGN_NEUTRAL) return value;
    float d = bt_floorf(bt_fabsf((float)value) / (1.0f + mod));
    return vsign * (int)(d < 1.0f ? 1.0f : d);
}
/* float form (DoubleValueEffect.value2 / fractions); sign taken from `value`. */
BT_HD static float bt_curse_value_f(float value, int eff_sign, float mod, int override_sign, int overridden_sign) {
    int sg = override_sign ? overridden_sign : bt_eff_sign(eff_sign, (int)value);
    int is_good = (sg == BT_SIGN_POSITIVE || sg == BT_SIGN_OVERRIDE);
    int vsign = value > 0.0f ? 1 : (value < 0.0f ? -1 : 0);
    if (is_good) return (float)vsign * bt_ceilf(bt_fabsf(value) * (1.0f + mod));
    if (sg == BT_SIGN_NEUTRAL) return value;
    float d = bt_floorf(bt_fabsf(value) / (1.0f + mod));
    return (float)vsign * (d < 1.0f ? 1.0f : d);
}
/* dlc_1_data.gd:386-... _boost_weapon_stats_damage: damage, every scaling ratio
 * and (for ranged) piercing/bounce grow with the modifier; crit_damage/lifesteal
 * use the /5 and 1:1 variants. Only the fields this core consumes are returned;
 * `mod == 0` is the identity used for every non-cursed acquisition. */
BT_HD static int bt_curse_stat(float value, float mod) {
    if (mod == 0.0f) return (int)value;
    return (int)bt_ceilf(value * (1.0f + mod));
}
/* weapon_service.gd:568-571 apply_attack_speed_mod_to_cooldown (MIN_COOLDOWN=2) */
BT_HD static int bt_apply_atk_spd_mod_cd(int base_cd, float mod) {
    if (mod < 0.0f) { int v = (int)((float)base_cd * (1.0f + bt_fabsf(mod))); return v < 2 ? 2 : v; }
    int v = (int)((float)base_cd / (1.0f + mod));
    return v < 2 ? 2 : v;
}

/* weapon_service.gd:489-495 apply_scaling_stats_to_damage / sum_scaling_stat_values
 * then dlc_1_data.gd:381-386 _boost_scaling_sats (ratio * (1+mod)). */
BT_HD static int bt_scaling_damage(BT_DEVICE BtState* s, int damage,
                                   unsigned short first, unsigned short count, float mod, int is_pet) {
    BtSummonScaling scaling;
    bt_summon_scaling(s, first, count, mod, is_pet, 0, &scaling);
    return bt_summon_scaled_damage(s, damage, &scaling);
}

/* weapon_service.gd:551-557 get_structure_attack_speed: the structure_attack_speed
 * stat plus sum_scaling_stat_values over the structures_cooldown_reduction bucket
 * (each entry is [stat, percent], so the added term is stat * pct/100). The
 * stat_levels special case of sum_scaling_stat_values has no producer here. */
BT_HD static float bt_get_structure_attack_speed(BT_DEVICE BtState* s) {
    float v = s->structure_attack_speed;
    for (int i = 0; i < s->n_scdr; i++) {
        int id = bt_core_id_from_istr(s->scdr_key[i]);
        if (id == 255) continue;
        v += bt_core_stat_read(s, id) * (s->scdr_pct[i] / 100.0f);
    }
    return v;
}

/* weapon_service.gd:560-565 apply_structure_attack_speed_effects. */
BT_HD static int bt_apply_structure_attack_speed(BT_DEVICE BtState* s, int base_cooldown) {
    if (base_cooldown <= 0) return base_cooldown;
    double mod = (double)bt_get_structure_attack_speed(s) / 100.0;
    int ticks = (int)(mod < 0 ? base_cooldown * (1.0 - mod) : base_cooldown / (1.0 + mod));
    return ticks < 2 ? 2 : ticks;
}


/* Per-copy effect values. The source creates one effect INSTANCE per owned copy,
 * so a canonical row may be owned several times with different (curse-modified)
 * value/value2 tuples. bt_row_variant_add records one copy's tuple (merging
 * exact duplicates); the accessors below aggregate the owned tuples exactly:
 *  - bt_row_sum_v   : the SUM over copies (SUM-storage buckets)
 *  - bt_row_max_v2  : the largest per-copy value2 (max-threshold semantics)
 *  - bt_row_dominant              : the copy with the largest |value| (used only
 *                                   where a single slot exists, e.g. the one
 *                                   decaying-stats slot per stat).
 * Rows that are not variant-tracked fall back to the generated table value. */
/* Ensure the row's run holds at least `need` variants.  Returns 0 (and sets the
 * LOUD curse_overflow) when the shared pool cannot supply the run.  Runs are
 * bump-allocated and grow by doubling, so a row's earlier entries are copied and
 * the old (smaller) run is left unused until bt_core_reset. */
BT_HD static int bt_rvar_reserve(BT_DEVICE BtState* s, int row, int need) {
    int cap, off, i;
    if ((int)s->rvar_cap[row] >= need) return 1;
    cap = s->rvar_cap[row] ? (int)s->rvar_cap[row] : BT_RVAR_MIN_CAP;
    while (cap < need) cap *= 2;
    if (cap > BT_MAX_VARIANTS) cap = BT_MAX_VARIANTS;
    if ((int)s->rvar_used + cap > BT_RVAR_POOL) { s->curse_overflow = 1; return 0; }
    off = (int)s->rvar_used;
    s->rvar_used = (unsigned short)(s->rvar_used + cap);
    for (i = 0; i < (int)s->nvar[row]; i++) {
        s->rvar[off + i] = s->rvar[s->rvar_off[row] + i];
        s->var_cs[off + i] = s->var_cs[s->rvar_off[row] + i];
    }
    s->rvar_off[row] = (unsigned short)off;
    s->rvar_cap[row] = (unsigned char)cap;
    return 1;
}

BT_HD static void bt_row_variant_add(BT_DEVICE BtState* s, int row, int value, int value2) {
    unsigned char n = s->nvar[row];
    BT_DEVICE BtRowVariant* rv = bt_rvar(s, row);
    for (int i = 0; i < (int)n; i++) {
        if (rv[i].value == value && rv[i].value2 == value2) {
            rv[i].count++;
            return;
        }
    }
    if (n >= BT_MAX_VARIANTS) { s->curse_overflow = 1; return; }   /* explicit */
    if (!bt_rvar_reserve(s, row, (int)n + 1)) return;              /* loud (curse_overflow) */
    rv = bt_rvar(s, row);
    rv[n].value = value;
    rv[n].value2 = value2;
    rv[n].count = 1;
    s->nvar[row] = (unsigned char)(n + 1);
}
BT_HD static float bt_row_sum_v(BT_DEVICE BtState* s, int row, BT_CONST_PTR(BtItemEff) E) {
    if (s->nvar[row] == 0) return (float)E->value * (float)s->bk_count[row];
    float sum = 0.0f;
    for (int i = 0; i < (int)s->nvar[row]; i++)
        sum += (float)bt_rvar(s,row)[i].value * (float)bt_rvar(s,row)[i].count;
    return sum;
}
BT_HD static float bt_row_max_v2(BT_DEVICE BtState* s, int row, BT_CONST_PTR(BtItemEff) E) {
    if (s->nvar[row] == 0) return (float)E->value2;
    float m = 0.0f;
    for (int i = 0; i < (int)s->nvar[row]; i++)
        if ((float)bt_rvar(s,row)[i].value2 > m) m = (float)bt_rvar(s,row)[i].value2;
    return m;
}
BT_HD static int bt_row_dominant(BT_DEVICE BtState* s, int row, BT_CONST_PTR(BtItemEff) E, BT_THREAD int* v2_out) {
    if (s->nvar[row] == 0) { *v2_out = (int)E->value2; return (int)E->value; }
    int best = 0;
    for (int i = 1; i < (int)s->nvar[row]; i++)
        if (bt_fabsf((float)bt_rvar(s,row)[i].value) > bt_fabsf((float)bt_rvar(s,row)[best].value)) best = i;
    *v2_out = bt_rvar(s,row)[best].value2;
    return bt_rvar(s,row)[best].value;
}
/* Total owned copies of a variant-tracked row (rows with no recorded variants
 * fall back to the legacy per-opcode counter). */
BT_HD static int bt_row_owned(BT_DEVICE BtState* s, int row) {
    if (s->nvar[row] == 0) return (int)s->bk_count[row];
    int n = 0;
    for (int i = 0; i < (int)s->nvar[row]; i++) n += (int)bt_rvar(s,row)[i].count;
    return n;
}
/* i-th owned copy's (value,value2); returns 0 past the last copy. Rows without
 * recorded variants behave as `owned` identical table-valued copies. */
BT_HD static int bt_row_get(BT_DEVICE BtState* s, int row, BT_CONST_PTR(BtItemEff) E, int i,
                            BT_THREAD int* value, BT_THREAD int* value2) {
    if (s->nvar[row] > 0) {
        int k = 0;
        for (int v = 0; v < (int)s->nvar[row]; v++)
            for (int c = 0; c < (int)bt_rvar(s,row)[v].count; c++) {
                if (k == i) { *value = bt_rvar(s,row)[v].value; *value2 = bt_rvar(s,row)[v].value2; return 1; }
                k++;
            }
        return 0;
    }
    if (i < (int)s->bk_count[row]) { *value = (int)E->value; *value2 = (int)E->value2; return 1; }
    return 0;
}

/* main.gd:538-546; run_data.gd:239-244 resets the per-wave counters. */
BT_HD static void bt_burning_kill_stats(BT_DEVICE BtState* s) {
    for (int g = 0; g < s->n_gwb; g++) {
        if (s->gwb_grants[g] >= s->gwb_limit[g]) continue;
        s->gwb_kills[g]++;
        if (s->gwb_every[g] > 0 && s->gwb_kills[g] % s->gwb_every[g] == 0) {
            s->gwb_grants[g]++;
            bt_core_stat_add(s, s->gwb_id[g], (float)(s->gwb_gain[g] * s->gwb_count[g]));
        }
    }
}

/* Weapon runtime hooks.  brotato_weapon_stats.h pulls in
 * brotato_weapon_inventory.h, whose per-slot hook prototypes/dispatch are
 * selected by these macros AT THAT POINT, so they must be defined before the
 * first weapon_stats include or every hook call is compiled out. */
#define BT_WEAPON_MELEE_HOOKS 1
#define BT_WEAPON_RANGED_HOOKS 1
#define BT_WEAPON_FX_HOOKS 1

#include "brotato_weapon_stats.h"
#include "brotato_weapon_set_runtime.h"
/* Item-related weapon bonuses (unique_weapon_effects / additional_weapon_effects
 * / tier_i|iv_weapon_effects, run_data.gd:1085-1161; owner WeaponStats).  After
 * bt_weapon_set_runtime.h (same recompute family), after the stat helpers, and
 * before bt_apply_item, which routes the item bucket rows into it. */
#include "brotato_item_weapon_bonus.h"
/* Enemy hit-debuff runtime (enemy_percent_damage_taken; owner EnemyHitEffects,
 * brotato_enemy_hit_effects.h).  Placed here, after bt_row_owned/bt_row_get and
 * BtState but BEFORE brotato_weapon_inventory.h / brotato_progression.h /
 * brotato_item_explosions.h, so every consumer (Melee/Projectiles, the burn
 * block, bt_item_expl_hit_enemy's percent fold, the progression TempStats.reset
 * wipe) sees it with no extra forward declarations.  bt_spawn_kind_at and
 * bt_core_reset are defined earlier and use the two forward declarations in the
 * core's prototype block. */
#include "brotato_enemy_hit_effects.h"

/* weapon.gd:311-313 + 324-326 + 349-350 reset_cooldown, the init_stats(false)
 * path stats_manager.gd:36-45 drives when a weapon-feeding stat changed:
 *   _current_cooldown = min(_current_cooldown, current_stats.cooldown *
 *       (is_big_reload_active() ? additional_cooldown_multiplier : 1))
 * is_big_reload_active() = additional_cooldown_every_x_shots != -1 and
 * _nb_shots_taken % every == 0.  ZERO RNG: never get_next_cooldown, which would
 * consume a start-cooldown draw the source does not make on this path.
 * Defined HERE because BtPlayerWeaponStats is declared after
 * brotato_weapon_inventory.h in the TU; WeaponInventory's bt_weapon_stats_changed
 * (the stats-change notification the core drives from bt_core_step when
 * `wpn_dirty` is set) dispatches melee slots here and ranged slots to Ranged's
 * own bt_weapon_ranged_stats_changed, which applies the same formula. */
BT_HD static void bt_weapon_reset_cooldown(BT_DEVICE BtState* s, int slot) {
    if (slot < 0 || slot >= (int)s->wpn_count) return;
    unsigned short wid = s->wpn_id[slot];
    if (wid == BT_WEAPON_NONE || wid >= BT_NWEAPONS) return;
    BtPlayerWeaponStats st;
    if (!bt_weapon_stats(s, slot, &st)) return;
    int shots = (BT_WEAPONS[wid].kind == BT_WEAPON_KIND_MELEE)
                    ? (int)s->wpn_melee_shots[slot] : (int)s->wrng_shots[slot];
    int every = st.additional_cd_every;
    float mult = 1.0f;
    if (every != -1 && st.additional_cd_multiplier > 0.0f &&
        (every <= 0 || (shots % every) == 0))
        mult = st.additional_cd_multiplier;
    float cap = (float)st.cooldown * mult;
    if (s->wpn_cd[slot] > cap) s->wpn_cd[slot] = cap;
}

#if defined(__METAL_VERSION__)
/* Shared by shop purchases, deferred boxes and mirror copies. Do not expand
 * the entire effect dispatcher into every shader call site. */
__attribute__((noinline))
#endif
/* One top-level effect row's apply() with its resolved value/value2/value3:
 * the body of bt_apply_item's ordered dispatch.  `row_only` applies this row
 * alone where the dispatch otherwise registers the owning item's whole summon /
 * projectile set (a tumor's copied effect is one row of its source item). */
BT_HD static void bt_apply_effect_row(BT_DEVICE BtState* s, unsigned short it, unsigned short row,
                                      int nv, int nv2, int nv3, int cursed, float mod,
                                      BT_THREAD BtShopItemCopy* copyp, int consumed,
                                      BT_THREAD int* curse_effect_present, int row_only) {
    BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[row];
    switch (E->opcode) {
    /* ------------------------------------------------------------------
     * WEAPON-SCOPED ITEM MODIFIERS.  Each effect's `apply()` pushes its
     * tuple into the matching player-effect bucket (per owned copy), and
     * WeaponStats consumes those buckets when it resolves a live weapon:
     *   WeaponCooldownEffect (effects/items/weapon_cooldown_effect.gd)
     *     apply(): get_player_effects(pi)[key_hash].push_back(value); sort()
     *     key_hash = minimum_weapon_cooldowns | maximum_weapon_cooldowns,
     *     `value` in TICKS -> bt_wstats_min_cd_add / bt_wstats_max_cd_add,
     *     consumed by bt_ws_apply_min_cd / bt_ws_apply_max_cd
     *     (weapon_service.gd:558-600).  Shipped producer: row 452, item 184
     *     (`items/all/ball_and_chain/effects/ball_and_chain_effect_3.tres`,
     *     key minimum_weapon_cooldowns, value 45).  No shipped
     *     maximum_weapon_cooldowns row exists; the branch is the source's.
     *   EffectWithSubEffects with key modify_every_x_projectile (the DLC
     *     seashell item, row 565): apply() also pushes the PROJECTILES
     *     sub-effect counts; the interval is the effect's `value` and the
     *     extra projectiles are the sum of its PROJECTILES sub rows
     *     (weapon_service.gd:650-677 stats_every_x_shots[effect.value] with
     *     nb_projectile_effect += sub_effect.value).  Consumed by
     *     bt_weapon_stats_variants through s->mxp_x / s->mxp_nb.
     *   Effect with storage KEY_VALUE, custom_key weapon_scaling_stats
     *     (effect.gd apply(): effects[weapon_scaling_stats].push_back([key,
     *     value])): the stat `key` scales every live weapon's DAMAGE by
     *     `value` percent (weapon_service.gd:618-632).  bt_wstats_scaling_add,
     *     consumed at the weapon_scaling_stats rail of bt_weapon_stats.
     *     Shipped producers: items/all/frozen_heart effect_0
     *     (stat_elemental_damage 10) and items/all/nail effect_0b
     *     (stat_engineering 20); the branch is in the BT_ITEMEFF_EFFECT case.
     * The weapon_type_bonus / weapon_class_bonus buckets have NO shipped item
     * producer (their rows come from character effects and class sets, applied
     * by bt_character_apply / bt_weapon_set_runtime), so no branch is added
     * for them; wire_node below is the only other bucket producer site.
     * The slow_on_hit bucket (bt_wstats_slow_on_hit_add) likewise has NO
     * shipped producer: no item/weapon resource pushes [stat, value] into
     * Keys.slow_on_hit_hash (effect.gd would need storage KEY_VALUE,
     * custom_key slow_on_hit), so the helper is intentionally unreferenced.
     * ------------------------------------------------------------------ */
    case BT_ITEMEFF_WEAPON_COOLDOWN: {
        if (E->key == (unsigned short)BT_ISTR_MINIMUM_WEAPON_COOLDOWNS)
            bt_wstats_min_cd_add(s, nv);
        else if (E->key == (unsigned short)BT_ISTR_MAXIMUM_WEAPON_COOLDOWNS)
            bt_wstats_max_cd_add(s, nv);
        break;
    }
    case BT_ITEMEFF_EFFECT_WITH_SUB_EFFECTS: {
        if (E->key == BT_ISTR_CONVERT_BONUS_GOLD) {
            s->bonus_gold_convert_row = row;
            break;
        }
        if (E->key == (unsigned short)BT_ISTR_MODIFY_EVERY_X_PROJECTILE) {
            /* pure count of the PROJECTILES sub rows (no stat mutation here:
             * apply/unapply of the subs happen around the variant init) */
            int nb_sub = 0;
            for (int q = 0; q < (int)E->sub_count; q++) {
                int idx = (int)E->sub_first + q;
                if (idx >= BT_NITEM_EFF_INDEX) break;
                int srow = (int)BT_ITEM_EFF_INDEX[idx];
                if (srow < 0 || srow >= BT_NITEM_EFF_ROWS) continue;
                if (BT_ITEM_EFF_ROWS[srow].key == (unsigned short)BT_ISTR_PROJECTILES)
                    nb_sub += BT_ITEM_EFF_ROWS[srow].value;
            }
            bt_wstats_modify_x_add(s, nv > 0 ? nv : 1, nb_sub);
        }
        break;
    }
    case BT_ITEMEFF_NULL:
        break;
    case BT_ITEMEFF_EFFECT: {
        if (cursed && E->key == BT_ISTR_STAT_CURSE) *curse_effect_present = 1;
        if (E->storage == 3 && E->custom_key == BT_ISTR_REMOVE_SHOP_ITEMS) {
            int found = 0;
            for (int i = 0; i < (int)s->remove_shop_tag_count; i++)
                if (s->remove_shop_tags[i] == E->key) found = 1;
            if (!found && s->remove_shop_tag_count < 8)
                s->remove_shop_tags[s->remove_shop_tag_count++] = E->key;
            break;
        }
        if ((E->storage == 1 || E->storage == 4) &&
                (E->custom_key == BT_ISTR_DUPLICATE_ITEM ||
                 E->custom_key == BT_ISTR_INCREASE_TIER_ON_REROLL ||
                 E->custom_key == BT_ISTR_UPGRADE_RANDOM_WEAPON ||
                 E->custom_key == BT_ISTR_EXTRA_ITEM_IN_CRATE)) {
            int modifier = cursed ? (int)bt_roundf(mod * 100.0f) : 0;
            if (consumed >= 0) copyp->modifier = modifier;
            bt_scalar_bucket_register(s, row, nv, modifier);
            break;
        }
        if (E->storage == 1 && E->custom_key == BT_ISTR_GOLD_ON_CRIT_KILL) {
            bt_scalar_bucket_register(s, row, nv, 0);
            break;
        }
        if (E->storage == 1 && (E->custom_key == BT_ISTR_STATS_NEXT_WAVE ||
                E->custom_key == BT_ISTR_TEMP_STATS_ON_HIT ||
                E->custom_key == BT_ISTR_TEMP_STATS_WHILE_NOT_MOVING ||
                E->custom_key == BT_ISTR_TEMP_STATS_WHILE_BEING_IN_PUDDLE ||
                E->custom_key == BT_ISTR_TEMP_STATS_ON_DODGE ||
                E->custom_key == BT_ISTR_TEMP_STATS_WHILE_MOVING ||
                E->custom_key == BT_ISTR_TEMP_CONSUMABLE_STATS_WHILE_MAX ||
                E->custom_key == BT_ISTR_CONSUMABLE_STATS_WHILE_MAX ||
                E->custom_key == BT_ISTR_STATS_BELOW_HALF_HEALTH)) {
            if (E->custom_key == BT_ISTR_TEMP_CONSUMABLE_STATS_WHILE_MAX ||
                    E->custom_key == BT_ISTR_CONSUMABLE_STATS_WHILE_MAX ||
                    E->custom_key == BT_ISTR_STATS_BELOW_HALF_HEALTH) {
                if (s->bk_count[row] == 0) s->bk_active[s->n_bk_active++] = row;
                s->bk_count[row]++;
                bt_row_variant_add(s, row, nv, nv2);
                break;
            }
            int modifier = E->custom_key == BT_ISTR_STATS_NEXT_WAVE ? 0 :
                (cursed ? (int)bt_roundf(mod * 100.0f) : 0);
            bt_temporal_bucket_register(s, row, nv, modifier);
            break;
        }
        /* WeaponService.get_structure_attack_speed inputs (weapon_service.gd:551-557).
         * `structures_cooldown_reduction` is a KEY_VALUE bucket: effect.gd
         * apply() stores bucket[custom_key] += [key, value] and NEVER adds the
         * value to `key`'s stat, so improved_tools must not raise attack_speed. */
        if (E->storage == 1 /* KEY_VALUE */ &&
            E->custom_key == BT_ISTR_STRUCTURES_COOLDOWN_REDUCTION) {
            int found = -1;
            for (int i = 0; i < s->n_scdr; i++) if (s->scdr_key[i] == E->key) { found = i; break; }
            if (found < 0 && s->n_scdr < 8) {
                found = s->n_scdr++;
                s->scdr_key[found] = E->key;
                s->scdr_pct[found] = 0.0f;
            }
            if (found >= 0) s->scdr_pct[found] += (float)nv;
            break;
        }
        if (E->storage == 1 && E->custom_key == BT_ISTR_SPECIFIC_ITEMS_PRICE) {
            int found = -1;
            for (int i = 0; i < s->n_sip; i++)
                if (s->sip_key[i] == E->key) { found = i; break; }
            if (found < 0 && s->n_sip < 8) {
                found = s->n_sip++;
                s->sip_key[found] = E->key;
                s->sip_val[found] = 0;
            }
            if (found >= 0) s->sip_val[found] += nv;
            break;
        }
        if (E->storage == 1 &&
                E->custom_key == BT_ISTR_BONUS_WEAPON_CLASS_DAMAGE_AGAINST_CURSED_ENEMIES) {
            bt_wstats_class_bonus_add(s, BT_ISTR_SET_NAVAL, E->key, nv);
            break;
        }
        if (E->key == BT_ISTR_STRUCTURE_ATTACK_SPEED) {
            s->structure_attack_speed += (float)nv;    /* SUM storage */
            break;
        }
        if (E->storage == 1 && (E->custom_key == BT_ISTR_STATS_ON_LEVEL_UP ||
                E->custom_key == BT_ISTR_STATS_END_OF_WAVE)) {
            if (s->bk_count[row] == 0) s->bk_active[s->n_bk_active++] = row;
            s->bk_count[row]++;
            bt_row_variant_add(s, row, nv, nv2);
            break;
        }
        /* WeaponService._apply_weapon_scaling_stat_effects
         * (weapon_service.gd:618-632): an item Effect with storage
         * KEY_VALUE and custom_key weapon_scaling_stats pushes
         * [key_hash, value] into the player's weapon_scaling_stats bucket
         * (effect.gd apply: effects[custom_key].push_back([key, value])).
         * Every live weapon then resolves `existing.ratio += value/100` or
         * appends [stat, value/100]; WeaponStats folds that bucket in at its
         * weapon_scaling_stats rail (bt_ws_scaling_add_row -> bt_ws_scaling_sum),
         * so it scales the weapon's DAMAGE by a percentage of the player stat.
         * Shipped producers: items/all/frozen_heart effect_0
         * (stat_elemental_damage, 10) and items/all/nail effect_0b
         * (stat_engineering, 20), rows 443 / 459.  Without this branch both
         * fell through to the generic stat add below and granted a FLAT stat
         * instead of the damage-scaling bonus. */
        if (E->storage == 1 && E->custom_key == BT_ISTR_WEAPON_SCALING_STATS) {
            bt_wstats_scaling_add(s, E->key, (float)nv);
            break;
        }
        /* run_data.gd:1085-1161 update_item_related_effects buckets: a plain
         * Effect with storage KEY_VALUE whose custom_key names one of the
         * item-related weapon-bonus buckets (effect.gd apply pushes
         * [key_hash, value] into effects[custom_key]) registers its declared
         * pair; bt_item_wbonus_refresh (below, after the whole item) then
         * multiplies it by the current weapon count and applies it to the
         * player stat.  Shipped producers: focus (-3 attack_speed / unique
         * weapon), spider (+6 / unique), jelly (+1 max_hp / unique) and the
         * excalibur weapon row (-3 armor / owned weapon, registered by
         * bt_iwb_register_weapon).  Without this branch they fell through to
         * the generic stat add below and granted a FLAT stat. */
        if (E->storage == 1) {
            int iwb = bt_iwb_bucket_of_custom_key(E->custom_key);
            if (iwb >= 0) { bt_iwb_add(s, iwb, E->key, nv); break; }
        }
        if (E->storage == 1 && E->custom_key == BT_ISTR_GUARANTEED_SHOP_ITEMS) {
            if (E->key == BT_ISTR_ITEM_BAIT) s->guaranteed_bait_count += nv;
            break;
        }
        /* A plain Effect whose key is a *_cap stat (items/all/ghost_outfit:
         * key dodge_cap, REPLACE 70) writes the SAME *_cap entry that
         * Utils.get_capped_stat reads (effect.gd apply: REPLACE sets
         * effects[key], SUM accumulates).  The core keeps those caps in
         * stat_cap[] (like StatCapEffect); without this branch the dodge cap
         * would stay pinned at the init default 60 and ghost_outfit's +10
         * cap would be lost. */
        if (E->key == BT_ISTR_HP_CAP || E->key == BT_ISTR_SPEED_CAP ||
            E->key == BT_ISTR_DODGE_CAP) {
            int cid = bt_cap_key_to_stat(E->key);
            if (cid != 255) {
                if (E->storage == 2) s->stat_cap[cid] = (float)nv;
                else s->stat_cap[cid] += (float)nv;
                bt_core_stat_sync(s);
            }
            break;
        }
        /* Keys with no core stat id are preserved as scalars so the
         * shop/XP/harvest consumers can read them (items_price, xp_gain,
         * free_rerolls, reroll_price, level_upgrades_modifications,
         * harvesting_growth, ...). effect.gd apply(): SUM accumulates,
         * REPLACE overwrites. */
        if (E->key != BT_ISTR_NONE && bt_core_id_from_istr(E->key) == 255) {
            if (E->storage == 0) s->scalar_effect[E->key] += (float)nv;
            else if (E->storage == 2) s->scalar_effect[E->key] = (float)nv;
            break;
        }
        int id = bt_core_id_from_istr(E->key);
        if (id == 255) break;                       /* unmapped stat key */
        /* effect.gd:93-97 get_applied_value: under dual_evolution a
         * stat_evolution effect applies its absolute value */
        if (id == BT_STAT_EVOLUTION && bt_evo_dual(s)) nv = nv < 0 ? -nv : nv;
        bt_core_stat_add(s, id, (float)nv);
        break;
    }
    case BT_ITEMEFF_MULTIPLY_VALUE: {
        /* multiply_value_effect.gd apply: effects[key] *= value
         * (meca/mut_evolved_leap double the evolution before adding 2) */
        int id = bt_core_id_from_istr(E->key);
        if (id != 255) {
            s->stat_raw[id] *= (float)nv;
            bt_core_stat_sync(s);
        } else if (E->key != BT_ISTR_NONE) {
            s->scalar_effect[E->key] *= (float)nv;
        }
        break;
    }
    case BT_ITEMEFF_GAIN_STAT_FOR_EVERY_STAT: {
        int t = bt_core_id_from_istr(E->key);
        /* A source key of 255 marks a NON-stat scaled source (materials,
         * burning_enemy, living_enemy, structure, pet, item_*).  The source's
         * get_scaling_bonus / linked_stats.gd resolve those by the raw key,
         * not by a core stat id, so the row must still be registered;
         * bt_recompute_links resolves the supported ones and gains nothing for
         * the rest, exactly like linked_stats.gd's `else: continue`.  Bailing
         * here would silently drop Padding's materials link. */
        if (t == 255 && E->key != BT_ISTR_XP_GAIN &&
            E->key != BT_ISTR_EXPLOSION_SIZE &&
            E->key != BT_ISTR_STRUCTURE_ATTACK_SPEED) break;
        if (E->nb_stat_scaled == 0) break;
        /* register the copy's variant; the link recomputes from final stats */
        bt_row_variant_add(s, row, nv, nv2);
        s->lk_count[row]++;
        break;
    }
    case BT_ITEMEFF_STAT_CAP: {
        int id = bt_cap_key_to_stat(E->key);
        if (id == 255) break;
        /* stat_cap_effect.gd apply: set_cap_to_current_stat (aux_key) pins the
         * cap to the CURRENT value of that stat, else the flat value. */
        int cur = bt_core_id_from_istr(E->aux_key);
        s->stat_cap[id] = (cur != 255) ? bt_core_stat_read(s, cur) : (float)nv;
        bt_core_stat_sync(s);
        break;
    }
    case BT_ITEMEFF_FIRE_TRAIL:
        bt_scalar_bucket_register(s, row, nv, 0);
        break;
    case BT_ITEMEFF_EXPLODING:
    case BT_ITEMEFF_ITEM_EXPLODING:
    case BT_ITEMEFF_ITEM_EXPLODING_WHEN_BELOW_HP:
    case BT_ITEMEFF_ITEM_EXPLODING_AND_BURN:
        /* dlc_1_data.gd:146-150: an ItemExplodingEffect's curse branch boosts
         * a scale_with_missing_health effect's `value` and otherwise leaves
         * chance/scale alone; a WeaponData's ExplodingEffect boosts `chance`
         * (no such row keys the families below). */
        if (E->key == BT_ISTR_EXPLODE_ON_CONSUMABLE || E->key == BT_ISTR_EXPLODE_ON_CONSUMABLE_BURNING ||
            E->key == BT_ISTR_EXPLODE_ON_DEATH || E->key == BT_ISTR_EXPLODE_ON_EVOLVED_DEATH ||
            E->key == BT_ISTR_EXPLODE_ON_OVERKILL) {
            /* Position-based families: main.gd:534-535 (explode_on_death at
             * the dying enemy's position) and main.gd:693-696
             * (explode_on_consumable at the consumable's position) both go
             * through RunData.handle_explode_effect, whose per-player bucket
             * is the effect-row bucket these copies register in
             * (brotato_item_explosions.h bt_item_expl_on_key reads it). */
            bt_scalar_bucket_register(s, row, nv, (int)bt_roundf((cursed ? mod : 0.0f) * 100.0f));
        } else if (E->key == BT_ISTR_EXPLODE_ON_HIT || E->key == BT_ISTR_EXPLODE_WHEN_BELOW_HP) {
            bt_scalar_bucket_register(s, row, nv,
                (int)bt_roundf((cursed ? mod : 0.0f) * 100.0f));
        }
        break;
    case BT_ITEMEFF_BURN_CHANCE:
    case BT_ITEMEFF_BURNING:
        bt_set_burn_from_item(s, row, cursed ? mod : 0.0f);
        break;
    case BT_ITEMEFF_HUNGRY_HUNGRY_DINOSAUR:
    case BT_ITEMEFF_MOSQUITOR:
    case BT_ITEMEFF_PET:
    case BT_ITEMEFF_DART_TRAP:
    case BT_ITEMEFF_STRUCTURE:
    case BT_ITEMEFF_TURRET:
    case BT_ITEMEFF_BUILDER_TURRET:
    case BT_ITEMEFF_BUILDER_TURRET_UPGRADE:
    case BT_ITEMEFF_BLAZEMANDER:
    case BT_ITEMEFF_BONK_DOG:
    case BT_ITEMEFF_BOT_O_MINE:
    case BT_ITEMEFF_CATLING_GUN:
    case BT_ITEMEFF_RATZILLA:
    case BT_ITEMEFF_LOOTWORM:
    case BT_ITEMEFF_DOC_MOTH:
    case BT_ITEMEFF_SCAPEGOAT:
        /* wandering_bot gets an extra stat_speed under curse (:86-90) */
        if (cursed && E->opcode == BT_ITEMEFF_STRUCTURE && E->key == BT_ISTR_WANDERING_BOT)
            bt_core_stat_add(s, 3, (float)bt_curse_stat(BT_DLC1_CURSE_WANDERING_BOT_SPEED, mod));
        /* StructureEffect/TurretEffect/BuilderTurretEffect append to
         * Keys.structures_hash, PetEffect subclasses to Keys.stat_pets_hash;
         * the entities are created by the emulated StructureTimer. */
        bt_register_summon_row(s, row, cursed ? mod : 0.0f);
        break;
    case BT_ITEMEFF_TEMP_STATS_PER_INTERVAL: {
        int id = bt_core_id_from_istr(E->key);
        if (id == 255) break;
        float interval = E->interval > 0.0f ? E->interval : 1.0f;
        /* temp_stats_per_interval_effect.gd apply(): an existing entry with
         * the same (key, interval, reset_on_hit) SUMs the value instead of
         * taking a second slot. */
        int found = -1;
        for (int i = 0; i < s->n_tsi; i++)
            if ((int)s->tsi_id[i] == id && s->tsi_interval[i] == interval &&
                s->tsi_reset[i] == E->reset_on_hit) { found = i; break; }
        if (found >= 0) { s->tsi_val[found] += (float)nv; break; }
        if (s->n_tsi >= 8) { s->stat_reg_overflow = 1; break; }
        int i = s->n_tsi++;
        s->tsi_id[i] = (unsigned char)id;
        s->tsi_val[i] = (float)nv;
        s->tsi_interval[i] = interval;
        s->tsi_timer[i] = interval;
        s->tsi_reset[i] = E->reset_on_hit;
        s->tsi_stacks[i] = 0.0f;
        break;
    }
    case BT_ITEMEFF_PERCENT_DAMAGE:
        /* percent_damage_effect.gd:46-47 apply(): the effect is pushed into
         * the player's enemy_percent_damage_taken BUCKET (RunData
         * effects[custom_key_hash]); the ENEMY's effect behavior
         * (percent_damage_taken_enemy_effect_behavior.gd) reads that bucket,
         * gates it by the hit's scaling stats, accumulates stacks with
         * max_stacks/max_procs and feeds get_bonus_damage into the single
         * enemy-damage formula.  nv is the curse-transformed value
         * (dlc_1_data.gd:261 _boost_effect_value_positively).  A repeat copy
         * of the same row stacks in the bucket, exactly like every other
         * bucket key; the retired player-scoped pd_* temp-stat reading was
         * the wrong pool (the debuff belongs to the ENEMY, not the player). */
        bt_scalar_bucket_register(s, row, nv, 0);
        break;
    case BT_ITEMEFF_SWAP_MAX_MIN_STAT: {
        /* swap_max_min_stat_effect.gd:17-35: each stat's PERMANENT raw is set
         * so its effective Utils.get_stat becomes the other stat's current
         * effective value, keeping this stat's own temp/link layers
         * (new_permanent = (other_eff - own_temp_eff - own_link_eff)/own_gain).
         * Under curse an extra axolotl_stats effect is added to both. */
        // swap_max_min_stat_effect.gd:65-90 breaks ties in ItemService.stats order.
        const unsigned char primary[] = {2, 15, 9, 4, 8, 16, 12, 0, 1, 17, 10, 6, 5, 18, 7, 3};
        int a = -1, b = -1;
        for (int i = 0; i < 16; ++i) {
            int stat = primary[i];
            float value = bt_core_stat_read(s, stat);
            if (value <= 0.0f) continue;
            if (a < 0 || value < bt_core_stat_read(s, a)) a = stat;
            if (b < 0 || value > bt_core_stat_read(s, b)) b = stat;
        }
        if (a < 0) a = b = 0;
        if (a != b || cursed) {
            float av = bt_core_stat_read(s, a), bv = bt_core_stat_read(s, b);
            float gan = s->stat_gain[a] != 0.0f ? s->stat_gain[a] : 1.0f;
            float gbn = s->stat_gain[b] != 0.0f ? s->stat_gain[b] : 1.0f;
            float newa = (bv - (s->temp_stat[a] + s->link_stat[a]) * gan) / gan;
            float newb = (av - (s->temp_stat[b] + s->link_stat[b]) * gbn) / gbn;
            bt_core_stat_add(s, a, newa - s->stat_raw[a]);
            bt_core_stat_add(s, b, newb - s->stat_raw[b]);
            if (cursed) {
                float ax = (float)bt_curse_stat(BT_DLC1_CURSE_AXOLOTL_STATS, mod);
                bt_core_stat_add(s, a, ax);
                bt_core_stat_add(s, b, ax);
            }
        }
        break;
    }
    case BT_ITEMEFF_GAIN_STAT_FOR_KILLED_ENEMIES_WHILE_BURNING: {
        int id = bt_core_id_from_istr(E->key);
        if (id == 255) break;
        int found = -1;
        for (int i = 0; i < s->n_gwb; i++)
            if (s->gwb_row[i] == row && s->gwb_every[i] == nv &&
                s->gwb_gain[i] == nv2 && s->gwb_limit[i] == nv3) { found = i; break; }
        if (found >= 0) {
            s->gwb_count[found]++;
            break;
        }
        if (s->n_gwb >= 31) { s->stat_reg_overflow = 1; break; }
        int i = s->n_gwb++;
        s->gwb_id[i] = (unsigned char)id; s->gwb_row[i] = (unsigned short)row;
        s->gwb_count[i] = 1; s->gwb_every[i] = nv; s->gwb_gain[i] = nv2;
        s->gwb_limit[i] = nv3; s->gwb_kills[i] = 0; s->gwb_grants[i] = 0;
        break;
    }
    case BT_ITEMEFF_EXTRA_ENEMY:
        if ((E->flags & BT_ITFLAG_EXTRA_ENEMY) && E->extra_group < BT_NITEM_EXTRA_GROUPS) {
            if (s->exg_count[row] == 0 && s->n_exg_active < BT_NITEM_EFF_ROWS)
                s->exg_active[s->n_exg_active++] = row;
            s->exg_count[row]++;
            bt_row_variant_add(s, row, nv, nv2);
        }
        break;
    case BT_ITEMEFF_CHANCE_STAT_DAMAGE:
        bt_scalar_bucket_register(s, row, nv, 0);
        break;
    case BT_ITEMEFF_SLOW_TIME_WHEN_BELOW_HP: {
        int duration = E->duration_secs;
        if (cursed) duration = (int)bt_ceilf((float)duration * (1.0f + mod));
        bt_scalar_bucket_register(s, row, E->value, duration);
        break;
    }
    case BT_ITEMEFF_SPINES_ON_HIT:
        bt_scalar_bucket_register(s, row, E->value, (int)bt_roundf(mod * 100.0f));
        break;
    case BT_ITEMEFF_PROJECTILE:
        if (E->key == BT_ISTR_ALIEN_EYES || E->key == BT_ISTR_PROJECTILES_ON_DEATH)
            bt_scalar_bucket_register(s, row, nv, (int)bt_roundf((cursed ? mod : 0.0f) * 100.0f));
        else
            if (row_only) bt_add_projectile_emitter_row(s, row, cursed ? mod : 0.0f);
            else bt_add_projectile_emitter(s, it, cursed ? mod : 0.0f);
        break;
    case BT_ITEMEFF_CHARM:
    case BT_ITEMEFF_DOUBLE_VALUE:
    case BT_ITEMEFF_DOUBLE_KEY_VALUE: {
        if (E->opcode == BT_ITEMEFF_DOUBLE_VALUE && E->key == BT_ISTR_GOLD &&
            E->custom_key == BT_ISTR_GAIN_STAT_FOR_EVERY_STEP_AFTER_EQUIP) {
            s->gold_step_value += nv;
            s->gold_step_interval = nv2;
            break;
        }
        if (E->opcode == BT_ITEMEFF_DOUBLE_VALUE && E->key == BT_ISTR_PERCENT_MATERIALS &&
            E->custom_key == BT_ISTR_TEMP_STATS_WHILE_NOT_MOVING) {
            bt_scalar_bucket_register(s, row, nv, 0);
            break;
        }
        if (s->bk_count[row] == 0 && s->n_bk_active < BT_NITEM_EFF_ROWS)
            s->bk_active[s->n_bk_active++] = row;
        s->bk_count[row]++;
        bt_row_variant_add(s, row, nv, nv2);
        break;
    }
    default:
        break;
    }
}

BT_HD static int bt_consumable_copy_type(unsigned short it) {
    if (it == BT_ITEM_IDX_MIRROR) return 0;
    if (it == BT_ITEM_IDX_GOLDFISH) return 1;
    if (it == BT_ITEM_IDX_HOURGLASS) return 2;
    if (it == BT_ITEM_IDX_LIFEFORM_SCANNER) return 3;
    return -1;
}

BT_HD static void bt_apply_item(BT_DEVICE BtState* s, unsigned short it) {
    bt_apply_item_effects(s, it, 0);
}

BT_HD static void bt_apply_item_effects(BT_DEVICE BtState* s, unsigned short it, int fixed_curse) {
    BT_CONST_PTR(BtItem) item = &BT_ITEMS[it];
    float before[BT_NSTATS];
    for (int q = 0; q < BT_NSTATS; q++) before[q] = bt_core_stat_read(s, q);
    int curse_effect_present = 0;
    int consumed = bt_consumable_copy_type(it);
    BtShopItemCopy copy = {0, 0, 0, 0};
    /* ItemData pool bookkeeping: one owned copy per acquisition. A counter that
     * would wrap sets curse_overflow (explicit, never a silent loss). */
    s->item_owned[it]++;
    if (s->curse_apply) s->item_cursed_owned[it]++;
    /* Ordered dispatch over the top-level effect graph (BT_ITEM_EFF_INDEX order
     * == the source `effects` array order). Under curse each top-level effect
     * draws its own modifier (dlc_1_data.gd:82), exactly like the source. */
    for (int e = 0; e < (int)item->eff_count; e++) {
        unsigned short row = (unsigned short)BT_ITEM_EFF_INDEX[item->eff_first + e];
        BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[row];
        int cursed = s->curse_apply;
        float mod = 0.0f;
        if (cursed) {
            // run_data.gd:2404、dlc_1_data.gd:416–420，初始诅咒道具按第 0 波计算且不抽样。
            mod = fixed_curse ? (BT_DLC1_CURSE_CURSED_ITEM_BASE_PERCENT_MODIFIER -
                                 BT_DLC1_CURSE_CURSED_ITEM_PERCENT_MODIFIER_INCREASE_EACH_WAVE) / 100.0f
                              : bt_curse_modifier(s);
            if (mod > s->curse_maxmod) s->curse_maxmod = mod;
        }
        /* boosted value/value2 for this effect (identity when not cursed) */
        int nv = E->value, nv2 = E->value2, nv3 = E->value3;
        if (cursed) {
            float em = mod;
            if ((it == BT_ITEM_IDX_BABY_GECKO && E->key == BT_ISTR_STAT_RANGE) ||
                (it == BT_ITEM_IDX_POTION && E->key == BT_ISTR_STAT_HP_REGENERATION) ||
                it == BT_ITEM_IDX_PILE_OF_BOOKS || it == BT_ITEM_IDX_POCKET_FACTORY)
                em = mod * BT_DLC1_CURSE_INCREASE_FACTOR_FOR_MEDIOCRE_BOOSTS;   /* :244 */
            if (E->key == BT_ISTR_DODGE_CAP) {
                nv = bt_rng_randi_range(&s->utils_rng, 72, 76);
            } else if (it == BT_ITEM_IDX_WILL_O_THE_WISP && E->key == BT_ISTR_STAT_ELEMENTAL_DAMAGE) {
                nv = bt_rng_randi_range(&s->utils_rng, 16, 25);
                nv3 = bt_rng_randi_range(&s->utils_rng, 5, 7);
            } else if (it == BT_ITEM_IDX_CANDY_BAG && E->key == BT_ISTR_EXTRA_ELITE_NEXT_WAVE_CHANCE) {
                nv = E->value;
            } else if (E->key == BT_ISTR_ITEM_LIFEFORM_SCANNER) {
                nv = E->value;
            } else if (E->key == BT_ISTR_FOSSIL_COUNT) {
                nv = E->text_key == BT_ISTR_EFFECT_MUTATION_COUNTS_AS_FOSSIL ? 2 : E->value;
            } else if (E->key == BT_ISTR_BURNING_STACKS) {
                bt_core_stat_add(s, 8, em >= 0.5f ? 3.0f : 2.0f);
            } else if (E->key == BT_ISTR_DAMAGE_TAKEN_ON_MATERIALS) {
                bt_core_stat_add(s, 2, em >= 0.5f ? 3.0f : 2.0f);
            } else if (E->key == BT_ISTR_HP_START_NEXT_WAVE) {
                nv = -100;
            } else if (E->key == BT_ISTR_JELLYSHIELD_COUNT) {
                bt_core_stat_add(s, 2, (float)bt_curse_stat(1.0f, em));         /* +ceil(1*(1+mod)) armor */
            } else if (E->key == BT_ISTR_HIT_PROTECTION) {
                nv = 2;
            } else if (E->key == BT_ISTR_ONE_SHOT_TREES || E->key == BT_ISTR_TREE_TURRETS) {
                s->scalar_effect[BT_ISTR_TREES] += 1.0f;
            } else if (E->key == BT_ISTR_INSTANT_GOLD_ATTRACTING && E->value == 100) {
                bt_core_stat_add(s, 4, (float)bt_curse_stat(BT_DLC1_CURSE_SIFDS_RELIC_DODGE, em));
            } else if (E->key == BT_ISTR_HP_REGEN_BONUS) {
                float b = bt_curse_value_f((float)E->value2, E->sign, em, 1, BT_SIGN_POSITIVE);
                nv2 = (int)(b > 90.0f ? 90.0f : b);
            } else if (E->key == BT_ISTR_ITEM_MIRROR) {
                copy.price = (int)bt_curse_value_f(BT_DLC1_CURSE_MIRROR_ITEM_PRICE,
                    BT_SIGN_POSITIVE, em, 0, BT_SIGN_POSITIVE);
                s->scalar_effect[BT_ISTR_ITEMS_PRICE] += (float)copy.price;
            } else {
                int ovr = 0, ovr_sign = BT_SIGN_POSITIVE;
                if (bt_eff_is(E, BT_ISTR_CONSUMABLE_HEAL_OVER_TIME)) {
                    ovr = 1; ovr_sign = BT_SIGN_NEUTRAL;
                    bt_core_stat_add(s, 1, (float)bt_curse_stat(BT_DLC1_CURSE_JERKY_HP_REGEN, em));
                } else if (E->key == BT_ISTR_KNOCKBACK_AURA) { ovr = 1; ovr_sign = BT_SIGN_NEGATIVE; }
                else if (E->key == BT_ISTR_MODIFY_EVERY_X_PROJECTILE) { ovr = 1; ovr_sign = BT_SIGN_NEGATIVE; }
                else if (it == BT_ITEM_IDX_ESTYS_COUCH && E->key == BT_ISTR_STAT_SPEED) { ovr = 1; ovr_sign = BT_SIGN_POSITIVE; }
                else if (bt_eff_is(E, BT_ISTR_UPGRADE_RANDOM_WEAPON))
                    bt_core_stat_add(s, 2, (float)bt_curse_stat(BT_DLC1_CURSE_ANVIL_ARMOR, em));
                else if (bt_eff_is(E, BT_ISTR_EXTRA_ITEM_IN_CRATE) && E->key == BT_ISTR_RANDOM)
                    bt_core_stat_add(s, 10, (float)bt_curse_stat(BT_DLC1_CURSE_TREASURE_MAP_LUCK, em));
                nv = bt_curse_value(E->value, E->sign, em, ovr, ovr_sign);
                if (bt_eff_is(E, BT_ISTR_CONSUMABLE_STATS_WHILE_MAX))
                    nv2 = bt_curse_value(E->value2, E->sign, em, ovr, ovr_sign);
                else if (E->key == BT_ISTR_REMOVE_SPEED)
                    nv2 = nv * 4;
                else if (E->key == BT_ISTR_BURNING_ENEMY_HP_PERCENT_DAMAGE ||
                         E->key == BT_ISTR_GIANT_CRIT_DAMAGE)
                    nv2 = nv / 10;
                /* NOTE: the source also lists bonus_current_health_damage_hash here,
                 * but that hash is not interned by extract_items.py (no shipped
                 * item uses it), so BONUS_DAMAGE_AGAINST_TARGETS_ABOVE_HP keeps its
                 * own value2 threshold instead of value/10. */
                else if (E->key == BT_ISTR_GOLD_ON_CRIT_KILL) {
                    if (nv > 100) nv = 100;
                    if (it == BT_ITEM_IDX_HUNTING_TROPHY)
                        bt_core_stat_add(s, 9, (float)bt_curse_stat(BT_DLC1_CURSE_HUNTING_TROPHY_CRIT_CHANCE, em));
                }
            }
        }
        if (it == BT_ITEM_IDX_LIFEFORM_SCANNER && E->key == BT_ISTR_KNOCKBACK)
            copy.modifier = nv;
        if (consumed >= 0 && E->key == BT_ISTR_HP_START_NEXT_WAVE) copy.hp_start += nv;
        bt_apply_effect_row(s, it, row, nv, nv2, nv3, cursed, mod, &copy, consumed,
                            &curse_effect_present, 0);
    }
    s->dmg_stat = s->melee + s->ranged + s->elemental;
    /* #6 gain_stat_for_equipped_item_with_stat: [stat, delta, stat2, 0] -- when
     * this item raised stat2, add delta to stat (run_data.gd:1895-1907). */
    for (int a = 0; a < s->n_bk_active; a++) {
        int row = (int)s->bk_active[a];
        BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[row];
        if (!bt_eff_is(E, BT_ISTR_GAIN_STAT_FOR_EQUIPPED_ITEM_WITH_STAT)) continue;
        int t = bt_core_id_from_istr(E->key);
        int s2 = bt_core_id_from_istr(E->aux_key);
        if (t == 255 || s2 == 255) continue;
        if (bt_core_stat_read(s, s2) > before[s2])
            bt_core_stat_add(s, t, bt_row_sum_v(s, row, E));
    }
    /* run_data.gd:850-852 add_item: update_item_related_effects runs after
     * apply_item_effects and BEFORE LinkedStats.reset_player, so the recomputed
     * permanent layer feeds the links (bt_recompute_links below). */
    bt_item_wbonus_refresh(s);
    bt_recompute_links(s);   /* LinkedStats.reset_player: after the whole item */
    if (item->proc_d > 0.0f) {
        s->proc_chance = (float)item->proc_c > s->proc_chance ? (float)item->proc_c : s->proc_chance;
        s->proc_dmg += item->proc_d;
    }
    if (s->curse_apply && !curse_effect_present) {
        /* dlc_1_data.gd:340-343: curse gain = round(max(1, 0.04*value*(1+maxmod)))
         * appended only when the item did not already carry a stat_curse effect. */
        float cv = BT_DLC1_CURSE_CURSE_PER_ITEM_VALUE * (float)item->price *
                   (1.0f + s->curse_maxmod);
        if (cv < 1.0f) cv = 1.0f;
        bt_core_stat_add(s, 13, bt_roundf(cv));
        copy.curse = (int)bt_roundf(cv);
    }
    if (consumed >= 0) {
        int count = s->shop_copy_count[consumed];
        if (count == BT_MAX_PENDING) s->curse_overflow = 1;
        else {
            int slot = (s->shop_copy_head[consumed] + count) % BT_MAX_PENDING;
            if (consumed == 3) {
                if ((unsigned int)copy.curse > 255 || (unsigned int)copy.modifier > 255) s->curse_overflow = 1;
                s->scanner_curse[slot] = (unsigned char)copy.curse;
                s->scanner_knockback[slot] = (unsigned char)copy.modifier;
            } else s->shop_copies[consumed][slot] = copy;
            s->shop_copy_count[consumed]++;
        }
    }
}

/* run_data.gd:857-875. Only these consumable shop items can be removed by the
 * action contract (there is no recycle action). Preserve acquisition order,
 * including curse-derived price, curse, and starting-health contributions. */
BT_HD static void bt_item_remove(BT_DEVICE BtState* s, unsigned short it) {
    int type = bt_consumable_copy_type(it);
    if (type < 0 || !s->item_owned[it] || !s->shop_copy_count[type]) {
        s->curse_overflow = 1;
        return;
    }
    int head = s->shop_copy_head[type];
    BtShopItemCopy copy = {0, 0, 0, 0};
    if (type == 3) {
        copy.curse = s->scanner_curse[head];
        copy.modifier = s->scanner_knockback[head];
    } else copy = s->shop_copies[type][head];
    s->shop_copy_head[type] = (s->shop_copy_head[type] + 1) % BT_MAX_PENDING;
    s->shop_copy_count[type]--;
    s->item_owned[it]--;
    if (s->item_mutant_owned[it] > s->item_owned[it]) s->item_mutant_owned[it] = s->item_owned[it];
    if (s->item_cursed_owned[it] > s->item_owned[it]) s->item_cursed_owned[it] = s->item_owned[it];
    s->scalar_effect[BT_ISTR_ITEMS_PRICE] -= (float)copy.price;
    s->scalar_effect[BT_ISTR_HP_START_NEXT_WAVE] -= (float)copy.hp_start;
    bt_core_stat_add(s, 13, -(float)copy.curse);
    if (type == 2) s->scalar_effect[BT_ISTR_ITEM_HOURGLASS] -= 1.0f;
    if (it == BT_ITEM_IDX_LIFEFORM_SCANNER) {
        s->scalar_effect[BT_ISTR_ITEM_LIFEFORM_SCANNER] -= 1.0f;
        s->scalar_effect[BT_ISTR_KNOCKBACK] -= (float)copy.modifier;
    }
    BT_CONST_PTR(BtItem) item = &BT_ITEMS[it];
    for (int e = 0; e < item->eff_count; e++) {
        int row = BT_ITEM_EFF_INDEX[item->eff_first + e];
        BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[row];
        if (E->custom_key != BT_ISTR_DUPLICATE_ITEM &&
                E->custom_key != BT_ISTR_INCREASE_TIER_ON_REROLL) continue;
        for (int v = 0; v < s->nvar[row]; v++) {
            if (bt_rvar(s,row)[v].value2 != copy.modifier) continue;
            if (--bt_rvar(s,row)[v].count == 0) {
                for (int w = v + 1; w < s->nvar[row]; w++)
                    bt_rvar(s,row)[w - 1] = bt_rvar(s,row)[w];
                s->nvar[row]--;
            }
            break;
        }
        if (s->bk_count[row] > 0) s->bk_count[row]--;
        if (s->bk_count[row] == 0) {
            int w = 0;
            for (int a = 0; a < s->n_bk_active; a++)
                if (s->bk_active[a] != row) s->bk_active[w++] = s->bk_active[a];
            s->n_bk_active = w;
        }
    }
    bt_recompute_links(s);
    if (item->replaced_by != BT_ITEM_NONE) {
        unsigned char cursed = s->curse_apply;
        float maxmod = s->curse_maxmod;
        s->curse_apply = 0; s->curse_maxmod = 0.0f;
        bt_apply_item(s, item->replaced_by);
        s->curse_apply = cursed; s->curse_maxmod = maxmod;
    }
}
/* ---------------------------------------------------------------------------
 * Enemy attack behaviours (each kind's attack_behaviors script) + projectile shapes.
 * ------------------------------------------------------------------------- */
#define BT_PI 3.14159265f

/* pillar/slash hitbox windows (brotato_combat.h).  A slash is a SHAPE whose
 * AnimationPlayer method keys enable the hitbox at 0.48 s and disable it at
 * 0.60 s (measured: the enabled window covers the physics frames whose visible
 * animation position is in [0.48, 0.60), i.e. the 0.6 key has already disabled
 * it), and `stop` fires at 0.63 s.  Both slash scenes share the keyframe grid. */
BT_HD static int bt_proj_shape_active(int shape, float age) {
    if (shape == BT_SHAPE_PILLAR) return (age >= BT_PILLAR_ON && age <= BT_PILLAR_OFF) ? 1 : 0;
    if (BT_SHAPE_IS_LASER(shape))
        return (age >= ((float)BT_LASER_ON_FRAMES - 0.5f) * BT_DT &&
                age < ((float)BT_LASER_STOP_FRAMES - 0.5f) * BT_DT) ? 1 : 0;
    if (shape == BT_SHAPE_SLASH || shape == BT_SHAPE_SLASH2)
        return (age >= BT_SLASH_ON && age < BT_SLASH_OFF) ? 1 : 0;
    return 1;
}
BT_HD static float bt_proj_shape_stop(int shape) {
    if (shape == BT_SHAPE_PILLAR) return BT_PILLAR_STOP;
    if (shape == BT_SHAPE_SLASH || shape == BT_SHAPE_SLASH2) return BT_SLASH_STOP;
    if (BT_SHAPE_IS_LASER(shape)) return ((float)BT_LASER_STOP_FRAMES - 0.5f) * BT_DT;
    return -1.0f;   /* circle bullets: only the leaving-screen rule stops them */
}
BT_HD static int bt_proj_shape_leaves(int shape) {
    /* slash_projectile.tscn:146 destroy_on_leaving_screen = false */
    return (shape == BT_SHAPE_SLASH || shape == BT_SHAPE_SLASH2 || BT_SHAPE_IS_LASER(shape)) ? 0 : 1;
}
/* radius (circle/pillar) or half extents (slash) + root-local shape offset.
 * Takes the geometry scalars by value so the caller may pass either a table row
 * or a thread-local override without mixing MSL address spaces. */
BT_HD static void bt_proj_shape_geom(int shape, float pr, float phx, float phy,
                                     BT_THREAD float* rad, BT_THREAD float* hx, BT_THREAD float* hy,
                                     BT_THREAD float* ox, BT_THREAD float* oy) {
    float r = pr > 0.0f ? pr : BT_PROJ_R_DEFAULT;
    *rad = 0.0f; *hx = 0.0f; *hy = 0.0f; *ox = 0.0f; *oy = 0.0f;
    if (shape == BT_SHAPE_SLASH || shape == BT_SHAPE_SLASH2) {
        /* the shape's half extents are CONSTANT for the whole sweep (the
         * scene's extents track never applies -- brotato_combat.h bt_slash_shape) */
        *hx = phx > 0.0f ? phx : 16.0f;
        *hy = phy > 0.0f ? phy : 9.0f;
        *ox = BT_SLASH_OFF_X; *oy = BT_SLASH_OFF_Y;
    } else if (shape == BT_SHAPE_PILLAR) {
        *rad = r; *ox = BT_PILLAR_OFF_X; *oy = BT_PILLAR_OFF_Y;
    } else if (BT_SHAPE_IS_LASER(shape)) {
        *rad = r; *hx = phx; *hy = phy;
        *ox = shape == BT_SHAPE_LASER_CENTER ? 0.0f : BT_LASER_OFF_X;
    } else {
        *rad = r;
    }
}

/* The rotated Hitbox rectangle of a slash (animated sweep) or a laser (fixed):
 * its centre in the projectile root's local frame and its half extents. */
BT_HD static int bt_proj_rect(BT_DEVICE BtState* s, int p, BT_THREAD float* lx0, BT_THREAD float* ly0,
                              BT_THREAD float* hx, BT_THREAD float* hy) {
    int sh = s->prshape[p];
    if (sh == BT_SHAPE_SLASH || sh == BT_SHAPE_SLASH2) {
        bt_slash_shape(sh, s->prage[p], lx0, ly0, hx, hy);
        return 1;
    }
    if (BT_SHAPE_IS_LASER(sh)) {
        /* the beam starts at the origin: its centre sits one half length ahead */
        *lx0 = sh == BT_SHAPE_LASER_CENTER ? 0.0f : s->prhx[p];
        *ly0 = 0.0f;
        *hx = s->prhx[p]; *hy = s->prhy[p];
        return 1;
    }
    return 0;
}

/* Projectile vs player Hurtbox (21 @ (0,-12)): discrete overlap, current
 * transform only (projectile.tscn is a Hitbox Area2D; no swept test). */
BT_HD static int bt_proj_hits_player(BT_DEVICE BtState* s, int p) {
    /* RunData.invulnerable: the player's Hurtbox is disabled (player.gd:114-115
     * disable_hurtbox), so an enemy projectile's Hitbox never REPORTS it -- the
     * shot neither queues a hit nor stops (EnemyProjectile._on_Hitbox_hit_something
     * -> stop() runs only from the reported pair).  No draw, no damage. */
    if (s->invulnerable) return 0;
    if (s->p_hurtbox_frames > 0.0f) return 0;
    float px = s->px, py = s->py + BT_PLAYER_HURT_Y;
    float cx = s->prx[p], cy = s->pry[p];
    int sh = s->prshape[p];
    float lx0, ly0, hx, hy;
    if (bt_proj_rect(s, p, &lx0, &ly0, &hx, &hy)) {
        float sc = bt_cosf(s->prrot[p]), ss = bt_sinf(s->prrot[p]);
        float ox = cx + (sc * lx0 - ss * ly0);
        float oy = cy + (ss * lx0 + sc * ly0);
        float dx = px - ox, dy = py - oy;
        float lx = sc * dx + ss * dy;
        float ly = -ss * dx + sc * dy;
        float qx = lx < -hx ? -hx : (lx > hx ? hx : lx);
        float qy = ly < -hy ? -hy : (ly > hy ? hy : ly);
        float ex = lx - qx, ey = ly - qy;
        return (ex * ex + ey * ey) <= BT_PLAYER_HURT_R * BT_PLAYER_HURT_R ? 1 : 0;
    }
    float ox = (sh == BT_SHAPE_PILLAR) ? BT_PILLAR_OFF_X : 0.0f;
    float oy = (sh == BT_SHAPE_PILLAR) ? BT_PILLAR_OFF_Y : 0.0f;
    float dx = (cx + ox) - px, dy = (cy + oy) - py;
    float rr = s->prrad[p] + BT_PLAYER_HURT_R;
    return (dx * dx + dy * dy) <= rr * rr ? 1 : 0;
}

/* Friendly (pet/turret) projectile vs an enemy's hurtbox circle. The core
 * takes the projectile centre explicitly so a parallel candidate pre-scan can
 * evaluate the SAME predicate at the projectile's predicted post-motion centre
 * (btf_combat_phase_eproj) without writing the state first. bt_proj_hits_enemy
 * is the unchanged serial call site. */
BT_HD static int bt_proj_hits_enemy_at(BT_DEVICE BtState* s, int p, int j, float cx, float cy) {
    BT_CONST_PTR(BtBodyPhysics) G = bt_kgeom(s, j);
    float px = s->ex[j] + G->hurt_x, py = s->ey[j] + G->hurt_y;
    int sh = s->prshape[p];
    float lx0, ly0, hx, hy;
    if (bt_proj_rect(s, p, &lx0, &ly0, &hx, &hy)) {
        float sc = bt_cosf(s->prrot[p]), ss = bt_sinf(s->prrot[p]);
        float ox = cx + (sc * lx0 - ss * ly0);
        float oy = cy + (ss * lx0 + sc * ly0);
        float dx = px - ox, dy = py - oy;
        float lx = sc * dx + ss * dy, ly = -ss * dx + sc * dy;
        float qx = lx < -hx ? -hx : (lx > hx ? hx : lx);
        float qy = ly < -hy ? -hy : (ly > hy ? hy : ly);
        float ex = lx - qx, ey = ly - qy;
        return (ex * ex + ey * ey) <= G->hurt_radius * G->hurt_radius ? 1 : 0;
    }
    float ox = (sh == BT_SHAPE_PILLAR) ? BT_PILLAR_OFF_X : 0.0f;
    float oy = (sh == BT_SHAPE_PILLAR) ? BT_PILLAR_OFF_Y : 0.0f;
    return bt_phys_shape_overlap(bt_v2(cx + ox, cy + oy), s->prrad[p], 0.0f, 0.0f,
                                BT_PHYS_SHAPE_CIRCLE,
                                bt_v2(px, py), G->hurt_radius, G->hurt_height, G->hurt_rotation,
                                G->hurt_shape ? BT_PHYS_SHAPE_CAPSULE : BT_PHYS_SHAPE_CIRCLE,
                                0);
}

/* charm_enemy_effect_behavior.gd:88-91 redirects lasers without pet effects. */
BT_HD static BtShotEffects bt_projectile_effects(BT_DEVICE const BtState* s, int i) {
    if (!BT_SHAPE_IS_LASER(s->prshape[i])) return s->pr_data[i].shot;
    BtShotEffects empty = {0, 0, 0, 0, 0};
    return empty;
}

BT_HD static int bt_proj_hits_enemy(BT_DEVICE BtState* s, int p, int j) {
    return bt_proj_hits_enemy_at(s, p, j, s->prx[p], s->pry[p]);
}

/* Spawn a projectile into the first free slot. Returns that slot index, or -1
 * when every BT_MAX_PROJ slot is live (callers that only check truthiness keep
 * working: a slot index is 0 only for slot 0, so callers must test `>= 0`).
 * A recycled slot keeps whatever the previous occupant wrote, so the burning and
 * crit the owner carries (prburn_* and prcrit_*, written by the pet fire block)
 * are cleared here for every spawn -- an enemy shot must never look like a
 * burning or critting pet shot. */
BT_HD static int bt_spawn_projectile(BT_DEVICE BtState* s, float x, float y, float rot, float spd,
                                     double dmg, int shape, float rad, float hx, float hy, float prot,
                                     int friendly) {
    int pj = -1;
    for (int q = 0; q < BT_MAX_PROJ; q++) if (!s->pralive[q]) { pj = q; break; }
    if (pj < 0) {
        /* Loud pool exhaustion (same contract as pend_overflow): the shot is
         * dropped, but never silently -- the flag is the assertion surface and
         * pr_dropped counts how many spawns the pool could not host.
         * BT_MAX_PROJ is sized from the measured endless peak
         * (tests/brotato_state_size.cpp occupancy mode) with headroom, so a set
         * flag means the pool is undersized for this workload. */
        s->pr_overflow = 1;
        s->pr_dropped++;
        s->projectile_truncations++;
        return -1;
    }
    s->prfriendly[pj] = (unsigned char)(friendly ? 1 : 0);
    s->pr_summon[pj] = 0;
    s->pr_pet[pj] = 0;      /* only the pet fire block sets this (fly reaction) */
    s->pr_data[pj].shot.burn_chance = 0.0f;
    s->pr_data[pj].shot.burn_dmg = 0.0f;
    s->pr_data[pj].shot.burn_dur = 0.0f;
    s->pr_data[pj].shot.crit_chance = 0.0f;
    s->pr_data[pj].shot.crit_dmg = 0.0f;
    s->pr_expl[pj] = BT_ITEM_EFF_NONE;   /* no carried explosion until the owner names one */
    s->prsrc[pj] = 0xFFFFu;     /* no source enemy until an enemy shot names one */
    s->pr_evo[pj] = 0;
    s->prx[pj] = x; s->pry[pj] = y;
    s->prvx[pj] = bt_cosf(rot) * spd;
    s->prvy[pj] = bt_sinf(rot) * spd;
    /* rotation is only written when rotate_projectile is set (shooting_attack_behavior.gd:198-199) */
    s->prdmg[pj] = dmg; s->prrot[pj] = prot; s->prage[pj] = 0.0f;
    s->prshape[pj] = (unsigned char)shape;
    s->pr_bhgen[pj] = (unsigned char)BT_BH_NOT_HELL;
    s->prrad[pj] = rad; s->prhx[pj] = hx; s->prhy[pj] = hy;
    s->pralive[pj] = 1;
    if (pj >= (int)s->pr_used) s->pr_used = (unsigned short)(pj + 1);
    s->prcre[pj] = ++s->pr_cre_next;   /* creation ordinal */
#ifdef BT_SHOT_OBSERVER
    if (!friendly && shape != BT_SHAPE_ORBIT) BT_SHOT_OBSERVER(s);
#endif
    return pj;
}

BT_HD static void bt_enemy_charm_target(BT_DEVICE BtState* s, int slot,
                                        BT_THREAD float* tx, BT_THREAD float* ty);
BT_HD static BtVec2 bt_mov_rand_pos(BT_DEVICE BtState* s, int kind);

/* shooting_attack_behavior.gd:83-155 shoot(), with every flag from the table.
 * `A` is taken BY VALUE so a thread-local state override and a constant table
 * row share one code path without mixing MSL address spaces. */
BT_HD static void bt_fire_shot_phase(BT_DEVICE BtState* s, int i, BtAttack A,
                                     float mvx, float mvy, int animation_key) {
    if (s->e_speed_event_long[i]) {
        BT_CONST_PTR(BtSpeedEvents) V = &BT_KIND_SPEED_EVENTS[s->ekind[i]];
        short pct = s->estate[i] == 0xFF ? V->idle_pct : V->state_pct;
        s->espd[i] = bt_enemy_slot_speed(s, i, (float)bt_kunit(s, i)->speed + s->espeed_rand[i], (float)pct);
        s->e_speed_event_long[i] = 0;
    }
    int nproj = A.nproj ? (int)A.nproj : 1;
    float ex = s->ex[i], ey = s->ey[i];
    /* enemy.gd:148-151 set_attack_behavior_damage: a ShootingAttackBehavior's
     * projectile_damage = get_final_enemy_damage(base_damage(wave), percent)
     * (brotato_enemy_modifiers.h -- the same path the contact hitbox uses). */
    double dmg = bt_enemy_final_damage(s, A.damage + A.damage_grow * (float)(s->wave - 1), s->e_dmg_pct[i]);
    if (dmg < 1.0f) dmg = 1.0f;

    /* shooting_attack_behavior.gd:111-307 shoot(), in source order.  target_pos
     * is ONE function-scope variable: the shoot_away/towards/from_proj_pos
     * branches overwrite it, and the next projectile's spawn position and
     * base angle read the overwritten value. */
    float tx = s->px, ty = s->py;
    float base_rand = bt_rand_range(s, -A.base_dir_rand, A.base_dir_rand);
    if (A.base_dir_const) {
        if (A.alt_base_dir_spread)
            base_rand = (s->elastspread[i] < 0.0f) ? A.base_dir_rand : -A.base_dir_rand;
        else
            base_rand = (bt_rng_bounded(&s->rng, 2u) == 0u) ? -A.base_dir_rand : A.base_dir_rand;
        s->elastspread[i] = base_rand;
    }
    if (A.shoot_in_unit_dir) { tx = ex + mvx; ty = ey + mvy; }

    int shape = (int)A.proj_shape;
    float rad, hx, hy, sox, soy;
    bt_proj_shape_geom(shape, A.proj_radius, A.proj_half_x, A.proj_half_y, &rad, &hx, &hy, &sox, &soy);

    float base_pos = 0.0f;
    if (A.constant_spread_rand_base_pos > 0.0f)
        base_pos = bt_rand_range(s, 0.0f, A.constant_spread_rand_base_pos);
    float rand_rot = bt_rand_range(s, -A.random_rotation, A.random_rotation);
    /* projectile_spawn_spread / 2 is an int division */
    float half_spread = (float)((int)A.spawn_spread / 2);

    for (int k = 0; k < nproj; k++) {
        int has_deg = A.n_degrees > 0 && k < (int)A.n_degrees &&
                      (int)A.degree_first + k < BT_NDEGREES;
        float deg = has_deg ? BT_ATTACK_DEGREES[(int)A.degree_first + k] * (BT_PI / 180.0f) : 0.0f;
        /* get_projectile_spawn_pos (:240-279) */
        float posx = ex, posy = ey;
        if (A.spawn_target) { posx = tx; posy = ty; }
        if (A.spawn_only_borders) {
            float a = bt_rand_range(s, 0.0f, 2.0f * BT_PI);
            if (A.spread_const) a = base_pos + (float)k * (2.0f * BT_PI / (float)nproj);
            if (has_deg) a = deg + bt_atan2f(ty - ey, tx - ex);
            posx += bt_cosf(a) * half_spread;
            posy += bt_sinf(a) * half_spread;
        } else if (!A.atleast_one_on_target || k != 0) {
            posx = bt_rand_range(s, posx - half_spread, posx + half_spread);
            posy = bt_rand_range(s, posy - half_spread, posy + half_spread);
            float a = bt_rand_range(s, 0.0f, 2.0f * BT_PI);
            if (has_deg && A.use_specific_angle) {
                a = deg + bt_atan2f(ty - ey, tx - ex);
                posx += bt_cosf(a) * half_spread;
                posy += bt_sinf(a) * half_spread;
            }
        }
        if (A.use_transform_offset) {
            posy += A.node_y;
            posx += tx < ex ? -A.node_x : A.node_x;
        }
        float base_rot = (A.aim_from_unit || (A.spawn_target && A.spawn_only_borders))
            ? bt_atan2f(ty - ey, tx - ex) : bt_atan2f(ty - posy, tx - posx);
        base_rot += base_rand;
        float rot = base_rot;
        if (A.parallel) {
            /* :167-181: offset along the shot and across it, angle lerped */
            float fx = bt_cosf(base_rot), fy = bt_sinf(base_rot);
            posx += fx * A.fwd_off; posy += fy * A.fwd_off;
            float sx = fy, sy = -fx;                       /* Vector2.tangent() */
            float sl = bt_sqrtf(sx * sx + sy * sy);
            if (sl > 0.0f) { sx /= sl; sy /= sl; }
            float lane = ((float)k - (float)(nproj - 1) * 0.5f) * A.par_spacing;
            posx += sx * lane; posy += sy * lane;
            float tt = (float)k / (float)(nproj - 1 > 1 ? nproj - 1 : 1);
            rot += -A.par_angle_off + (2.0f * A.par_angle_off) * tt;
        } else {
            rot = bt_rand_range(s, base_rot - A.spread, base_rot + A.spread);
            if (has_deg && A.use_specific_angle) rot = deg;
            if (A.spread_const && nproj > 1) {
                float chunk = (2.0f * A.spread) / (float)(nproj - 1);
                rot = (base_rot - A.spread) + (float)k * chunk;
            }
        }
        float spd = (float)A.pspeed;
        if (A.random_dir) rot = bt_rand_range(s, -BT_PI, BT_PI);
        /* get_new_target_pos (:233-236): rotate target_pos about the unit */
        if (A.shoot_away_from_unit) {
            tx = posx; ty = posy;
            if (rand_rot != 0.0f) {
                float ddx = tx - ex, ddy = ty - ey, len = bt_sqrtf(ddx * ddx + ddy * ddy);
                float ang = bt_atan2f(ddy, ddx) + rand_rot;
                tx = ex + bt_cosf(ang) * len; ty = ey + bt_sinf(ang) * len;
            }
            rot = bt_atan2f(ty - ey, tx - ex);
        }
        if (A.shoot_towards_unit) {
            tx = ex; ty = ey;          /* rotating the unit about itself keeps it */
            rot = bt_atan2f(ty - posy, tx - posx);
        }
        if (A.shoot_from_proj_pos) {
            tx = s->px; ty = s->py;
            if (rand_rot != 0.0f) {
                float ddx = tx - ex, ddy = ty - ey, len = bt_sqrtf(ddx * ddx + ddy * ddy);
                float ang = bt_atan2f(ddy, ddx) + rand_rot;
                tx = ex + bt_cosf(ang) * len; ty = ey + bt_sinf(ang) * len;
            }
            rot = bt_atan2f(ty - posy, tx - posx);
        }
        if (A.speed_change_each != 0) spd += (float)A.speed_change_each * (float)k;
        /* rand_range(speed - r, speed + r) as int, drawn even when r == 0 */
        float jit = (float)A.proj_speed_rand;
        spd = (float)(int)bt_rand_range(s, spd - jit, spd + jit);
        /* :291-299 scale_projectiles_with_count scales the projectile node, i.e.
         * its Hitbox shape. */
        float scale = 1.0f;
        if (A.scale_with_count) {
            if (nproj > 1) {
                float t = (float)k / (float)(nproj - 1);
                float cd = bt_fabsf(t - 0.5f) * 2.0f;
                scale = 1.0f + (A.min_scale - 1.0f) * cd;
            }
            if (A.min_scale > 1.0f) scale = A.min_scale;
        }
        /* charm:88-91: a charmed unit's Hitbox/shots are on PET_PROJECTILES, so
         * its shots resolve on enemies (prfriendly). */
        int friendly = bt_enemy_hits_enemies(s, i);
        int pjx = bt_spawn_projectile(s, posx, posy, rot, spd, dmg, shape, rad * scale,
                                      hx * scale, hy * scale, A.rotate_proj ? rot : 0.0f, friendly);
        if (pjx >= 0) {
            s->prsrc[pjx] = (unsigned short)i;   /* dodge/riposte source */
            /* AnimationPlayer 的 shoot 回调在本帧物理节点遍历之后才添加弹体。 */
            if (animation_key && !BT_SHAPE_IS_LASER(shape)) s->prage[pjx] = -BT_DT;
            /* EnemyProjectile / AcidProjectile carry the shooter's camp; the
             * laser scenes are no Projectile */
            if (shape != BT_SHAPE_LASER && shape != BT_SHAPE_LASER_CENTER &&
                shape != BT_SHAPE_LASER_FOLLOW && !s->e_charmed[i])
                s->pr_evo[pjx] = s->eevo[i];
            /* enemy_laser.gd:31-33 offset_from_parent; enemy_laser_follow.gd:47-54
             * aims at the shooter's current_target from its own origin */
            if (shape == BT_SHAPE_LASER || shape == BT_SHAPE_LASER_CENTER) {
                s->pr_data[pjx].laser.x = posx - ex;
                s->pr_data[pjx].laser.y = posy - ey;
            }
            if (shape == BT_SHAPE_LASER_FOLLOW) {
                float tgx = s->px, tgy = s->py;
                if (s->e_charmed[i]) bt_enemy_charm_target(s, i, &tgx, &tgy);
                s->prrot[pjx] = bt_atan2f(tgy - posy, tgx - posx);
            }
        }
    }
    s->eshots[i]++;
}

BT_HD static void bt_fire_shot(BT_DEVICE BtState* s, int i, BtAttack A, float mvx, float mvy) {
    bt_fire_shot_phase(s, i, A, mvx, mvy, 0);
}

/* boss.gd:122-126 state entry: the state's movement/attack behaviours become
 * current and the root script's on_state_changed(st) runs (unit.gd:141-149
 * reset_speed_stat for the percent BT_KIND_STATE_SPEED carries).  The new
 * attack behaviour starts from its own _ready cooldown plus initial_cooldown. */
/* The current root / state attack behaviour: an evolved unit's wrapper runs
 * its camp's child (detect_evolution_attack_behavior.gd:15-36). */
BT_HD static BT_CONST_PTR(BtAttack) bt_enemy_root_attack(BT_DEVICE BtState* s, int i, int kind) {
    short er = BT_KIND_ATK_EVO_ROW[kind];
    int v = (int)s->eevo[i] - 1;
    if (er >= 0 && v >= 0 && BT_ATTACK_EVO_HAS[er][v]) return &BT_ATTACK_EVO_ROWS[er][v];
    return &BT_ATTACKS[kind];
}
BT_HD static BT_CONST_PTR(BtAttack) bt_enemy_state_attack(BT_DEVICE BtState* s, int i, int kind, int st) {
    short er = BT_STATE_ATK_EVO_ROW[kind][st];
    int v = (int)s->eevo[i] - 1;
    if (er >= 0 && v >= 0 && BT_ATTACK_EVO_HAS[er][v]) return &BT_ATTACK_EVO_ROWS[er][v];
    return &BT_ATTACK_STATES[kind][st].atk;
}

/* tyranosaurus.gd's current attack behaviour */
#define BT_TREX_ROOT   0   /* the root AttackBehavior (the laser wrapper) */
#define BT_TREX_CHANGE 1   /* ShootOnChangePhaseBehavior */
#define BT_TREX_LAST   2   /* ShootOnChargeLastPhaseBehavior */
#define BT_TREX_STATE  3   /* the BossState's AttackBehavior */

/* `_current_attack_behavior = to`: only the current behaviour ticks, so the
 * one left keeps its cooldown, shot count and recovery.  A shoot animation in
 * progress belongs to the unit: it keeps playing, and its shoot key and
 * animation_finished reach the new current behaviour; the one left had already
 * run its cooldown down to 0 to start it. */
BT_HD static void bt_enemy_bank_switch(BT_DEVICE BtState* s, int i, int to) {
    int from = (int)s->e_cur_beh[i];
    if (from == to) return;
    s->e_bank_cd[i][from] = s->ewind[i] == 0 ? s->eatk[i] : 0.0f;
    s->e_bank_shots[i][from] = s->eshots[i];
    s->e_bank_rec[i][from] = s->erecover[i];
    s->e_cur_beh[i] = (unsigned char)to;
    if (s->ewind[i] == 0) s->eatk[i] = s->e_bank_cd[i][to];
    s->eshots[i] = s->e_bank_shots[i][to];
    s->erecover[i] = s->e_bank_rec[i][to];
}

BT_HD static void bt_enemy_enter_state(BT_DEVICE BtState* s, int i, int kind, int st) {
    BT_CONST_PTR(BtAtkState) ss = &BT_ATTACK_STATES[kind][st];
    BT_CONST_PTR(BtLockShot) lock = &BT_KIND_LOCKSHOT[kind];
    if (lock->phase_state >= 0 && st >= (int)lock->phase_state) {
        s->e_lockshot_phase[i] = 1;
        s->e_lockshot_cd[i] = lock->phase_cd;
    }
    if (BT_KIND_STATE_CHANGED[kind][st].lock_cd >= 0.0f)
        s->e_lockshot_cd[i] = BT_KIND_STATE_CHANGED[kind][st].lock_cd;
    if (BT_KIND_STATE_CHANGED[kind][st].change_cd >= 0.0f)
        s->e_change_phase_cd[i] = BT_KIND_STATE_CHANGED[kind][st].change_cd;
    if (BT_KIND_TREX[kind] >= 0) {
        bt_enemy_bank_switch(s, i, BT_TREX_STATE);
        /* tyranosaurus.gd:85-87 on_state_changed(0) */
        if (st == 0) s->e_trex_change[i] = 30.0f;
    }
    if (st == 0 && BT_KIND_FINISH_SHOT[kind] >= 0) s->e_finish_shot[i] = 1;
    if (bt_kind_class(kind) != 0) s->e_cant_move[i] = 0;   /* boss.gd:131 */
    if (BT_KIND_ORBIT_MUL[kind][st] != 1.0f) {   /* predator.gd:10-13: $Pivot only */
        for (int q = 0; q < (int)s->pr_used; q++)
            if (s->pralive[q] && s->prshape[q] == BT_SHAPE_ORBIT && (int)s->prsrc[q] == i &&
                s->pr_data[q].orbit.ordinal == 0)
                s->pr_data[q].orbit.w *= BT_KIND_ORBIT_MUL[kind][st];
    }
    if (BT_KIND_LATE_ORBIT[kind].state == st) bt_orbit_spawn_late(s, i);   /* eel.gd:50-55 */
    s->estate[i] = (unsigned char)st;
    if (BT_KIND_STATE_SPEED[kind][st] != BT_STATE_SPEED_KEEP)
        s->espd[i] = bt_enemy_slot_speed(s, i, (float)bt_kunit(s, i)->speed + s->espeed_rand[i],
                                          (float)BT_KIND_STATE_SPEED[kind][st]);
    s->echarge[i] = 0.0f;
    s->eshots[i] = 0; s->espawn_n[i] = 0;
    /* an evolved unit's state wrapper starts its camp's child */
    BT_CONST_PTR(BtAttack) SA = bt_enemy_state_attack(s, i, kind, st);
    /* boss.gd:114–129 只切换行为，enemy.gd:309–310 由当前行为接收在途动画的 shoot。 */
    if (s->ewind[i] == 1 && SA->beh == BT_BEH_SHOOT &&
        (s->ebeh[i] == BT_BEH_CHARGE || s->ebeh[i] == BT_BEH_SHOOT))
        return;
    s->ewind[i] = 0;
    int cd_dest = SA == &ss->atk ? BT_INITDEST_ATK_CD
                : (s->eevo[i] == 1 ? BT_INITDEST_ATK_CD_MECA : BT_INITDEST_ATK_CD_MUTANT);
    float initial_cd = (float)SA->initial_cd_f;
    bt_u64 sampled_cd;
    if (bt_enemy_init_find(s, i, cd_dest, st, &sampled_cd))
        initial_cd += bt_rng_f64_to_float_bits(sampled_cd);
    s->eatk[i] = initial_cd;   /* frames */
    if (BT_KIND_STATE_CHANGED[kind][st].attack_cd >= 0.0f)
        s->eatk[i] = BT_KIND_STATE_CHANGED[kind][st].attack_cd;
}

/* carnotaurus.gd:15-30, before Enemy._physics_process: with the request
 * raised and the root JumpAttack landed (_has_landed) and not jumping, enter
 * State1.  The JumpAttack stops ticking with its landing lock still set, so
 * _move_locked carries over (e_move_locked). */
BT_HD static void bt_enemy_landing_state_switch(BT_DEVICE BtState* s, int i, int kind) {
    if (BT_KIND_STATE_TIMER[kind].mode != BT_STATE_TIMER_LANDING) return;
    if (s->estate[i] != BT_INIT_ROOT_STATE || !s->e_state_req[i]) return;
    if (!(s->e_jump_flags[i] & 2u) || (s->e_jump_flags[i] & 1u)) return;
    bt_enemy_enter_state(s, i, kind, 0);
    s->e_state_req[i] = 0;
    s->e_move_locked[i] = 1;
}

/* tyranosaurus.gd:39-80 _physics_process, before Enemy._physics_process.
 * `distance` is the Manhattan distance to the target. */
BT_HD static void bt_enemy_trex_script(BT_DEVICE BtState* s, int i, int kind) {
    short tr = BT_KIND_TREX[kind];
    if (tr < 0) return;
    float tgx = s->px, tgy = s->py;
    if (s->e_charmed[i]) bt_enemy_charm_target(s, i, &tgx, &tgy);
    float dist = bt_fabsf(tgx - s->ex[i]) + bt_fabsf(tgy - s->ey[i]);
    s->e_trex_change[i] = bt_maxf(0.0f, s->e_trex_change[i] - 1.0f);
    s->e_trex_last[i] = bt_maxf(0.0f, s->e_trex_last[i] - 1.0f);
    if (s->e_trex_change[i] <= 5.0f && !s->e_trex_lock[i]) {
        /* the behaviour becomes current, then shoot()s: its own _shots_taken */
        bt_enemy_bank_switch(s, i, BT_TREX_CHANGE);
        bt_fire_shot(s, i, BT_TREX_ROWS[tr][0], 0.0f, 0.0f);
        s->e_trex_lock[i] = 1;
        s->e_move_locked[i] = 0;
        return;
    }
    if (s->e_trex_change[i] <= 0.0f && dist < (float)BT_TREX_ROWS[tr][1].max_range) {
        unsigned char shots = s->eshots[i];   /* Phase2 is never current */
        bt_fire_shot(s, i, BT_TREX_ROWS[tr][1], 0.0f, 0.0f);
        s->eshots[i] = shots;
        s->e_trex_change[i] = 30.0f;
        s->e_trex_lock[i] = 0;
        s->e_move_locked[i] = 0;
        s->e_trex_count[i]++;
        if ((int)s->e_trex_count[i] > BT_TREX_MAX_COUNT) {
            s->e_trex_count[i] = 0;
            s->e_trex_change[i] = 250.0f;
            /* the wrapper's reset() only re-runs force_evolution */
            bt_enemy_bank_switch(s, i, BT_TREX_ROOT);
            return;
        }
    }
    if ((s->e_trex_last[i] <= 0.0f || s->ehp[i] <= s->emax[i] * 0.5f) && s->e_move_locked[i]) {
        s->e_trex_lock[i] = 1;
        bt_enemy_bank_switch(s, i, BT_TREX_LAST);
    }
}

/* The root script's _physics_process, which runs before Enemy._physics_process
 * (crab.gd:19-24, narwhal.gd:18-23, croc.gd/rhino.gd/spinosaurus.gd:21-26).
 * _move_locked is the running charge: charging_attack_behavior.gd:153 sets it
 * in the animation's shoot() and the idle-mode _unlock_move_timer clears it, so
 * this frame's script sees a dash the enemy pass started on an earlier frame
 * (echarge > 0 before this frame's decrement).  The extractor rejects kinds
 * that could lock another way.  shoot_in_unit_direction reads get_movement(),
 * i.e. _current_movement = the dash vector (unit.gd:256).  The secondary
 * behaviour keeps its own _shots_taken, so the charge's long-cooldown count
 * stays intact. */
BT_HD static void bt_enemy_lockshot(BT_DEVICE BtState* s, int i) {
    BT_CONST_PTR(BtLockShot) L = &BT_KIND_LOCKSHOT[s->ekind[i]];
    if (L->mode == 0 || s->eneutral[i]) return;
    if (L->change_row >= 0) {
        s->e_change_phase_cd[i] = bt_maxf(0.0f, s->e_change_phase_cd[i] - bt_enemy_time_factor(s, i));
        if (s->e_change_phase_cd[i] <= 0.0f && s->ealive[i]) {
            s->e_change_phase_cd[i] = L->change_initial_cd;
            unsigned char shots = s->eshots[i];
            bt_fire_shot(s, i, BT_LOCK_SHOTS[L->change_row], 0.0f, 0.0f);
            s->eshots[i] = shots;
        }
    }
    int locked = s->echarge[i] > 0.0f;
    int phase = L->phase_state >= 0 && s->e_lockshot_phase[i];
    int sel = (L->switch_state >= 0 && s->estate[i] != 0xFF &&
               (int)s->estate[i] >= (int)L->switch_state) ? 1 : 0;
    if (L->mode == BT_LOCKSHOT_ONCE) {
        if (!locked) { s->e_lockshot_done[i] = 0; return; }
        if (s->e_lockshot_done[i]) return;
        s->e_lockshot_done[i] = 1;
    } else {
        s->e_lockshot_cd[i] = bt_maxf(0.0f, s->e_lockshot_cd[i] - bt_enemy_time_factor(s, i));
        if ((!locked && !phase) || s->e_lockshot_cd[i] > 0.0f) return;
        s->e_lockshot_cd[i] = L->cd[sel];
    }
    unsigned char shots = s->eshots[i];
    bt_fire_shot(s, i, BT_LOCK_SHOTS[L->row[sel]], s->echarge_dx[i], s->echarge_dy[i]);
    s->eshots[i] = shots;
    if (L->extra_row >= 0) {
        s->e_lockshot_extra_cd[i] = bt_maxf(0.0f, s->e_lockshot_extra_cd[i] - bt_enemy_time_factor(s, i));
        if (locked && s->e_lockshot_extra_cd[i] <= 0.0f) {
            s->e_lockshot_extra_cd[i] = L->extra_cd;
            shots = s->eshots[i];
            bt_fire_shot(s, i, BT_LOCK_SHOTS[L->extra_row], s->echarge_dx[i], s->echarge_dy[i]);
            s->eshots[i] = shots;
        }
    }
}

/* charging_attack_behavior.gd:77-107 set_target: the locked dash vector for one
 * charge, from the CURRENT player offset (dx,dy = player - self).  Called at the
 * animation start for Timing.START_SHOOT (the default) and at its `shoot` method
 * for Timing.SHOOT, so its two/three draws land in the frame the source makes
 * them.  TargetType.PLAYER (0) aims at the player itself; the two random
 * branches draw in the source's order (random_point first, then the point). */
/* charging_attack_behavior.gd:78-93: range_X / range_Y short-circuit the
 * test (and return either way); otherwise Utils.is_between(int distance,
 * min_range, max_range), both ends included. */
/* Utils.is_between(number: int, min, max) over a float distance: the argument
 * truncates, both ends are included. */
BT_HD static int bt_range_between(float d2, int min_range, int max_range) {
    int d = (int)bt_sqrtf(d2);
    return d >= min_range && d <= max_range;
}
BT_HD static int bt_charge_in_range(BT_CONST_PTR(BtAttack) A, float dx, float dy) {
    if (A->range_x != -1) return bt_fabsf(dx) < (float)A->range_x;
    if (A->range_y != -1) return bt_fabsf(dy) < (float)A->range_y;
    return bt_range_between(dx * dx + dy * dy, (int)A->min_range, (int)A->max_range);
}

BT_HD static void bt_charge_target_dir(BT_DEVICE BtState* s, int i, BtAttack A,
                                       float dx, float dy,
                                       BT_THREAD float* ddx, BT_THREAD float* ddy) {
    int ctarget = (int)A.charge_target;
    if (ctarget == 1) {                 /* RAND_POINT_AROUND_PLAYER */
        /* rand_size = (min(600, max_range / 5) if rand_target_size == -1 else
         * rand_target_size) as int -- integer division on max_range / 5. */
        float rs = A.rand_target_size == -1
            ? bt_floorf((float)A.max_range / 5.0f) : (float)A.rand_target_size;
        if (A.rand_target_size == -1 && rs > 600.0f) rs = 600.0f;
        float rx = bt_rand_range(s, -rs, rs);
        float ry = bt_rand_range(s, -rs, rs);
        /* only_positions_in_target_direction (charging:107-112): the point is
         * redrawn inside the +/-90 degree cone around current_target's
         * get_movement() direction -- the player's input this frame. */
        float ml = bt_sqrtf(s->p_cmd_vx * s->p_cmd_vx + s->p_cmd_vy * s->p_cmd_vy);
        if (A.charge_dir_lock && ml > 0.0f) {
            float tx = s->p_cmd_vx / ml, ty = s->p_cmd_vy / ml;
            float ang = bt_rand_range(s, -BT_PI * 0.5f, BT_PI * 0.5f);
            float dist = bt_rand_range(s, rs / 4.0f, rs);
            float c = bt_cosf(ang), sn = bt_sinf(ang);
            rx = (tx * c - ty * sn) * dist;
            ry = (tx * sn + ty * c) * dist;
        }
        float dl = bt_sqrtf(dx * dx + dy * dy);
        float ux = dl > 0.0f ? dx / dl : 0.0f;
        float uy = dl > 0.0f ? dy / dl : 0.0f;
        *ddx = (s->px + ux * rs + rx) - s->ex[i];
        *ddy = (s->py + uy * rs + ry) - s->ey[i];
    } else if (ctarget == 2) {          /* RAND_POINT (charging:139-144): the unit's _min/_max_pos */
        BtVec2 t = bt_mov_rand_pos(s, (int)s->ekind[i]);
        *ddx = t.x - s->ex[i]; *ddy = t.y - s->ey[i];
    } else if (ctarget == 3) {          /* STRAIGHT_TO_PLAYER (charging:131-138) */
        *ddx = dx < 0.0f ? -100.0f : 100.0f;   /* sign(dx), 0 counts as +1 */
        *ddy = 0.0f;
    } else {                            /* TargetType.PLAYER */
        *ddx = dx; *ddy = dy;
    }
}



/* Death-spawns (spawner.gd:9-18 and any kind with a die() emit): child kinds,
 * counts and radii come from BT_KIND_DEATH_SPAWN_* (generator). */
BT_HD static void bt_spawn_death_children(BT_DEVICE BtState* s, float x, float y, int kind, int src,
                                         int charmed_by) {
    int n = (int)BT_KIND_NDEATH_SPAWNS[kind];
    if (n > BT_MAX_DEATH_SPAWNS) n = BT_MAX_DEATH_SPAWNS;
    for (int e = 0; e < n; e++) {
        short ck = BT_KIND_DEATH_SPAWN_KIND[kind][e];
        if (ck < 0 || ck >= BT_NKINDS) continue;
        int nb = (int)BT_KIND_DEATH_SPAWN_NB[kind][e];
        float rad = BT_KIND_DEATH_SPAWN_RADIUS[kind][e];
        for (int k = 0; k < nb; k++) {
            float cx, cy;
            bt_pos_in_area(s, x, y, rad, 0.0f, 0, &cx, &cy);
            bt_queue_summon_src(s, (int)ck, cx, cy, src, charmed_by);
        }
    }
}

/* buffer.gd:37-60 -- every BoostTimer timeout, boost up to nb_entities_boosted
 * _at_once still-unboosted enemies inside the BoostZone. All numbers come from
 * BT_KIND_BOOST (generator). enemy.gd:311-317 -> reset_health/damage/speed_stat
 * (percent) recomputes from the kind's base stats, so the boosted HP is refilled
 * to the new max. Bursting is not applied (enemy.gd:311-317). */
BT_HD static void bt_buffer_boost(BT_DEVICE BtState* s, int i, int kind) {
    BT_CONST_PTR(BtBoost) B = &BT_KIND_BOOST[kind];
    int want = B->nb_at_once ? (int)B->nb_at_once : 1;
    int n = (int)s->zone_n[i];
    /* buffer.gd:44 entities_in_zone.shuffle() -- pinned Godot's
     * Array::shuffle (core/array.cpp): `for (i = size-1; i > 0; i--)
     * { j = Math::rand() % (i+1); swap(i, j); }`, n-1 draws of the GLOBAL
     * stream (verified against the engine: seed(12345) + shuffle([0..9]) ==
     * j = randi() % (i+1)).  It shuffles the WHOLE membership list, including
     * members that are ineligible for the boost. */
    for (int k = n - 1; k > 0; k--) {
        unsigned int j = bt_rng_next(&s->rng) % (unsigned int)(k + 1);
        unsigned short tmp = s->zone_mem[s->zone_offset[i] + k];
        s->zone_mem[s->zone_offset[i] + k] = s->zone_mem[s->zone_offset[i] + (int)j];
        s->zone_mem[s->zone_offset[i] + (int)j] = tmp;
    }
    int boosted = 0;
    float w1 = (float)(s->wave - 1);
    for (int k = 0; k < n; k++) {
        int j = (int)s->zone_mem[s->zone_offset[i] + k];
        if (j >= BT_MAX || !s->ealive[j] || s->eneutral[j]) continue;
        if (!bt_enemy_can_boost(s, j) || s->eboosted[j]) continue;
        s->eboosted[j] = 1;
        BT_CONST_PTR(BtUnitKind) K = bt_kunit(s, j);
        /* enemy.gd:311-317 boost -> reset_health/damage/speed_stat(percent), i.e.
         * the SAME get_final_* path recomputed from the kind BASE with the boost
         * as the percent modifier (never a multiply of the already-final stat):
         *   health = get_final_enemy_health(get_base_health(wave), hp_pct)
         *   damage = get_final_enemy_damage(get_base_damage(wave), dmg_pct)
         *   speed  = get_final_enemy_speed(stats.speed + _speed_rand_value, speed_pct)
         * (brotato_enemy_modifiers.h) */
        s->emax[j] = bt_enemy_final_health(s, (long long)(K->hp + K->hp_grow * w1), (float)B->hp_pct);
        s->ehp[j] = s->emax[j];
        s->edmg[j] = bt_enemy_final_damage(s, K->dmg + K->dmg_grow * w1, (float)B->dmg_pct);
        s->e_dmg_pct[j] = (float)B->dmg_pct;
        s->espd[j] = bt_enemy_slot_speed(s, j, (float)K->speed + s->espeed_rand[j],
                                          (float)B->speed_pct);
        /* retained so a later get_angry can ADD its own percentages onto the
         * boost already in force (stargazer.gd:72-78 _boosted_args) */
        s->eboost_hp[j] = (float)B->hp_pct;
        s->eboost_dmg[j] = (float)B->dmg_pct;
        s->eboost_spd[j] = (float)B->speed_pct;
        boosted++;
        /* buffer.gd:71-73: keep boosting until nb_entities_boosted_at_once */
        if (boosted >= want) break;
    }
    (void)boosted;
}

/* --- pursuer.gd:55-73 boost_self() ---------------------------------------
 * The BoostTimer timeout raises bonus_speed by speed_on_boost (flat) and, when
 * the scene sets damage_on_boost, recomputes damage from the kind base with
 * `damage_on_boost * nb_times_boosted` percent (unit.gd reset_damage_stat), the
 * same percent path the buffer uses.  Scene values are 0 for the campaign
 * pursuer, so only the speed term is live there. */
BT_HD static void bt_enemy_self_boost(BT_DEVICE BtState* s, int i, int kind) {
    BT_CONST_PTR(BtSelfBoost) B = &BT_KIND_SELFBOOST[kind];
    /* RunData.current_run_accessibility_settings.speed == 1.0 (single-player
     * campaign defaults, see brotato_enemy_motion.h) */
    s->ebonus[i] += B->speed;
    s->enboost[i]++;
    if (B->size > 0.0f) { s->eboost_n[i]++; bt_egeom_refresh(s, i); }
    /* pursuer.gd:69-72: once nb_times_boosted reaches
     * change_movement_behavior_after_x_boosts the active MovementBehavior is
     * swapped ONCE and a flat bonus_speed_on_change_movement_behavior is added
     * (accessibility speed 1.0).  movement_behavior_changed is sticky, so a
     * later hit reset (which zeroes nb_times_boosted) does not switch back. */
    if (B->change_after >= 0 && (int)s->enboost[i] >= (int)B->change_after && !s->mv_boost[i]) {
        s->mv_boost[i] = 1;
        s->ebonus[i] += B->bonus_on_change;
    }
    if (B->dmg_pct > 0) {
        BT_CONST_PTR(BtUnitKind) K = bt_kunit(s, i);
        float w1 = (float)(s->wave - 1);
        s->e_dmg_pct[i] = (float)((int)B->dmg_pct * (int)s->enboost[i]);
        s->edmg[i] = bt_enemy_final_damage(s, K->dmg + K->dmg_grow * w1, s->e_dmg_pct[i]);
    }
}

/* --- fly.gd:6-11 _on_Hurtbox_area_entered reaction ------------------------
 * When a RangedWeapon (or a Pet with shoot_projectiles) hitbox enters the
 * hurtbox, Utils.get_chance_success(proj_chance) rolls ONCE on the global
 * stream and, on success, `_attack_behavior.call_deferred("shoot")` queues a
 * volley that ignores the behavior's cooldown.  The roll happens at the entry
 * (the sim's hit resolution), the volley at the deferred boundary -- the same
 * one-frame queue the player's hurt_area_entered_deferred uses (`epend`). */
BT_HD static int bt_enemy_fly_roll(BT_DEVICE BtState* s, int i, int from_ranged_or_pet) {
    return from_ranged_or_pet && !s->eneutral[i] && bt_chance(s, BT_KIND_PROJ_CHANCE[s->ekind[i]]);
}

BT_HD static void bt_enemy_fly_react(BT_DEVICE BtState* s, int i, int from_ranged_or_pet) {
    if (bt_enemy_fly_roll(s, i, from_ranged_or_pet)) s->eflypend[i] = 1;
}

/* The class of hitbox.from the Hurtbox area_entered overrides test
 * (fly.gd:9-10, dimetrodon.gd:26-36, pufferfish.gd:21-29).  A weapon hitbox and
 * the explosion its ExplodingEffect spawns carry the Weapon (weapon.gd:166,
 * unit.gd:706); pet shots carry the Pet; turrets, landmines, item explosions
 * and charmed enemies carry no weapon or pet. */
#define BT_HIT_FROM_OTHER   0
#define BT_HIT_FROM_RANGED  1
#define BT_HIT_FROM_MELEE   2
#define BT_HIT_FROM_PET_SHOOTER 3

BT_HD static int bt_hit_from_weapon(int wid) {
    if (wid == (int)BT_WEAPON_NONE || wid < 0 || wid >= BT_NWEAPONS) return BT_HIT_FROM_OTHER;
    if ((int)BT_WEAPONS[wid].kind == BT_WEAPON_KIND_RANGED) return BT_HIT_FROM_RANGED;
    if ((int)BT_WEAPONS[wid].kind == BT_WEAPON_KIND_MELEE) return BT_HIT_FROM_MELEE;
    return BT_HIT_FROM_OTHER;
}

/* One Hurtbox area entry, before the deferred hurt (unit.gd:610-611). */
BT_HD static void bt_enemy_hurtbox_entered(BT_DEVICE BtState* s, int j, int from) {
    if (!s->eneutral[j] && BT_KIND_DEATH_SHOT[s->ekind[j]] >= 0) {
        if (from == BT_HIT_FROM_RANGED) {
            s->e_death_shot[j] = 1;
            s->e_death_cross_shot[j] = 0;
        } else if (from == BT_HIT_FROM_MELEE) {
            s->e_death_shot[j] = 0;
            s->e_death_cross_shot[j] = 1;
        } else if (from == BT_HIT_FROM_PET_SHOOTER) {
            s->e_death_shot[j] = 1;
        }
    }
    bt_enemy_fly_react(s, j, from == BT_HIT_FROM_RANGED || from == BT_HIT_FROM_PET_SHOOTER);
}

/* Deferred boundary for the queued reactions: the attack behavior's shoot(),
 * i.e. the same volley path the animation's method key takes, with the unit's
 * current movement vector (shoot_in_unit_direction reads it). */
BT_HD static void bt_enemy_fly_shoot(BT_DEVICE BtState* s, int i) {
    int kind = s->ekind[i];
    BT_CONST_PTR(BtAttack) atk = &BT_ATTACKS[kind];
    int ns = (int)BT_NKIND_STATES[kind];
    if (ns > 0 && (int)s->estate[i] < ns) {
        BT_CONST_PTR(BtAtkState) sst = &BT_ATTACK_STATES[kind][s->estate[i]];
        if (sst->atk.beh == BT_BEH_SHOOT) atk = &sst->atk;
    }
    if ((int)atk->beh != BT_BEH_SHOOT) return;
    BtVec2 mv = atk->shoot_in_unit_dir ? bt_enemy_move(s, i) : bt_v2zero();
    bt_fire_shot(s, i, *atk, mv.x, mv.y);
}

BT_HD static void bt_enemy_fly_flush(BT_DEVICE BtState* s) {
    for (int i = 0; i < (int)s->e_used; i++) {
        if (!s->eflypend[i]) continue;
        s->eflypend[i] = 0;
        if (!s->ealive[i] || s->eneutral[i] || BT_KIND_PROJ_CHANCE[s->ekind[i]] == 0.0f) continue;
        bt_enemy_fly_shoot(s, i);
    }
}

/* --- buffer.gd:17,26-28,39,44,82-83 entities_in_zone --------------------- */
/* body_entered pushes the body when `not dead and body.can_be_boosted`;
 * body_exited erases it; die() clears the list.  Bodies are ordered by Godot's
 * body_map (ascending ObjectID) when several enter in the same step, which the
 * pool instance's object uid reproduces (it is minted at node instantiation). */
BT_HD static void bt_zone_shift_offsets(BT_DEVICE BtState* s, int b, int delta) {
    for (int i = 0; i < s->e_used; i++) {
        if (s->zone_n[i] && s->zone_offset[i] > s->zone_offset[b])
            s->zone_offset[i] = (unsigned short)(s->zone_offset[i] + delta);
    }
    s->zone_used = (unsigned short)(s->zone_used + delta);
    s->zone_n[b] = (unsigned short)(s->zone_n[b] + delta);
}

BT_HD static void bt_zone_remove(BT_DEVICE BtState* s, int b, int at, int count) {
    for (int k = s->zone_offset[b] + at; k + count < s->zone_used; k++)
        s->zone_mem[k] = s->zone_mem[k + count];
    bt_zone_shift_offsets(s, b, -count);
}

BT_HD static int bt_zone_find(BT_DEVICE BtState* s, int b, int slot) {
    for (int k = 0; k < (int)s->zone_n[b]; k++) if (s->zone_mem[s->zone_offset[b] + k] == slot) return k;
    return -1;
}
BT_HD static void bt_zone_insert_sorted(BT_DEVICE BtState* s, int b, int slot) {
    int n = (int)s->zone_n[b];
    if (s->zone_used >= BT_ZONE_MEMBERS) { s->zone_overflow = 1; return; }
    if (!n) s->zone_offset[b] = s->zone_used;
    int pos = n;
    for (int k = 0; k < n; k++) {
        int other = (int)s->zone_mem[s->zone_offset[b] + k];
        if (other < BT_MAX && s->ealive[other] && !s->eneutral[other] &&
            s->e_object_uid[other] > s->e_object_uid[slot]) { pos = k; break; }
    }
    pos += s->zone_offset[b];
    for (int k = s->zone_used; k > pos; k--) s->zone_mem[k] = s->zone_mem[k - 1];
    s->zone_mem[pos] = (unsigned short)slot;
    bt_zone_shift_offsets(s, b, 1);
}
/* Entity.can_be_boosted (buffer.tscn's Buffer itself sets it false; enemy.tscn
 * sets it true and the DLC stargazer can flip it) and `not dead`: the entry
 * filter of buffer.gd:27.  bt_enemy_can_boost already models both. */
BT_HD static int bt_zone_member_ok(BT_DEVICE BtState* s, int b, int slot) {
    if (slot == b || !s->ealive[slot] || s->eneutral[slot]) return 0;
    float bx = s->ex[b], by = s->ey[b];
    BT_CONST_PTR(BtBoost) B = &BT_KIND_BOOST[s->ekind[b]];
    BT_CONST_PTR(BtBodyPhysics) G = bt_kgeom(s, slot);
    float dx = s->ex[slot] - bx, dy = s->ey[slot] - by;
    float rr = B->radius + G->body_radius;
    if (dx * dx + dy * dy > rr * rr) return 0;
    return bt_enemy_can_boost(s, slot);
}

/* Zone membership pass for one Buffer (buffer.gd body_entered/body_exited):
 * append the bodies that newly overlap in object-uid order, drop the ones that
 * left.  Runs once per frame in the enemy loop, before the timer tick. */
BT_HD static void bt_zone_update(BT_DEVICE BtState* s, int b) {
    for (int k = (int)s->zone_n[b] - 1; k >= 0; k--) {
        int slot = (int)s->zone_mem[s->zone_offset[b] + k];
        if (!bt_zone_member_ok(s, b, slot)) bt_zone_remove(s, b, k, 1);
    }
    for (int j = bt_enemy_next(s, 0, 1); j < (int)s->e_used; j = bt_enemy_next(s, j + 1, 1)) {
        if (!bt_zone_member_ok(s, b, j)) continue;
        if (bt_zone_find(s, b, j) >= 0) continue;
        bt_zone_insert_sorted(s, b, j);
    }
}


/* entity_service.gd:29-33 */
BT_HD static void bt_slow_enemy_time(BT_DEVICE BtState* s, int percent, int seconds) {
    float factor = bt_maxf(0.05f, 1.0f - (float)percent / 100.0f);
    s->enemy_time_factor = s->enemy_slow_frames > 0 ? bt_minf(s->enemy_time_factor, factor) : factor;
    if (s->enemy_slow_frames < seconds * 60) s->enemy_slow_frames = seconds * 60;
}

BT_HD static void bt_trigger_low_hp_slow(BT_DEVICE BtState* s) {
    if (s->low_hp_slow_triggered) return;
    for (int a = 0; a < s->n_bk_active; a++) {
        int row = s->bk_active[a];
        BT_CONST_PTR(BtItemEff) e = &BT_ITEM_EFF_ROWS[row];
        if (e->opcode != BT_ITEMEFF_SLOW_TIME_WHEN_BELOW_HP || !s->bk_count[row]) continue;
        if (s->hp * 100.0f > s->p_max_hp * (float)e->hp_threshold) continue;
        bt_slow_enemy_time(s, e->value, (int)bt_row_max_v2(s, row, e));
        s->low_hp_slow_triggered = 1;
    }
}

BT_HD static void bt_release_spines(BT_DEVICE BtState* s);

BT_HD static int bt_player_dead(BT_DEVICE BtState* s) {
    return s->materials_depleted || (s->hp <= 0.0f &&
        !(s->scalar_effect[BT_ISTR_DAMAGE_TAKEN_ON_MATERIALS] > 0.0f && s->materials > 0.0f));
}

typedef struct {
    double value;
    int dodged, protected_hit;
} BtPlayerHit;

BT_HD static BtPlayerHit bt_player_damage_value(BT_DEVICE BtState* s, double raw, int dodgeable, int armor_applied) {
    BtPlayerHit hit = {0.0f, 0, 0};
    hit.dodged = dodgeable && bt_math_randf(&s->rng) < s->p_dodge;
    if (hit.dodged) return hit;
    if (s->hit_prot > 0) {
        s->hit_prot--;
        hit.protected_hit = 1;
        return hit;
    }
    hit.value = armor_applied ? bt_ws_floor_d(raw * bt_armor_mult(s->p_armor) + 0.5) : raw;
    if (armor_applied && hit.value < 1.0) hit.value = 1.0;
    return hit;
}

BT_HD static float bt_player_take_damage(BT_DEVICE BtState* s, double raw_dmg, int dodgeable,
        int armor_applied, int bypass_invincibility, int attacker_slot, BT_THREAD float* reward) {
    if (bt_player_dead(s) || (!bypass_invincibility && s->iframe > 0.0f)) return 0.0f;
    BtPlayerHit hit = bt_player_damage_value(s, raw_dmg, dodgeable, armor_applied);
    if (hit.dodged) {
        *reward += s->rew.dodge;
        /* player.gd:438: the dodge branch still starts the timer through
         * get_iframes(dmg_taken), and a dodge makes dmg_taken == 0 -- so the
         * LOWER clamp bound (0.2 / endless factor), not a flat 0.2. */
        if (dodgeable) s->iframe = bt_iframe_frames(bt_iframes(s, 0.0f, s->p_max_hp));
        if (dodgeable) s->p_hurtbox_frames = bt_timer_frames(bt_iframes(s, 0.0f, s->p_max_hp));
        bt_combat_audio_player_hurt(s, 1);
        bt_scalar_on_dodge(s, attacker_slot);
        (void)bt_temporal_on_dodge(s);
        return 0.0f;
    }
    if (hit.protected_hit) {
        if (dodgeable) s->iframe = bt_iframe_frames(bt_iframes(s, 0.0f, s->p_max_hp));
        if (dodgeable) s->p_hurtbox_frames = bt_timer_frames(bt_iframes(s, 0.0f, s->p_max_hp));
        bt_combat_audio_player_hurt(s, 0);
        return 0.0f;
    }
    double taken = hit.value;
    s->last_damage_second = s->tick_in_wave / 60;
    double overflow = taken > s->hp ? taken - s->hp : 0.0;
    s->materials_depleted = 0;
    if (s->scalar_effect[BT_ISTR_MATERIALS_AS_HEALTH] > 0.0f) {
        double dmg_taken = taken < s->materials ? taken : s->materials;
        if (dmg_taken < 0.0f) dmg_taken = 0.0f;
        s->materials -= dmg_taken;
        if (s->materials < 0.0f) s->materials = 0.0f;
        taken = dmg_taken;
        if (s->materials <= 0.0f) s->materials_depleted = 1;
    } else {
        taken = taken < s->hp ? taken : s->hp;
        s->hp -= taken;
#ifdef BT_PLAYER_HIT_OBSERVER
        if (taken > 0.0f) BT_PLAYER_HIT_OBSERVER(s, taken);
#endif
    }
    if (taken > 0.0f) bt_loot_attract_on_damage(s);
    if (taken > 0.0f && s->scalar_effect[BT_ISTR_DIE_IN_ONE_HIT] > 0.0f) {
#ifdef BT_PLAYER_HIT_OBSERVER
        // player.gd:538、583–586，一击致死会再次发出 health_updated。
        if (s->hp > 0.0f) BT_PLAYER_HIT_OBSERVER(s, s->hp);
#endif
        s->hp = 0.0f;
    }
    bt_combat_audio_player_hurt(s, 0);
    /* TempStatsPerIntervalEffect.reset_on_hit: clear accumulated temp stacks */
    for (int t = 0; t < s->n_tsi; t++) {
        if (!s->tsi_reset[t] || s->tsi_stacks[t] <= 0.0f) continue;
        bt_core_stat_add_temp(s, (int)s->tsi_id[t], -(s->tsi_val[t] * s->tsi_stacks[t]));
        s->tsi_stacks[t] = 0.0f;
    }
    /* #10 decaying_stats_on_hit (saltwater): temp stat for `value2` seconds */
    for (int a = 0; a < s->n_bk_active; a++) {
        int r = (int)s->bk_active[a];
        BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[r];
        if (!bt_eff_is(E, BT_ISTR_DECAYING_STATS_ON_HIT)) continue;
        int id = bt_core_id_from_istr(E->key);
        if (id == 255) continue;
        int d2 = 0;
        float dv = (float)bt_row_dominant(s, r, E, &d2);
        int found = -1;
        for (int d = 0; d < s->n_dt; d++)
            if (s->dt_id[d] == id && s->dt_onhit[d] && s->dt_dur[d] == (float)d2) { found = d; break; }
        if (found < 0) {
            if (s->n_dt >= 8) { s->stat_reg_overflow = 1; continue; }
            found = s->n_dt++;
            s->dt_id[found] = (unsigned char)id; s->dt_onhit[found] = 1;
            s->dt_val[found] = 0.0f; s->dt_dur[found] = (float)d2;
        }
        if (s->dt_val[found] != dv) {
            bt_core_stat_add_temp(s, id, dv - s->dt_val[found]);
            s->dt_val[found] = dv;
        }
        s->dt_remain[found] = (float)d2;
    }
    if (taken > 0.0f && !s->done) {
        int nb = bt_item_expl_player_nb(s);
        if (bt_character_explode_on_hit(s->character)) (void)bt_explode(s);
        if (nb > 0) (void)bt_item_expl_player_hit(s, nb);
    }
    if (taken > 0.0f) {
        bt_trigger_low_hp_slow(s);
        (void)bt_temporal_on_hit(s);
        /* player.gd:607-608,1317-1326, player.tscn:1402-1404 */
        int shift = (int)s->scalar_effect[BT_ISTR_TIME_SHIFT_ON_HIT];
        if (shift > 0) bt_slow_enemy_time(s, shift, 3);
        bt_release_spines(s);
    }
    if (s->hp <= 0.0f && s->scalar_effect[BT_ISTR_DAMAGE_TAKEN_ON_MATERIALS] > 0.0f &&
        s->scalar_effect[BT_ISTR_MATERIALS_AS_HEALTH] <= 0.0f)
        s->materials = s->materials > overflow ? s->materials - overflow : 0.0;
    s->dmg_taken += taken;
    if (bt_player_dead(s)) {
        s->iframe = 0.0f;
        s->p_hurtbox_frames = 0;
    } else if (dodgeable) {
        float wait = bt_iframes(s, taken, s->p_max_hp);
        s->iframe = bt_iframe_frames(wait);
        s->p_hurtbox_frames = bt_timer_frames(wait);
    }
    return taken;
}

BT_HD static float bt_player_damage(BT_DEVICE BtState* s, double raw_dmg, int dodgeable,
        int attacker_slot, BT_THREAD float* reward) {
    return bt_player_take_damage(s, raw_dmg, dodgeable, 1, 0, attacker_slot, reward);
}

/* 对齐 brotato_fast_core.h:1314：rw_dmg_norm=1 时按 max_hp 归一化受击惩罚，防止高血量单步跌破 -1.0。 */
BT_HD static inline float bt_reward_dmg_penalty(BT_DEVICE const BtState* s, float taken) {
    if (taken <= 0.0f) return 0.0f;
    if (s->rew.dmg_norm) {
        return s->rew.dmg * bt_clampf(taken / bt_maxf(1.0f, s->p_max_hp), 0.08f, 1.0f);
    }
    return s->rew.dmg * taken;
}

#include "brotato_loot.h"
/* Structure-item runtime (Garden's is_spawning turret): bt_structure_spawning_tick,
 * called from the pet block in bt_core_step.  Needs the loot consumable helpers. */
#include "brotato_structures.h"
#include "brotato_weapon_inventory.h"
#include "brotato_weapon_shop.h"
#include "brotato_progression.h"
/* Pet motion + interaction zones (BT_PET_AI): bt_step_pet_motion. Included
 * last so it can call the whole core helper set it builds on. */
#include "brotato_pet_motion.h"
/* Enemy MovementBehavior dispatch (bt_enemy_move / bt_enemy_motion_spawn):
 * the source get_movement() vectors, driven by BT_MOV_ROOT/BT_MOV_STATE and the
 * retained BT_ENEMY_INIT_OPS draws. */
#include "brotato_enemy_motion.h"
#include "brotato_anglerfish.h"
#include "brotato_scalar_events.h"
#include "brotato_temporal_events.h"
#include "brotato_enemy_modifiers.h"
/* DLC cursed enemies (brotato_enemy_curse.h): needs bt_enemy_final_* (above) and
 * bt_loot_endless_factor (brotato_loot.h, above). */
#include "brotato_enemy_curse.h"
/* DLC 2 evolved enemies: after the curse slice (it reads ecurse) and
 * bt_enemy_can_boost (brotato_enemy_motion.h). */
#include "brotato_enemy_evolution.h"
#if BT_EVO_MECA != 1 || BT_EVO_MUTANT != 2
#error "bt_obs_v7_enemy_ext assumes BT_EVO_MECA==1 and BT_EVO_MUTANT==2"
#endif
#if BT_CONS_FRUIT != 0 || BT_CONS_ITEM_BOX != 1 || BT_CONS_LEGENDARY_BOX != 2 || BT_CONS_POISONED_FRUIT != 7
#error "bt_obs_v7_cons_kind_code assumes BT_CONS_{FRUIT,ITEM_BOX,LEGENDARY_BOX,POISONED_FRUIT} == {0,1,2,7}"
#endif
#include "brotato_weapon_meca.h"
#include "brotato_puddles.h"
#include "brotato_mutation.h"
#include "brotato_item_explosions.h"
#include "brotato_bullet_hell.h"
/* Enemy-specific lifecycle (brotato_enemy_lifecycle.h: stargazer/iron_lung and
 * evil_mob gold).  Included last: it uses bt_enemy_final_health/damage/speed
 * from brotato_enemy_modifiers.h and the movement helpers. */
#include "brotato_enemy_lifecycle.h"

BT_HD static float bt_enemy_death_gold_value(BT_DEVICE BtState* s, int slot, float base) {
    if (!s->eneutral[slot] && (BT_KIND_MOVK[s->ekind[slot]] & BT_MOVK_EVIL_MOB))
        return (float)((unsigned int)s->emob_count[slot] * (unsigned int)(s->emob_evo[slot] + 1));
    return base;
}
/* ---- root scripts that drive extra behaviours ---------------------------- */

/* spawning_attack_behavior.gd:40-69 shoot(): nb_to_spawn children at the
 * position the exports select, in this precedence, each emitted with
 * source = self (enemy.gd:333-334).  A Boss parent scales the count by
 * number_of_enemies unless max_unit_to_spawn is 1 (:43-46).  Returns the
 * children emitted (the behaviour's _current_nb_of_spawns increment). */
BT_HD static int bt_spawn_attack_volley(BT_DEVICE BtState* s, int i, int kind, BT_CONST_PTR(BtAttack) A) {
    int nb = (int)A->nproj;
    if (A->boss_scale_spawns && bt_kind_class(kind) != 0)
        nb = (int)bt_maxf(1.0f, bt_roundf((float)nb * (1.0f + bt_neutral_enemy_count_modifier(s))));
    short sk = A->spawn_kind;
    int n = 0;
    for (int k2 = 0; k2 < nb; k2++) {
        float sx = s->ex[i], sy = s->ey[i];
        if (A->spawn_at_random_pos) bt_rand_pos(s, BT_EDGE_MAP_DIST, &sx, &sy);
        else if ((int)A->spawn_area != -1)
            bt_pos_in_area(s, s->ex[i], s->ey[i], (float)A->spawn_area, 0.0f, 0, &sx, &sy);
        else if (A->spawn_at_player) {
            float tgx = s->px, tgy = s->py;
            if (s->e_charmed[i]) bt_enemy_charm_target(s, i, &tgx, &tgy);
            float ang = bt_rand_range(s, 0.0f, 2.0f * BT_PI);
            float dist = bt_rand_range(s, 0.0f, (float)A->spawn_player_radius);
            sx = tgx + bt_cosf(ang) * dist;
            sy = tgy + bt_sinf(ang) * dist;
        }
        else if ((int)A->spawn_radius != -1)
            bt_pos_in_area(s, s->ex[i], s->ey[i], (float)A->spawn_radius, 0.0f, 0, &sx, &sy);
        if (sk >= 0 && sk < BT_NKINDS) {
            bt_queue_summon_src(s, (int)sk, sx, sy, i, bt_enemy_lifecycle_charmed_by(s, i));
            n++;
        }
    }
    return n;
}

/* LaserPhaseBehavior.force_evolution: the camp's laser child. */
BT_HD static BT_CONST_PTR(BtAttack) bt_brachio_laser_row(BT_DEVICE BtState* s, int i, int kind) {
    short br = BT_KIND_BRACHIO[kind];
    return &BT_BRACHIO_ROWS[br][s->eevo[i] == BT_EVO_MECA ? 2 : (s->eevo[i] == BT_EVO_MUTANT ? 3 : 0)];
}

/* Setting global_position: the body and the Node transform move together. */
BT_HD static void bt_enemy_place(BT_DEVICE BtState* s, int i, float x, float y) {
    s->ex[i] = s->ehx[i] = x; s->ey[i] = s->ehy[i] = y;
    s->phys.bodies[i].pos = bt_v2(x, y);
}

#define BT_BR_FIRST    1u   /* first_attack_done */
#define BT_BR_LASER    2u   /* is_laser_attack */
#define BT_BR_DID_MOVE 4u   /* did_move_edge */
#define BT_EDGE_APPEARING    1u
#define BT_EDGE_DISAPPEARING 2u
#define BT_EDGE_AT_EDGE      4u
#define BT_EDGE_RESPAWN      8u   /* should_respawn: never cleared once set */
#define BT_EDGE_LEFT        16u   /* _spawned_on_left */
#define BT_EDGE_TWEEN       32u   /* << k: Tween k is running */

/* interpolate_property(global_position, current, end, duration) + start() */
BT_HD static void bt_brachio_tween_start(BT_DEVICE BtState* s, int i, int k, float x1, float y1) {
    s->e_tw_x0[i][k] = s->ex[i]; s->e_tw_y0[i][k] = s->ey[i];
    s->e_tw_x1[i][k] = x1; s->e_tw_y1[i][k] = y1;
    s->e_tw_t[i][k] = 0;
    s->e_edge_flags[i] = (unsigned char)(s->e_edge_flags[i] | (BT_EDGE_TWEEN << k));
}

/* stay_edges_of_map_movement_behavior.gd:164-195 get_edge_near_player: the
 * left and right points border_offset outside the unit's movement bounds at
 * the target's y kept corner_margin inside them; the nearer one, ties right. */
BT_HD static int bt_brachio_edge_near_player(BT_DEVICE BtState* s, int i, BT_THREAD float* x, BT_THREAD float* y) {
    int kind = (int)s->ekind[i];
    float tgx = s->px, tgy = s->py;
    if (s->e_charmed[i]) bt_enemy_charm_target(s, i, &tgx, &tgy);
    float lo = bt_mov_min_y(kind) + BT_EDGE_CORNER_MARGIN, hi = bt_mov_max_y(s, kind) - BT_EDGE_CORNER_MARGIN;
    float cy = tgy < lo ? lo : (tgy > hi ? hi : tgy);
    float lx = bt_mov_min_x(kind) + BT_EDGE_BORDER_OFFSET, rx = bt_mov_max_x(s, kind) - BT_EDGE_BORDER_OFFSET;
    float dl = (tgx - lx) * (tgx - lx) + (tgy - cy) * (tgy - cy);
    float dr = (tgx - rx) * (tgx - rx) + (tgy - cy) * (tgy - cy);
    int left = dl < dr;
    *x = left ? lx : rx;
    *y = cy;
    return left;
}

/* move_away (:76-106): a Tween disappear_distance further out from where the
 * unit stands; while one runs a second call does nothing. */
BT_HD static void bt_brachio_move_away(BT_DEVICE BtState* s, int i) {
    if (s->e_edge_flags[i] & BT_EDGE_DISAPPEARING) return;
    s->e_edge_flags[i] = (unsigned char)(s->e_edge_flags[i] | BT_EDGE_DISAPPEARING);
    float d = (s->e_edge_flags[i] & BT_EDGE_LEFT) ? -BT_EDGE_DISAPPEAR_DIST : BT_EDGE_DISAPPEAR_DIST;
    bt_brachio_tween_start(s, i, 1, s->ex[i] + d, s->ey[i]);
}

/* move_to_new_edge (:33-66): at an edge it leaves first (should_respawn, and
 * _on_disappear_finished comes back); otherwise it jumps appear_distance
 * outside the edge point nearest the target and tweens onto it. */
BT_HD static void bt_brachio_move_to_new_edge(BT_DEVICE BtState* s, int i) {
    unsigned char f = s->e_edge_flags[i];
    if (f & BT_EDGE_APPEARING) return;
    if (f & BT_EDGE_AT_EDGE) {
        s->e_edge_flags[i] = (unsigned char)(f | BT_EDGE_RESPAWN);
        bt_brachio_move_away(s, i);
        return;
    }
    float x, y;
    int left = bt_brachio_edge_near_player(s, i, &x, &y);
    f = (unsigned char)((f | BT_EDGE_APPEARING) & ~BT_EDGE_LEFT);
    if (left) f = (unsigned char)(f | BT_EDGE_LEFT);
    s->e_edge_flags[i] = f;
    bt_enemy_place(s, i, left ? x - BT_EDGE_APPEAR_DIST : x + BT_EDGE_APPEAR_DIST, y);
    bt_brachio_tween_start(s, i, 0, x, y);
}

/* The node's Tweens (Godot 3 Tween, IDLE process mode, linear): the previous
 * idle frame's step lands before this physics frame's Timers and scripts.  The
 * last step sets the end value and runs tween_all_completed: _on_tween_finished
 * (at the edge) or _on_disappear_finished (gone; back again under
 * should_respawn).  A Tween started inside a callback steps from the next
 * frame on. */
BT_HD static void bt_brachio_tween_step(BT_DEVICE BtState* s, int i) {
    for (int k = 0; k < 2; k++) {
        if (!(s->e_edge_flags[i] & (BT_EDGE_TWEEN << k))) continue;
        /* stay_edges_of_map_movement_behavior.gd:45-65 空闲帧插值覆盖边界修正后的位姿。 */
        s->phys.bodies[i].vel = bt_v2zero();
        int dur = k == 0 ? BT_EDGE_APPEAR_FRAMES : BT_EDGE_DISAPPEAR_FRAMES;
        int t = (int)(++s->e_tw_t[i][k]);
        if (t < dur) {
            float p = (float)t * BT_DT / (k == 0 ? BT_EDGE_APPEAR_DURATION : BT_EDGE_DISAPPEAR_DURATION);
            bt_enemy_place(s, i, s->e_tw_x0[i][k] + (s->e_tw_x1[i][k] - s->e_tw_x0[i][k]) * p,
                                 s->e_tw_y0[i][k] + (s->e_tw_y1[i][k] - s->e_tw_y0[i][k]) * p);
            continue;
        }
        bt_enemy_place(s, i, s->e_tw_x1[i][k], s->e_tw_y1[i][k]);
        unsigned char f = (unsigned char)(s->e_edge_flags[i] & ~(BT_EDGE_TWEEN << k));
        if (k == 0) {
            s->e_edge_flags[i] = (unsigned char)((f & ~BT_EDGE_APPEARING) | BT_EDGE_AT_EDGE);
        } else {
            s->e_edge_flags[i] = (unsigned char)(f & ~(BT_EDGE_DISAPPEARING | BT_EDGE_AT_EDGE));
            if (f & BT_EDGE_RESPAWN) bt_brachio_move_to_new_edge(s, i);
        }
    }
}

/* brachiosaurus.gd:86-117: every CheckStateTimer timeout runs
 * on_state_changed(current_state), then current_state += 1; the BossStates
 * never become current.  0: the laser behaviour becomes current
 * (force_evolution) and shoots at once.  1: the pivots scene joins the unit
 * and the current (laser) behaviour's _current_cd is set to 75, which an
 * animation in progress overwrites when it finishes.  reset_speed_stat is
 * moot: the unit never moves. */
BT_HD static void bt_brachio_state_changed(BT_DEVICE BtState* s, int i) {
    int n = (int)s->e_br_state_n[i];
    bt_brachio_move_to_new_edge(s, i);
    if (n == 0) {
        s->e_br_flags[i] = (unsigned char)((s->e_br_flags[i] | BT_BR_LASER) & ~BT_BR_DID_MOVE);
        bt_enemy_bank_switch(s, i, BT_BRACHIO_LASER);
        bt_fire_shot(s, i, *bt_brachio_laser_row(s, i, (int)s->ekind[i]), 0.0f, 0.0f);
        s->e_br_laser_cd[i] = BT_BRACHIO_LASER_CD0;
    } else if (n == 1) {
        s->e_br_flags[i] = (unsigned char)(s->e_br_flags[i] & ~(BT_BR_LASER | BT_BR_DID_MOVE));
        bt_orbit_spawn_late(s, i);
        if (s->ewind[i] == 0) s->eatk[i] = 75.0f;
    }
    if (n < 255) s->e_br_state_n[i] = (unsigned char)(n + 1);
}

/* brachiosaurus.gd:44-83, before Enemy._physics_process: the first frame's
 * shoot() of the current behaviour (the root spawner: a foot at the target),
 * laser_cd, the charging spawner every third laser cycle and the laser's
 * forced shot every laser_cd.  The body's own Hurtbox, Hitbox and collision
 * are not modelled (bt_enemy_hidden for its whole life): at the edges its
 * capsule lies 135 px or more outside the arena. */
BT_HD static void bt_brachio_script(BT_DEVICE BtState* s, int i, int kind) {
    short br = BT_KIND_BRACHIO[kind];
    if (br < 0) return;
    if (!(s->e_br_flags[i] & BT_BR_FIRST)) {
        s->e_br_flags[i] = (unsigned char)(s->e_br_flags[i] | BT_BR_FIRST);
        if (s->e_cur_beh[i] == BT_BRACHIO_ROOT)
            s->espawn_n[i] = (unsigned char)(s->espawn_n[i] +
                                             bt_spawn_attack_volley(s, i, kind, &BT_ATTACKS[kind]));
        else
            bt_fire_shot(s, i, *bt_brachio_laser_row(s, i, kind), 0.0f, 0.0f);
    }
    s->e_br_laser_cd[i] = bt_maxf(0.0f, s->e_br_laser_cd[i] - bt_enemy_time_factor(s, i));
    unsigned char f = s->e_br_flags[i];
    if ((f & BT_BR_LASER) && s->e_br_laser_cd[i] <= 50.0f && !(f & BT_BR_DID_MOVE)) {
        s->e_br_flags[i] = (unsigned char)(f | BT_BR_DID_MOVE);
        s->e_br_nb_move[i]++;
        if (s->e_br_nb_move[i] > 2) {
            (void)bt_spawn_attack_volley(s, i, kind, &BT_BRACHIO_ROWS[br][1]);
            s->e_br_nb_move[i] = 0;
        }
    }
    if ((s->e_br_flags[i] & BT_BR_LASER) && s->e_br_laser_cd[i] <= 0.0f) {
        bt_enemy_bank_switch(s, i, BT_BRACHIO_LASER);
        bt_fire_shot(s, i, *bt_brachio_laser_row(s, i, kind), 0.0f, 0.0f);
        s->e_br_laser_cd[i] = BT_BRACHIO_LASER_CD0;
        s->e_br_flags[i] = (unsigned char)(s->e_br_flags[i] & ~BT_BR_DID_MOVE);
    }
}

#define BT_FT_FROZEN    1u   /* is_frozen */
#define BT_FT_RELEASE   2u   /* _sprite_release visible: the landing volley's latch */
#define BT_FT_STOMP_END 4u   /* stomp_end_bool */
#define BT_FT_SOUND     8u   /* _audiostream playing (the 1.2 s impact clip outlasts the stomp) */

/* brachiosaurus_foot.gd:115-187, before Enemy._physics_process.  Returns 1
 * when the foot despawned (dino_mom gone or dead, or the stomp over).  The
 * timers are binary64 seconds.  While it chases, move_toward(target,
 * follow_speed * delta) moves the node and Unit still integrates the
 * avoid-forbidden movement; a frozen foot is pinned back every frame. */
BT_HD static int bt_foot_script(BT_DEVICE BtState* s, int i, int kind) {
    short fr = BT_KIND_FOOT[kind];
    if (fr < 0) return 0;
    if (bt_foot_mom(s, i) < 0) { bt_mark_enemy_dead(s, i, 0, 1); return 1; }
    double dt = (double)BT_DT * bt_enemy_time_factor(s, i);
    unsigned char f = s->e_ft_flags[i];
    if (s->e_ft_state[i] == BT_FOOT_STOMP) {
        s->e_ft_delay[i] -= dt;
        if (s->e_ft_delay[i] <= 0.25) f = (unsigned char)(f | BT_FT_STOMP_END);
        s->e_ft_flags[i] = f;
        if (s->e_ft_delay[i] <= 0.0) { bt_mark_enemy_dead(s, i, 0, 1); return 1; }
    }
    if (f & BT_FT_FROZEN) { bt_enemy_place(s, i, s->e_ft_fx[i], s->e_ft_fy[i]); return 0; }
    s->e_ft_timer[i] -= dt;
    double t = s->e_ft_timer[i];
    if (t <= BT_FOOT_LOCK_TIME && s->e_ft_state[i] == BT_FOOT_CHASE) s->e_ft_state[i] = BT_FOOT_LOCKED;
    unsigned char box = (unsigned char)(s->e_box[i] | BT_EBOX_NO_HIT);
    if (t <= 0.1 && !(f & BT_FT_STOMP_END)) {
        if (!(f & BT_FT_RELEASE)) {
            unsigned char shots = s->eshots[i];   /* the landing behaviour's own count */
            /* _is_meca / _is_mutant pick the landing behaviour */
            bt_fire_shot(s, i, BT_FOOT_ROWS[fr][s->eevo[i] == BT_EVO_MECA ? 1 : (s->eevo[i] == BT_EVO_MUTANT ? 2 : 0)],
                         0.0f, 0.0f);
            s->eshots[i] = shots;
        }
        f = (unsigned char)(f | BT_FT_RELEASE);
    }
    if (t <= 0.25 && !(f & BT_FT_STOMP_END)) box = (unsigned char)(box & ~BT_EBOX_NO_HIT);
    if (t <= 0.4 && s->e_ft_state[i] != BT_FOOT_STOMP && !(f & BT_FT_SOUND)) {
        f = (unsigned char)(f | BT_FT_SOUND);
        if (s->audio_rng) (void)bt_rng_global_range_float(&s->rng, 0.8f, 1.2f);   /* _audiostream.pitch_scale */
    }
    if (t <= 0.0 && s->e_ft_state[i] != BT_FOOT_STOMP) {
        /* set_foot_state_stomp + _stomp: hitbox on, prevent_damage off, the
         * collision back, frozen where it stands, and a Hole there */
        s->e_ft_state[i] = BT_FOOT_STOMP;
        s->e_box[i] = 0;
        s->phys.bodies[i].layer = bt_enemy_body_layer(s, i);
        s->phys.bodies[i].mask = bt_enemy_body_mask(s, i);
        s->e_ft_flags[i] = (unsigned char)(f | BT_FT_FROZEN);
        s->e_ft_fx[i] = s->ex[i]; s->e_ft_fy[i] = s->ey[i];
        bt_add_hole(s, s->ex[i], s->ey[i]);
        return 0;
    }
    s->e_box[i] = box;
    s->e_ft_flags[i] = f;
    if (s->e_ft_state[i] == BT_FOOT_CHASE) {
        float tgx = s->px, tgy = s->py;
        if (s->e_charmed[i]) bt_enemy_charm_target(s, i, &tgx, &tgy);
        /* Vector2.move_toward (math/vector2.cpp): CMP_EPSILON 0.00001 */
        float vx = tgx - s->ex[i], vy = tgy - s->ey[i];
        float len = bt_sqrtf(vx * vx + vy * vy);
        float d = (float)(BT_FOOT_FOLLOW_SPEED * dt);
        if (len <= d || len < 0.00001f) bt_enemy_place(s, i, tgx, tgy);
        else bt_enemy_place(s, i, s->ex[i] + vx / len * d, s->ey[i] + vy / len * d);
    }
    return 0;
}

#include "brotato_weapon_effects.h"
#include "brotato_pet_attacks.h"
#include "brotato_weapon_projectiles.h"
#include "brotato_effect_projectiles.h"
#include "brotato_weapon_melee.h"
#include "brotato_weapon_ranged.h"
#include "brotato_weapon_observe.h"
/* Potential-based shaping (Phi + F = gamma*Phi(s') - Phi(s)) and its ini
 * config.  Included here: it reads BT_WEAPONS/BT_ITEMS and bt_core_stat_read. */
#include "brotato_reward.h"

/* A killed enemy's damage proc completes (including any descendants) before
 * its projectile-on-death callback. This is the source signal's depth-first
 * order, expressed without recursive functions on CUDA/Metal. */
#if defined(__METAL_VERSION__)
__attribute__((noinline))
#endif
BT_HD static void bt_drain_death_events(BT_DEVICE BtState* s) {
    while (s->n_death_events > 0) {
        int event = s->n_death_events - 1;
        int enemy = (int)s->death_stack[event];
        if (s->death_phase[event] == 0) {
            s->death_phase[event] = 1;
            (void)bt_scalar_on_kill(s);
        } else {
            (void)bt_scalar_proj_on_death(s, s->ex[enemy], s->ey[enemy]);
            s->n_death_events--;
        }
    }
}

/* ---------------------------------------------------------------------------
 * Burning tick (unit.tscn BurningTimer, unit.gd:661-707).
 *
 * eburn counts the remaining FRAMES and eburndmg is the damage of one tick; the
 * timer deals damage once per bt_burn_period_frames().
 *
 * bt_burn_scan_range  order-free half: which enemies tick THIS frame (bit set)
 *                     over enemy slots [i_lo, i_hi), WITHOUT touching state.
 * bt_burn_scan        the whole range (serial reference partitioning).
 * bt_burn_tick_one    one enemy's tick body -- audio, on_burned records, damage,
 *                     the neutral resolve hook and the kill callbacks.  Order-locked
 *                     (shared RNG / death queue / loot).
 * bt_burn_tick        the serial reference: decrement + modulo test inline.
 * bt_burn_tick_cand   the same pass reading a precomputed tick set.
 * ------------------------------------------------------------------------- */
BT_HD static void bt_burn_tick_one(BT_DEVICE BtState* s, int i, BT_THREAD float* r) {
    bt_combat_audio_enemy_burn_tick(s, (int)s->ekind[i], (int)s->eneutral[i]);
    /* unit.gd:661-668: the effect behaviors' on_burned runs BEFORE the
     * burn tick's damage, with the BurningData's own scaling stats (the
     * resource default stat_elemental_damage), so a burn tick applies
     * and benefits from enemy_percent_damage_taken in the same tick. */
    bt_enemy_hit_burn_apply(s, i);
    if (s->e_box[i] & BT_EBOX_NO_DAMAGE) return;   /* brachiosaurus_foot.gd:75-76 */
    /* get_damage_value (TakeDamageArgs.armor_applied == false for the
     * burn tick): round(dmg * (1 + total_bonus_damage/100)), no armor. */
    double burn_v = bt_enemy_incoming_damage(s, i, s->eburndmg[i]);
    int armor_changed;
    burn_v = bt_enemy_damage_value(s, i, burn_v, 0, 0.0f, 0, 1, &armor_changed);
    s->ehp[i] -= burn_v;
    /* unit.gd:305-306 max(0.0, health - value): the game's health floors at 0 */
    if (s->ehp[i] < 0.0f) s->ehp[i] = 0.0f;
    int neutral_death = bt_neutral_resolve_hit(s, i, -1, 0);
    if (s->ehp[i] <= 0.0f || neutral_death) {
        /* curse_enemy_effect_behavior.gd:24-41 pays gold_on_cursed_enemy_kill
         * on a LETHAL hit whose from_player_index != -1; the burn tick's
         * TakeDamageArgs carries Unit._burning_player_index (unit.gd:669).
         * Every burn in this core is player-0 sourced, so that owner is
         * always 0: bt_apply_enemy_burn's only callers are the player
         * hit paths -- bt_item_expl_hit_enemy from the weapon / item /
         * pet / turret hits (all pass from_player_index 0; the one -1
         * caller, the charmed-enemy contact block above, passes
         * burn_chance 0 so it never burns) and bt_wfx_weapon_burn_apply
         * (a player weapon) -- and this tick, which is the only -1
         * from_player_index caller, never applies a burn.
         * (apply_burning's weaker-replacement ownership rule,
         * unit.gd:624-646, is therefore vacuous: there is one owner.)
         * Neutral targets are excluded with the source's curse domain. */
        if (!s->eneutral[i]) {
            (void)bt_enemy_curse_player_kill_gold(s, i);
            bt_enemy_evo_player_kill(s, i);
        }
        /* unit.gd:344-356: the burn tick's die() is deferred too, and it is
         * drained in the flush's Timer rank -- after every area hit, before the
         * area hits' own dies (see bt_queue_burn_kill). */
        bt_queue_burn_kill(s, i);
        *r += s->rew.kill;
        s->ep_rew_kill += s->rew.kill;
    }
    /* brachiosaurus_foot.gd:79-80: the same tick value into dino_mom's
     * take_damage (Boss G1, its own percent-taken bonus, no armor) */
    int mom = bt_foot_mom(s, i);
    if (mom >= 0 && !s->epend_die[mom]) {
        double mv = bt_enemy_incoming_damage(s, mom, s->eburndmg[i]);
        mv = bt_enemy_damage_value(s, mom, mv, 0, 0.0f, 0, 1, &armor_changed);
        s->ehp[mom] -= mv;
        if (s->ehp[mom] < 0.0f) s->ehp[mom] = 0.0f;
        if (s->ehp[mom] <= 0.0f) {
            (void)bt_enemy_curse_player_kill_gold(s, mom);
            bt_enemy_evo_player_kill(s, mom);
            bt_queue_burn_kill(s, mom);
            *r += s->rew.kill;
            s->ep_rew_kill += s->rew.kill;
        }
    }
}

BT_HD static void bt_ammosaurus_weapon(BT_DEVICE BtState* s, int p, int ai, BT_THREAD BtPlayerWeaponStats* result) {
    int best = -1, best_tier = -1;
    float best_dps = -1.0f;

    BT_WEAPON_LOOP
    for (int q = 0; q < (int)s->wpn_count && q < BT_WEAPON_CAPACITY; q++) {
        BtPlayerWeaponStats current;
        if (!bt_weapon_stats(s, q, &current)) continue;
        float dps = (float)current.damage * (float)(current.nb_projectiles > 0 ? current.nb_projectiles : 1) /
                    (float)(current.cooldown > 0 ? current.cooldown : 1);
        int tier = (int)s->wpn_tier[q];
        if (best < 0 || tier > best_tier || (tier == best_tier && dps > best_dps)) {
            best = q; best_tier = tier; best_dps = dps; *result = current;
        }
    }
    if (best < 0) {
        BtPlayerWeaponStats current;
        BT_CONST_PTR(BtPetAI) A = &BT_PET_AI[ai];
        bt_ws_resolve_core(s, A->default_wstats < BT_NITEM_WSTATS
                              ? &BT_ITEM_WSTATS[A->default_wstats] : 0,
                          1, 0, 0.0f, 0, 0, BT_ITEM_SCALING, BT_NITEM_SCALING,
                          BT_ITEM_SCALING, BT_NITEM_SCALING, 0, 0, &current);
        *result = current;
    }
    s->pet_weapon_slot[p] = (short)best;
    s->pet_weapon_ranged[p] = (unsigned char)(result->kind == BT_WEAPON_KIND_RANGED);
    s->pet_dmg[p] = (float)(result->damage > 0 ? result->damage : 1);
    s->pet_cd[p] = (float)(result->cooldown > 0 ? result->cooldown : 2) / 60.0f;
    s->pet_timer[p] = s->pet_cd[p];
    s->pet_range[p] = (float)(result->max_range > 0 ? result->max_range : 25);
    s->pet_pspeed[p] = (float)(result->projectile_speed > 0 ? result->projectile_speed : 500);
    s->pet_nproj[p] = (unsigned char)(result->nb_projectiles > 0 ? result->nb_projectiles : 1);
    s->pet_spread[p] = result->projectile_spread;
    s->pet_weapon_ready[p] = 1;
}

/* burning_particles.gd:43-51, unit_burning_particles.tscn:48,98.
 * Deferred collision activation permits one transfer per chain per frame. */
BT_HD static void bt_burn_spread(BT_DEVICE BtState* s) {
    unsigned int received[(BT_MAX + 31) / 32] = {0};
    for (int i = bt_enemy_next(s, 0, 1); i < (int)s->e_used; i = bt_enemy_next(s, i + 1, 1)) {
        if (!s->eburn_spread[i] || s->eburn[i] <= 0.0f || s->epend_die[i]) continue;
        if (received[i >> 5] & (1u << (i & 31))) continue;
        // burning_particles.gd:43–51、89–95，重复进入同一组物体时，复用的节点保留原有 RID。
        int recipient = -1;
        unsigned int first_rank = 0;
        for (int j = bt_enemy_next(s, 0, 1); j < (int)s->e_used; j = bt_enemy_next(s, j + 1, 1)) {
            if (s->eburn[j] > 0.0f || s->eneutral[j] || s->epend_die[j]) continue;
            if (!(bt_enemy_body_layer(s, j) & BT_LBIT_ENEMIES)) continue;
            BT_CONST_PTR(BtBodyPhysics) g = bt_kgeom(s, j);
            BtVec2 pos = bt_v2(s->ex[j] + g->body_x, s->ey[j] + g->body_y);
            if (!bt_phys_shape_overlap(bt_v2(s->ex[i], s->ey[i]), 128.0f, 0, 0, BT_PHYS_SHAPE_CIRCLE,
                    pos, g->body_radius, g->body_height, g->body_rotation,
                    g->body_shape ? BT_PHYS_SHAPE_CAPSULE : BT_PHYS_SHAPE_CIRCLE, 0)) continue;
            unsigned int rank = bt_physics_rid_rank(bt_object_uid(s, j), (unsigned int)s->seed * 0x9e3779b9u);
            if (recipient < 0 || rank < first_rank) {
                recipient = j;
                first_rank = rank;
            }
        }
        if (recipient >= 0) {
            int j = recipient;
            int source = s->burn_head[i];
            unsigned int uid = source ? s->burn_sources[source - 1].source : BT_WEAPON_UID_NONE;
            float duration = bt_ceilf(s->eburn[i] / bt_burn_period_frames(s));
            bt_apply_burn_from(s, j, uid, s->eburndmg[i], duration);
            s->eburn_spread[j] = s->eburn_spread[i] - 1;
            s->eburn_spread[i] = 0;
            received[j >> 5] |= 1u << (j & 31);
        }
    }
}

/* Order-free half: bit (i>>5, i&31) of tick_words -- CEIL(BT_MAX/32) unsigned
 * ints the CALLER zeroes -- for every live burning enemy in [i_lo, i_hi) that
 * ticks this frame.  Mutates nothing. */
BT_HD static void bt_burn_scan_range(BT_DEVICE BtState* s, BT_DEVICE unsigned int* tick_words,
                                     int i_lo, int i_hi) {
    if (i_lo < 0) i_lo = 0;
    if (i_hi > (int)s->e_used) i_hi = s->e_used;
    int burn_per = (int)bt_burn_period_frames(s);
    for (int i = bt_enemy_next(s, i_lo, 1); i < i_hi; i = bt_enemy_next(s, i + 1, 1)) {
        if (!s->ealive[i] || s->eburn[i] <= 0.0f) continue;
        int rem = (int)s->eburn[i] - 1;
        if (rem < 0) rem = 0;
        if (burn_per < 1 || rem % burn_per != 0) continue;
        tick_words[i >> 5] |= 1u << (i & 31u);
    }
}

/* The whole enemy range (the serial reference partitioning). */
BT_HD static void bt_burn_scan(BT_DEVICE BtState* s, BT_DEVICE unsigned int* tick_words) {
    bt_burn_scan_range(s, tick_words, 0, s->e_used);
}

/* `tick_words` non-NULL = a precomputed bt_burn_scan mask (the modulo test is
 * then a bit read); NULL = the serial reference.  Either way eburn is
 * decremented here, exactly once per live burning enemy. */
BT_HD static void bt_burn_tick_cand(BT_DEVICE BtState* s, BT_CONST_PTR(unsigned int) tick_words,
                                    BT_THREAD float* r) {
    int burn_per = (int)bt_burn_period_frames(s);
    for (int i = bt_enemy_next(s, 0, 1); i < (int)s->e_used; i = bt_enemy_next(s, i + 1, 1)) {
        if (!s->ealive[i] || s->eburn[i] <= 0.0f) continue;
        int rem = (int)s->eburn[i] - 1;
        if (rem < 0) rem = 0;
        s->eburn[i] = (float)rem;
        int fires = (burn_per >= 1 && (rem % burn_per) == 0);
        if (fires && tick_words) fires = (int)((tick_words[i >> 5] >> (i & 31u)) & 1u);
        if (!fires) continue;
        bt_burn_tick_one(s, i, r);
        if (s->burn_head[i]) bt_burn_sources_refresh(s, i, 1);
    }
    if (s->scalar_effect[BT_ISTR_BURNING_SPREAD] > 0.0f) bt_burn_spread(s);
}

/* Serial reference: the modulo test is evaluated inline (tick_words == NULL). */
BT_HD static void bt_burn_tick(BT_DEVICE BtState* s, BT_THREAD float* r) {
    bt_burn_tick_cand(s, 0, r);
}

/* ---------------------------------------------------------------------------
 * Item / structure / burning / explosion phase of one combat tick.
 *
 * This is the whole phase in the serial core's own order and is THE definition
 * of it: bt_core_step calls exactly this.  A parallel backend (e.g.
 * ocean/brotato/brotato_gpu_itemsfx.cuh) overrides the BT_ITEMSFX_PHASE macro
 * BEFORE including brotato_core.h to substitute its own schedule of the same
 * per-item functions; the default expansion is this serial function, so a
 * backend that does nothing keeps the byte-identical original behaviour.
 * ------------------------------------------------------------------------- */
BT_HD static void bt_itemsfx_phase_serial(BT_DEVICE BtState* s, BT_THREAD float* r) {
    bt_structure_spawning_tick(s);
    (void)bt_item_expl_landmine_tick(s);
    /* The burning tick is NOT here: its Timer runs in the internal pass, BEFORE
     * the group pass -- see BT_TIMER_PHASE in bt_core_step.  Removing it from
     * this phase (and from the parallel itemsfx schedule that mirrors it) is what
     * keeps ONE tick per frame. */
    (void)bt_item_expl_tick(s, r);
}

/* ---------------------------------------------------------------------------
 * Step-scheduling hooks (FALLBACK definitions).
 *
 * bt_core_step is a sequence of spans. A span is either SERIAL - exactly one
 * lane may execute it, because it does read-modify-write on shared
 * scalars/queues/counters (s->rng, episode_return, pool ordinals, the reward
 * ledger) and concurrent RMW is a data race under independent thread scheduling
 * and the C++ memory model, even when every writer computes the same value - or
 * COOP - all lanes of the group enter the phase together and cooperate, with a
 * group barrier released at the boundary.
 *
 * These defaults make every span run inline with no barrier: exactly what the
 * CPU build, the Metal build, the CPU trainer, the land gate and the plain
 * one-thread-per-env CUDA kernel need. They are CPU-NEUTRAL by construction
 * (BT_SERIAL(x) is just `x` in its original position, so no operation is
 * reordered and no FP/RNG result changes). A GPU dispatcher defines the real
 * forms BEFORE including this header and these are skipped; see
 * ocean/brotato/brotato_gpu_framework.cuh (host-armed btf_group_bp: 1 = every
 * thread is a leader, 32 = one warp per env with lane 0 owning every serial
 * span).
 * ------------------------------------------------------------------------- */
#ifndef BTF_IS_LEADER
#define BTF_IS_LEADER() 1
#endif
#ifndef BT_SERIAL
#define BT_SERIAL(...) do { __VA_ARGS__ } while (0)
#endif
#ifndef BT_COOP
#define BT_COOP(...) do { __VA_ARGS__ } while (0)
#endif

/* The default bodies below are the serial core functions, so each runs on lane 0
 * only (BT_SERIAL) inside the cooperative phase boundary that bt_core_step opens
 * with BT_COOP. A backend that pre-defines the macro (ocean/brotato/
 * brotato_gpu_combat.cuh, brotato_gpu_itemsfx.cuh) replaces the whole thing. */
#ifndef BT_ITEMSFX_PHASE
#define BT_ITEMSFX_PHASE(s, r) BT_SERIAL( bt_itemsfx_phase_serial((s), (r)); )
#endif
/* Timer rank of the frame: unit.tscn's BurningTimer is a physics Timer whose
 * `timeout` runs in SceneTree::iteration's "physics_process_internal" pass --
 * BEFORE the "physics_process" group pass and before that iteration's
 * MessageQueue::flush (scene_tree.cpp:603-609).  bt_core_step calls this before
 * its group pass, so the burn tick's take_damage lands before every
 * Unit._physics_process and before the deferred area hits, and its
 * call_deferred("die") is queued ahead of the dies the flush itself queues
 * (unit.gd:344-356) -- bt_queue_burn_kill / bt_drain_kill_q keep that rank.  A
 * backend with a parallel burn schedule pre-defines BT_TIMER_PHASE; it must NOT
 * also tick the burn inside its BT_ITEMSFX_PHASE, or the frame burns twice. */
#ifndef BT_TIMER_PHASE
#define BT_TIMER_PHASE(s, r) BT_SERIAL( bt_burn_tick((s), (r)); )
#endif

/* Queue one enemy/neutral shot -> PLAYER pair for the next frame's flush.  Same
 * fail-closed contract as the projectile half: a pair that does not fit is
 * DROPPED and BT_CAP_HITQ latches (never a silent reorder or a wrapped count).
 * The shot is NOT stopped here -- the source's `stop()` runs from its
 * `hit_something` signal, which the deferred handler emits at the flush
 * (enemy_projectile.gd:12-13). */
BT_HD static void bt_player_hitq_enqueue(BT_DEVICE BtState* s, int i) {
    if ((int)s->hitq.np >= BT_HITQ_CAP) {
        s->hitq.overflow = 1;
        BT_CAP_LATCH(s, BT_CAP_HITQ);
        return;
    }
    int q = (int)s->hitq.np++;
    s->hitq.pa[q] = (short)i;
    s->hitq.pa_cre[q] = s->prcre[i];
}

/* --- #18 the enemy/neutral projectile list step (projectile.gd:28-64).
 *
 * Extracted verbatim from bt_core_step so the harness and the intra-env
 * parallel schedule can run it standalone. `first_hit` is an optional
 * per-projectile hint (a pre-step snapshot lower bound on the first enemy slot
 * a *friendly* shot's Hitbox can touch; -1 = none). It is a pure speed-up: the
 * body re-tests every j from first_hit[i] on, and every skipped j had a false
 * predicate at the snapshot that cannot become true during the step (enemy
 * positions are frozen for the whole step and `ealive` only loses entries).
 * The serial reference is bt_eproj_phase(s, r, 0). --- */
BT_HD static void bt_eproj_phase(BT_DEVICE BtState* s, BT_THREAD float* r,
                                 const int* first_hit) {
    for (int i = 0; i < (int)s->pr_used; i++) {
        if (!s->pralive[i]) continue;
        if (s->prage[i] < 0.0f) { s->prage[i] = 0.0f; continue; }
        float dt = BT_DT * (s->prfriendly[i] ? 1.0f : bt_enemy_time_factor(s, s->prsrc[i]));
        int hell = s->pr_bhgen[i] != BT_BH_NOT_HELL;
        if (hell && bt_bh_projectile_out(s, i)) { s->pralive[i] = 0; continue; }
        int lsh = (int)s->prshape[i];
        if (lsh == BT_SHAPE_ORBIT) {
            /* moved by bt_orbit_step; Area2D area_entered: one report per entry */
            int in = bt_proj_hits_player(s, i);
            if (in && !s->pr_data[i].orbit.inside) bt_player_hitq_enqueue(s, i);
            s->pr_data[i].orbit.inside = (unsigned char)in;
            continue;
        }
        if (hell) {
            bt_bh_projectile_move(s, i);
        } else if (lsh == BT_SHAPE_LASER || lsh == BT_SHAPE_LASER_CENTER) {
            /* enemy_laser.gd:60-63: glued to the shooter's node, which outlives
             * the 53-frame beam even when the shooter dies (death clip) */
            int src = (int)s->prsrc[i];
            if (src < BT_MAX) { s->prx[i] = s->ex[src] + s->pr_data[i].laser.x; s->pry[i] = s->ey[src] + s->pr_data[i].laser.y; }
        } else if (lsh == BT_SHAPE_LASER_FOLLOW) {
            /* enemy_laser_follow.gd:69-83: lerp_angle(current, desired,
             * tracking_speed * delta) toward the target, origin fixed */
            int src = (int)s->prsrc[i];
            float tgx = s->px, tgy = s->py;
            if (src < BT_MAX && s->e_charmed[src]) bt_enemy_charm_target(s, src, &tgx, &tgy);
            float want = bt_atan2f(tgy - s->pry[i], tgx - s->prx[i]);
            float diff = bt_fmodf(want - s->prrot[i], 2.0f * BT_PI);
            float dist = bt_fmodf(2.0f * diff, 2.0f * BT_PI) - diff;
            s->prrot[i] += dist * (BT_LASER_TRACKING * dt);
        } else {
            s->prx[i] += s->prvx[i] * dt;
            s->pry[i] += s->prvy[i] * dt;
        }
        s->prage[i] += dt;
        int sh = (int)s->prshape[i];
        float tstop = bt_proj_shape_stop(sh);
        if (tstop >= 0.0f && s->prage[i] >= tstop) {
            s->pralive[i] = 0;
            /* enemy_projectile.gd:41-45 stop(from_screen_border = false) spawns an
             * evolution puddle when pillar/slash animations end; EnemyLaser extends
             * Projectile directly and does not spawn evolution puddles. */
            if (!s->prfriendly[i] && !BT_SHAPE_IS_LASER(sh)) bt_puddle_projectile(s, i);
            continue;
        }
        // bullet_hell_projectile.tscn 单独处理离场条件。
        if (!hell && bt_proj_shape_leaves(sh) && !bt_map_camera_contains(s, s->prx[i], s->pry[i])) {
            s->pralive[i] = 0;
            continue;
        }
        if (!bt_proj_shape_active(sh, s->prage[i])) continue;
        if (!s->prfriendly[i]) {
            for (int p = 0; p < s->pet_n; p++) {
                if (!s->pet_alive[p] || s->pet_subclass[p] != 1 ||
                    s->pet_invulnerable_cd[p] > 0.0f) continue;
                int ai = bt_pet_ai_index_row((int)s->pet_opcode[p], (int)s->pet_row[p]);
                int g = bt_pet_scene_geom((int)s->pet_row[p]);
                if (ai < 0 || g < 0) continue;
                float dx = s->prx[i] - s->pet_x[p], dy = s->pry[i] - s->pet_y[p];
                float rr = s->prrad[i] + BT_ITEM_SCENES[g].hurt_radius;
                if (dx * dx + dy * dy > rr * rr) continue;
                s->pet_invulnerable_cd[p] = BT_PET_AI[ai].invulnerable_cooldown;
                s->pet_hp[p] -= s->prdmg[i];
                s->pralive[i] = 0;
                if (s->pet_hp[p] <= 0.0f) {
                    s->pet_alive[p] = 0;
                    s->pet_ai_init[p] = 0;
                    s->dino_egg_destroyed[0] = 1;
                }
                break;
            }
            if (!s->pralive[i]) continue;
        }
        if (s->prfriendly[i]) {
            /* pet/turret shot: damage enemies */
            int jstart = first_hit ? first_hit[i] : 0;
            if (jstart < 0) jstart = BT_MAX;   /* snapshot found no candidate */
            for (int j = bt_enemy_next(s, jstart, BT_ENEMY_SCAN_HITTABLE); j < (int)s->e_used; j = bt_enemy_next(s, j + 1, BT_ENEMY_SCAN_HITTABLE)) {
                if (!s->ealive[j] || !bt_proj_hits_enemy(s, i, j)) continue;
                /* pachycephalosaurus.gd:6-19: a deflecting unit swallows a
                 * shooting pet's hit (flash_shield, no hurt). */
                if (s->e_deflect[j] && s->pr_pet[i]) continue;
                /* fly.gd:6-11: the target's Hurtbox area_entered handler runs
                 * BEFORE the deferred damage (unit.gd:610-611 defers the hurt),
                 * so a shooting Pet's shot rolls the reaction chance here,
                 * ahead of every damage draw below. */
                bt_enemy_hurtbox_entered(s, j, s->pr_pet[i] ? BT_HIT_FROM_PET_SHOOTER : BT_HIT_FROM_OTHER);
                /* unit.gd:552-578: a hitbox carrying an ExplodingEffect (the
                 * rocket turret's shot, turret.gd:115) spawns the explosion
                 * AT THE TARGET and deals no direct damage. */
                int summon = (int)s->pr_summon[i] - 1;
                if (summon >= 0 && s->pet_opcode[summon] == BT_ITEMEFF_MOSQUITOR && !s->eneutral[j]) {
                    BT_CONST_PTR(BtItemEff) effect = &BT_ITEM_EFF_ROWS[s->pet_row[summon]];
                    bt_enemy_hit_add_one(&s->ehitfx, j, effect->scene, effect->value2,
                                         effect->duration_secs * 60, effect->max_stacks, effect->max_procs);
                }
                if (summon >= 0 && s->pet_opcode[summon] == BT_ITEMEFF_TURRET) {
                    BT_CONST_PTR(BtItemEff) turret = &BT_ITEM_EFF_ROWS[s->pet_row[summon]];
                    for (int k = 0; bt_eff_sub(turret, k); k++)
                        bt_enemy_hit_apply_row(s, j, BT_ITEM_EFF_INDEX[turret->sub_first + k], 0.0f, 0u);
                }
                if (bt_item_expl_projectile_hit(s, i, j)) { s->pralive[i] = 0; break; }
                /* unit.gd:285-300 + get_damage_value + boss.gd:52-58: the shared
                 * enemy-hit primitive applies G1 on the PRE-crit value, the
                 * per-target crit, the above-hp bonus %, FLAT armor and the
                 * neutral resolve hook.  The shot's own burning_data
                 * (weapon_service.gd:296-333, carried by prburn_*) rides the same
                 * call; a pet shot carries no ChanceStatDamageEffect proc, so
                 * proc is 0.  NOTE: the burn roll is deliberately left INSIDE the
                 * primitive (applied after the damage) because moving it before
                 * the crit roll shifts the stored burn frame count by one
                 * (tests/test_brotato_curse_weapons.cpp); reordering needs the
                 * engine frame semantics of the burn tick, tracked separately. */
                BtShotEffects effects = bt_projectile_effects(s, i);
                int is_crit = (!(s->e_box[j] & BT_EBOX_NO_DAMAGE) && effects.crit_chance > 0.0f &&
                               (float)bt_rng_bounded(&s->rng, 1000u) * 0.001f <
                               effects.crit_chance) ? 1 : 0;
                int k = 0;
                /* unit.gd:348: the pet/turret shot's Hitbox carries
                 * knockback_direction = its travel direction (weapon_service.gd
                 * :360) with the sim's unmodelled amount treated as 0, so die()
                 * seeds the death drift with the 0.2/0.8 weighted direction at
                 * MIN_DEATH_KNOCKBACK floor.  The victim sample is the lagged
                 * Node transform (s->ehx/s->ehy), as in bt_melee_knockback. */
                {
                    BtVec2 hbdir = bt_v2normalized(bt_v2(s->prvx[i], s->prvy[i]));
                    BtVec2 dir = bt_knockback_direction_weighted(hbdir, bt_v2(s->px, s->py),
                                                                bt_v2(s->ehx[j], s->ehy[j]));
                    BtVec2 dkb = bt_death_knockback(dir, 0.0f);
                    s->edkbx[j] = dkb.x; s->edkby[j] = dkb.y;
                }
                float burn_chance = effects.burn_chance;
                if (summon >= 0 && s->scalar_effect[BT_ISTR_BURNING_STACKS] > 0.0f) {
                    if (bt_chance(s, burn_chance))
                        bt_apply_burn_from(s, j, 0x80000000u + (unsigned int)summon, effects.burn_dmg, effects.burn_dur);
                    burn_chance = 0.0f;
                }
                (void)bt_item_expl_hit_enemy(s, j, s->prdmg[i], is_crit, effects.crit_dmg,
                                             burn_chance, effects.burn_dmg,
                                             effects.burn_dur, 0.0f, 0.0f, 0, 1, &k, 0);
                if (k) { *r += s->rew.kill; s->ep_rew_kill += s->rew.kill; }
                s->pralive[i] = 0;
                break;
            }
            continue;
        }
        if (bt_proj_hits_player(s, i)) {
            /* The Area2D pair is only REPORTED here; the player's own handler is
             * deferred (unit.gd:610-611 via unit.tscn's Hurtbox connection), so
             * this frame neither damages nor stops the shot: both land at the
             * next frame's flush (bt_player_hitq_apply), exactly like the
             * contact hit.  Every shot that reports the player this frame is
             * queued (there is no one-hit-per-frame gate: the source runs one
             * deferred handler per reported pair, and the iframe guard inside
             * bt_player_damage is what turns the later ones away). */
            bt_player_hitq_enqueue(s, i);
        }
    }
}

/* --- #20 player/enemy contact. Two independent steps: (a) apply the hit the
 * previous step queued (RNG + serial, uses bt_player_damage), (b) probe this
 * step's pair and queue the next. The probe is a pure, order-free scan -- the
 * LOWEST matching slot wins -- so a lane group can evaluate candidates in
 * parallel and take the min index (btf_combat_phase_player_contact), while the
 * serial reference below runs the same probe in slot order. Extracted verbatim
 * from bt_core_step. --- */
/* The PLAYER half of the frame's MessageQueue::flush: every enemy/neutral
 * projectile that reported the player at the previous step's
 * Physics2DServer::step resolves here, in report order (the slot scan, which is
 * the serial reference for the physics server's pair order).  This is the same
 * flush the contact hit above uses -- the source runs ONE
 * `deferred_hurt_handler` queue for both, and the player's Hurtbox handler is
 * the same unit.gd one an enemy's is.  A pair whose shot already returned to
 * the pool (unit.gd:537 `hitbox.active` == `pralive`) is dropped, and the hit
 * stops its shot whether or not it dealt damage (`EnemyProjectile.
 * _on_Hitbox_hit_something` -> `stop()`, enemy_projectile.gd:12-13, runs from
 * the hitbox's `hit_something` at the END of the handler). */
BT_HD static void bt_player_hitq_apply(BT_DEVICE BtState* s, BT_THREAD float* r) {
    int n = (int)s->hitq.np;
    s->hitq.np = 0;
    /* one victim (the player), so the resolution order is the HITBOX creation
     * order: the bridge's `_hurt_before` key with the victim term constant. */
    for (int a = 1; a < n; a++) {
        unsigned int cr = s->hitq.pa_cre[a]; short pi = s->hitq.pa[a];
        int b = a - 1;
        while (b >= 0 && s->hitq.pa_cre[b] > cr) {
            s->hitq.pa_cre[b + 1] = s->hitq.pa_cre[b]; s->hitq.pa[b + 1] = s->hitq.pa[b];
            b--;
        }
        s->hitq.pa_cre[b + 1] = cr; s->hitq.pa[b + 1] = pi;
    }
    for (int q = 0; q < n; q++) {
        int i = (int)s->hitq.pa[q];
        if (i < 0 || i >= BT_MAX_PROJ) continue;
        if (!s->pralive[i]) continue;  /* `hitbox.active` false: stopped/returned */
        double dmg = s->prdmg[i];
        if (s->prshape[i] == BT_SHAPE_ORBIT) {
            /* enemy.gd:231-233 set_additional_projectile_damage tracks the
             * owner's _damage_percent_modifier; the bullet stays (destroy_on_hit
             * false, enemy_projectile_rotating.gd:24-26) */
            int src = (int)s->prsrc[i];
            dmg = bt_enemy_final_damage(s, s->prdmg[i], src < BT_MAX ? s->e_dmg_pct[src] : 0.0f);
            float taken_o = bt_player_damage(s, dmg, 1, src, r);
            if (taken_o > 0.0f) *r += bt_reward_dmg_penalty(s, taken_o);
            continue;
        }
        float taken = bt_player_damage(s, dmg, 1, (int)s->prsrc[i], r);
        s->pralive[i] = 0;             /* enemy_projectile.gd:12-13: stop on hit */
        bt_puddle_projectile(s, i);    /* enemy_projectile.gd:41-45 */
        if (taken > 0.0f) *r += bt_reward_dmg_penalty(s, taken);
    }
}

BT_HD static void bt_player_contact_apply(BT_DEVICE BtState* s, BT_THREAD float* r) {
    int i = (int)s->epend;
    s->epend = -1;
    if (i >= 0 && i < BT_MAX && s->ealive[i]) {
        float taken = bt_player_damage(s, s->edmg[i], 1, i, r);
        if (taken > 0.0f) *r += bt_reward_dmg_penalty(s, taken);
    }
    /* The enemy-side aftermath runs for EVERY pair the flush reported, not only
     * the slot that dealt damage.  Retail's handler is deferred per reported
     * pair (unit.gd:610-611) and the damage guard sits INSIDE it
     * (player.gd:425/535), so an enemy whose hit was turned away by the
     * invincibility timer still reaches `hitbox.hit_something` (unit.gd:608).
     * The decaying slow (enemy.gd:321-322) and the pursuer reset
     * (pursuer.gd:94-99) are therefore not conditional on `taken > 0`. */
    for (int j = bt_enemy_next(s, 0, 1); j < (int)s->e_used; j = bt_enemy_next(s, j + 1, 1)) {
        if (!s->e_contact[j]) continue;
        s->e_contact[j] = 0;
        if (!s->ealive[j]) continue;
        /* enemy.gd:321-322 _on_hit_something: decaying slow on contact */
        float dec = bt_maxf(BT_ENEMY_HIT_DECAY_MIN, s->espd[j] * BT_ENEMY_HIT_DECAY_PCT);
        s->edecay[j] = bt_add_decaying_speed((int)(-dec), s->espd[j], s->edecay[j]);
        /* pursuer.gd:94-99 _on_hit_something: the base handler above (Enemy's
         * decaying slow) then, when the scene sets
         * reset_nb_times_boosted_on_hit, nb_times_boosted = 0 and
         * bonus_speed = 0 -- the WHOLE bonus, not just the self-boost part (the
         * campaign pursuer sets the flag true; dlc_1 viperfish sets it false).
         * The hitbox signal fires on the hurt handler's completion, so this runs
         * whether or not the damage was dodged/absorbed (unit.gd:612). */
        BT_CONST_PTR(BtSelfBoost) SB = &BT_KIND_SELFBOOST[s->ekind[j]];
        if (SB->max_boosts > 0 && SB->reset_on_hit) {
            s->enboost[j] = 0;
            s->ebonus[j] = 0.0f;
        }
        bt_anglerfish_hit(s, j, s->ekind[j]);
    }
}

/* One flush: the contact hit, then the projectile hits (their pairs were formed
 * earlier in the frame than the contact probe's).  This is the default body of
 * the BT_CONTACT_APPLY_PHASE hook and the serial reference for it. */
BT_HD static void bt_player_hurt_flush(BT_DEVICE BtState* s, BT_THREAD float* r) {
    bt_player_contact_apply(s, r);
    bt_player_hitq_apply(s, r);
}

/* Does enemy `i`'s contact Hitbox overlap the player Hurtbox this step? Pure:
 * reads only the step's frozen enemy snapshot (ehx/ehy), the player Hurtbox and
 * the static geometry. */
BT_HD static int bt_player_contact_probe(BT_DEVICE BtState* s, int i) {
    /* RunData.invulnerable: the player's Hurtbox is disabled (player.gd:114-115
     * disable_hurtbox), so the enemy's contact Hitbox never reports it -- the
     * overlap test is false for every enemy and NO hit (hence no iframe/dodge
     * roll, no decaying-slow on the enemy) is registered.  Pure early-out: the
     * tag does not touch the step's physics or RNG. */
    if (s->invulnerable) return 0;
    if (s->p_hurtbox_frames > 0.0f) return 0;
    if (!s->ealive[i] || s->esup[i]) return 0;
    /* charm:88: a charmed unit's Hitbox is on PET_PROJECTILES, invisible
     * to the player's Hurtbox mask (player.tscn 20). */
    if (bt_enemy_charmed(s, i)) return 0;
    BT_CONST_PTR(BtBodyPhysics) G = bt_kgeom(s, i);
    if (!G->has_hitbox) return 0;
    float hurt_x = s->px, hurt_y = s->py + BT_PLAYER_HURT_Y;
    float hx = s->ehx[i] + G->hit_x, hy = s->ehy[i] + G->hit_y;
    return bt_phys_shape_overlap(bt_v2(hurt_x, hurt_y), BT_PLAYER_HURT_R, 0.0f, 0.0f,
                                 BT_PHYS_SHAPE_CIRCLE,
                                 bt_v2(hx, hy), G->hit_radius, G->hit_height, G->hit_rotation,
                                 G->hit_shape ? BT_PHYS_SHAPE_CAPSULE : BT_PHYS_SHAPE_CIRCLE,
                                 0);
}

BT_HD static void bt_player_contact_phase(BT_DEVICE BtState* s, BT_THREAD float* r) {
    /* the same flush the BT_CONTACT_APPLY_PHASE hook runs (a no-op for the
     * parts the earlier call already consumed) */
    bt_player_hurt_flush(s, r);
    s->epend = -1;
    bt_zero_u8(s->e_contact, s->e_used);
    for (int i = bt_enemy_next(s, 0, BT_ENEMY_SCAN_HITTABLE); i < (int)s->e_used; i = bt_enemy_next(s, i + 1, BT_ENEMY_SCAN_HITTABLE)) {
        /* EVERY reported pair, not just the lowest: each one gets its own
         * deferred handler next frame (see BtState.e_contact). */
        if (s->e_jump_flags[i] & 1u) continue;   /* hitbox disabled mid jump */
        if (s->e_box[i] & BT_EBOX_NO_HIT) continue;
        if (!bt_player_contact_probe(s, i)) continue;
        s->e_contact[i] = 1;
        if (s->epend < 0) s->epend = (short)i;
    }
}

/* Further `death`-clip advances until its method key fires: the first m >= 1
 * whose position reaches the 1.0 s clip length, in the SAME float32 arithmetic
 * the AnimationPlayer uses (`pos + playback_speed * delta`, delta = the fixed
 * 1/60 idle step).  With playback_speed 1 the float32 sum of sixty 1/60 steps is
 * 0.99999970, so m = 61 -- which is exactly why a hit kill observes its node for
 * 60 rows (it starts one advance in) and an idle-pass kill for 61.  Used to
 * rescale a dying node's window when the clip's playback_speed changes. */
BT_HD static int bt_death_frames_left(float pos, float speed) {
    int m = 0;
    while (pos < 1.0f && m < BT_POOL_DEATH_FRAMES + BT_POOL_DEATH_IDLE_EXTRA + 1) {
        pos = pos + speed * BT_DT;
        m++;
    }
    return m;
}

// unit.gd:676–690,754–755，持续重叠期间不会再次触发 area_entered。
BT_HD static int bt_charm_overlap(BT_CONST_PTR(BtBodyPhysics) G, BT_CONST_PTR(BtBodyPhysics) H,
                                   float ix, float iy, float jx, float jy) {
    return bt_phys_shape_overlap(bt_v2(ix + G->hit_x, iy + G->hit_y),
                                 G->hit_radius, G->hit_height, G->hit_rotation,
                                 G->hit_shape ? BT_PHYS_SHAPE_CAPSULE : BT_PHYS_SHAPE_CIRCLE,
                                 bt_v2(jx + H->hurt_x, jy + H->hurt_y),
                                 H->hurt_radius, H->hurt_height, H->hurt_rotation,
                                 H->hurt_shape ? BT_PHYS_SHAPE_CAPSULE : BT_PHYS_SHAPE_CIRCLE,
                                 0);
}

BT_HD static void bt_charm_contact_step(BT_DEVICE BtState* s, BT_THREAD float* reward) {
    for (int i = bt_enemy_next(s, 0, 1); i < (int)s->e_used; i = bt_enemy_next(s, i + 1, 1)) {
        if (!s->ealive[i] || s->eneutral[i] || s->esup[i]) continue;
        if (!bt_enemy_charmed(s, i)) continue;
        BT_CONST_PTR(BtBodyPhysics) G = bt_kgeom(s, i);
        if (!G->has_hitbox) continue;
        for (int j = bt_enemy_next(s, 0, BT_ENEMY_SCAN_HITTABLE); j < (int)s->e_used; j = bt_enemy_next(s, j + 1, BT_ENEMY_SCAN_HITTABLE)) {
            if (j == i || !s->ealive[j] || s->eneutral[j] || s->e_charmed[j] || s->epend_die[j]) continue;
            BT_CONST_PTR(BtBodyPhysics) H = bt_kgeom(s, j);
            if (!H->has_hurtbox) continue;
            if (!bt_charm_overlap(G, H, s->ex[i], s->ey[i], s->ex[j], s->ey[j])) continue;
            if (s->e_charm_timer[i] < BT_CHARM_DURATION - BT_DT &&
                bt_charm_overlap(G, H, s->ehx[i], s->ehy[i], s->ehx[j], s->ehy[j])) continue;
            int k = 0;
            /* unit.gd:348: the enemy contact Hitbox leaves knockback_direction
             * (0,0) and amount 0, so a killed target still drifts on the
             * weighted direction floored at MIN_DEATH_KNOCKBACK_AMOUNT.  The
             * victim sample is the lagged Node transform (s->ehx/s->ehy). */
            {
                BtVec2 dir = bt_knockback_direction_weighted(bt_v2zero(),
                                                             bt_v2(s->px, s->py),
                                                             bt_v2(s->ehx[j], s->ehy[j]));
                BtVec2 dkb = bt_death_knockback(dir, 0.0f);
                s->edkbx[j] = dkb.x; s->edkby[j] = dkb.y;
            }
            (void)bt_item_expl_hit_enemy(s, j, s->edmg[i], 0, 1.0f,
                                         0.0f, 0.0f, 0.0f, 0.0f, 0.0f, -1, 0, &k, 0);
            s->e_contact[i] = 1;
            if (k) {
                *reward += s->rew.kill;
                s->ep_rew_kill += s->rew.kill;
            }
        }
    }
}

/* One frame of a killed unit's death animation, run exactly where the live
 * enemy loop runs (its velocity for the NEXT step is what the loop caches) and
 * exactly ONCE per frame -- the wave-end window does not tick it again.
 * Entity.death_animation_finished -> free_entity -> add_node_to_pool removes
 * the node after that many frames of the animation (entity.tscn's `death`
 * method key at t=1.0 s): BT_POOL_DEATH_FRAMES for a death the engine
 * registered from the physics pass, one more (BT_POOL_DEATH_IDLE_EXTRA) for one
 * it registered from the IDLE pass, which misses the kill frame's own
 * AnimationPlayer advance -- see bt_enemy_clean_up_room.  Until then the node
 * keeps moving: Unit._physics_process still runs (Godot dispatches the script
 * virtual multilevel) with _can_move false, so its only velocity is
 * get_next_knockback_value() -- the stored knockback_vector decayed by
 * linear_interpolate(ZERO, 0.1) once per frame and
 * scaled by 100 - resistance*100 (unit.gd:230-239).  Enemy._physics_process
 * returns early on dead, so no attack/target work happens.  The node's
 * CollisionShape and Hurtbox are disabled, so this integrates the drift
 * directly instead of through the contact solver.
 *
 * The clip itself advances here too: AnimationPlayer defaults to
 * playback_process_mode = IDLE and moves `current_animation_position` by
 * playback_speed * delta per idle frame in float32 (animation_player.cpp
 * `PlaybackData::pos`, `_animation_process_data`: delta = p_delta * speed_scale
 * * cd.speed_scale, next_pos = pos + delta, clamped to the length), and the
 * method key at t=1.0 fires on the first frame whose advance reaches the
 * length, in that same idle pass's deferred flush.  `edying` is the resulting
 * remaining animation countdown (it already carries the kill-path offset), so
 * edpos/edspd only have to answer "when does the window END": the position is
 * advanced with the current speed, and a writer that changes that speed in this
 * frame rescales the countdown from the position reached.  Only one writer can
 * still fire on a dead node -- a behavior Timer, i.e. a plain child node:
 * charging_attack_behavior.gd:124-127 (`on_unlock_move_timer_timeout`) sets
 * playback_speed = _idle_playback_speed.  Its clock is `echarge` (the same
 * unlock Timer, in frames), which the live loop stops ticking at the kill, so
 * it is ticked here for as long as the dash's timer is still running. */

BT_HD static void bt_enemy_dying_step(BT_DEVICE BtState* s) {
    for (int j = bt_enemy_next(s, 0, 2); j < (int)s->e_used; j = bt_enemy_next(s, j + 1, 2)) {
        if (s->edying[j] == 0) continue;
        if (s->eburn[j] > 0.0f) s->eburn[j] -= 1.0f;
        if (s->e_death_shot_delay[j] > 0) {
            s->e_death_shot_delay[j]--;
            if (s->e_death_shot_delay[j] == 0) {
                short dd = BT_KIND_DEATH_DELAYED_SHOT[s->ekind[j]];
                if (dd >= 0)
                    bt_enemy_death_fire_at(s, j, BT_DEATH_SHOTS[dd],
                                           s->e_death_shot_x[j], s->e_death_shot_y[j]);
            }
        }
        /* this frame's displacement: the velocity cached last frame (for the
         * death frame that is still the live body's cached velocity, which is
         * why the node moves exactly like a live unit one more step). */
        float nx = s->ex[j] + s->edvx[j] * BT_DT;
        float ny = s->ey[j] + s->edvy[j] * BT_DT;
        /* unit.gd:_integrate_forces clamps the next position into the zone
         * rect; the arena is the whole zone for every shipped wave. */
        if (nx < 0.0f) nx = 0.0f; else if (nx > bt_generation_map_width(s)) nx = bt_generation_map_width(s);
        if (ny < 0.0f) ny = 0.0f; else if (ny > bt_generation_map_height(s)) ny = bt_generation_map_height(s);
        s->ex[j] = nx; s->ey[j] = ny;
        /* cache the NEXT step's velocity: the death knockback, decayed once. */
        BT_CONST_PTR(BtBodyPhysics) G = bt_kgeom(s, j);
        BtKnockbackTick tick = bt_knockback_advance(bt_v2(s->edkx[j], s->edky[j]),
                                                    G->knockback_resistance);
        s->edkx[j] = tick.stored.x; s->edky[j] = tick.stored.y;
        s->edvx[j] = tick.velocity.x; s->edvy[j] = tick.velocity.y;
        /* this frame's idle-pass advance of the `death` clip. */
        s->edpos[j] = s->edpos[j] + s->edspd[j] * BT_DT;
        if (s->echarge[j] > 0.0f) {
            s->echarge[j] -= 1.0f;
            if (s->echarge[j] <= 0.0f) {
                /* the Timer's timeout ran in THIS frame's idle pass, AFTER the
                 * AnimationPlayer's advance, so the new speed takes effect from
                 * the next advance and the frames left are rescaled from the
                 * position reached (measured: seed-1 wave-20 predator, timer
                 * 0.366667 s = 22 frames left at the kill row, expires on row
                 * 261 at position 0.366667, playback_speed -> 2.398599, node
                 * gone on row 277 = kill 239 + 38 instead of 61). */
                s->edspd[j] = s->edidl[j];
                bt_enemy_set_dying(s, j, (unsigned char)bt_death_frames_left(s->edpos[j], s->edspd[j]));
                continue;   /* this frame is counted by the rescaled window */
            }
        }
        if (--s->edying[j] == 0) {
            bt_enemy_set_dying(s, j, 0);
            /* the animation method key fires: free_entity()/add_node_to_pool
             * takes the node out of the tree, so the observation stops seeing
             * it from this frame on.  Unit._integrate_forces_velocity is a NODE
             * member (unit.gd:149-155) and survives the pooling, so the value
             * cached for this frame is what the respawn's first step will
             * integrate: hand it to the instance (pool_lastvx/vy) instead of
             * dropping it with the slot. */
            unsigned short inst = s->e_dead_inst[j];
            if (inst != (unsigned short)BT_POOL_NO_INST) {
                s->pool_lastvx[inst] = s->edvx[j];
                s->pool_lastvy[inst] = s->edvy[j];
            }
            s->e_dead_inst[j] = (unsigned short)BT_POOL_NO_INST;
            s->edvx[j] = 0.0f; s->edvy[j] = 0.0f;
            s->edkx[j] = 0.0f; s->edky[j] = 0.0f;
            s->edpos[j] = 0.0f; s->edspd[j] = 0.0f;
        }
    }
}

/* Overridable phase hooks. The default (`bt_core_step` as written in the core)
 * is the serial path; an includer that wants a phase routed through the
 * intra-env parallel schedule pre-defines these before including this header
 * (ocean/brotato/brotato_gpu_combat.cuh does exactly that, mirroring the
 * bt_phys_step hook in brotato_gpu_framework.cuh). Defining them elsewhere
 * changes NOTHING when no parallel context is armed. */
#ifndef BT_EPROJ_PHASE
#define BT_EPROJ_PHASE(s, r) BT_SERIAL( bt_eproj_phase((s), (r), 0); )
#endif
#ifndef BT_WPROJ_PHASE
#define BT_WPROJ_PHASE(s, r) BT_SERIAL( (void)bt_wproj_step((s), (r)); )
#endif
#ifndef BT_CONTACT_PHASE
#define BT_CONTACT_PHASE(s, r) BT_SERIAL( bt_player_contact_phase((s), (r)); )
#endif
/* The (serial, RNG-consuming) apply half of the contact phase, hoisted on its
 * own because bt_core_step calls it BEFORE BT_ITEMSFX_PHASE: the engine's
 * MessageQueue::flush (SceneTree::iteration, scene/main/scene_tree.cpp:609)
 * runs the queued hurt_area_entered_deferred BEFORE Physics2DServer::step()
 * resolves that frame's Area2D pairs (main/main.cpp:2383-2410), and the
 * explosion a Bull hurt spawns must therefore already exist when the frame's
 * explosion tick runs. A backend that pre-defines BT_CONTACT_PHASE for the
 * parallel probe may leave this default in place: bt_player_contact_phase then
 * calls bt_player_contact_apply again, which is a no-op because epend was
 * already consumed here. */
#ifndef BT_CONTACT_APPLY_PHASE
#define BT_CONTACT_APPLY_PHASE(s, r) BT_SERIAL( bt_player_hurt_flush((s), (r)); )
#endif

/* WaveTimer's TickTimer, modelled here because its timeout is a global RNG
 * consumer: ui/hud/wave_timer.gd:14-17 starts the (repeating, wait_time 1.0;
 * main.tscn:882 declares no properties) TickTimer on the first frame the wave
 * clock reads below 6.0 s, and :29-31 plays
 * SoundManager.play(Utils.get_rand_element(tick_sounds), 0, 0.1, true) on every
 * timeout.  `tick_sounds` is the scene's OWN one-element export array
 * (ui/sounds/clock_tick_01.wav), not one of the sound arrays the bridge empties
 * for audio_rng == 0: the Array.pick_random draw is therefore ONE global word in
 * BOTH audio modes, exactly like the player's step_sounds pick in
 * bt_player_visual_emit_steps.  The `true` is always_play, the main queue's
 * force-admit path; the playback pitch itself is drawn only under
 * audio_rng == 1 (inside bt_main_audio_step).  Godot's Timer fires on the
 * decrement that takes time_left negative (scene/main/timer.cpp:65-78), i.e.
 * every 60 frames for wait_time 1.0 with the f32 physics delta
 * ((float)(1/60) * 60 > 1.0, the same arithmetic bt_timer_frames pins), and
 * `time_left += wait_time` keeps that spacing on every repeat. */
#define BT_TICK_SOUND_COUNT 1u
/* ui/sounds/clock_tick_01.wav: 48000 Hz, 2 channels, 16-bit, 96160 data bytes
 * -> AudioStreamSample::get_length() = float(96160 / (2 * 2)) / 48000; the
 * literal below is that value's exact binary32 (0x3F00369D). */
#define BT_TICK_SOUND_DURATION 0.5008333325386047f
#define BT_TICK_TIMER_TICKS 60

BT_HD static void bt_wave_tick_sound(BT_DEVICE BtState* s) {
    (void)bt_rng_bounded(&s->rng, BT_TICK_SOUND_COUNT);
    bt_main_audio_enqueue_force(s, BT_TICK_SOUND_DURATION, BT_AUDIO_PITCH_RANGE_01);
}

/* One frame of that timer (WaveTimer._physics_process + the TickTimer's own
 * internal physics process, which run later in the frame than the spawner's
 * drain pass).  The frame the wave clock expires stops the timer instead of
 * firing it (WaveTimer.stop() runs in that same timeout frame, and no tick
 * sound is drawn on it). */
BT_HD static void bt_wave_tick_timer_step(BT_DEVICE BtState* s) {
    if (s->time_left <= 0.0f) return;
    if (s->tick_sound_left == 0) {
        if (s->time_left < 6.0f && s->time_left > 0.1f) s->tick_sound_left = BT_TICK_TIMER_TICKS;
        else return;
    }
    s->tick_sound_left--;
    if (s->tick_sound_left == 0) {
        bt_wave_tick_sound(s);
        s->tick_sound_left = BT_TICK_TIMER_TICKS;
    }
}

/* One tick. action: 0 hold/1..8 move during combat; 0..3 buy, 4 reroll in the
 * shop (8 skips); 0..3 chooses a queued end-of-wave upgrade. */
/* Item-area callbacks delivered by Physics2DServer::flush_queries.
 * The bridge records AFTER the query flush and BEFORE the next node walk.
 * bt_core_step advances that walk, then publishes the next flush before its
 * returned observation. This pass therefore runs at the snapshot boundary.
 * Geometry: updated player/items, monitorable flags from this walk, and the
 * lagged NPC Area poses in ehx/ehy and pet_hx/pet_hy (not integrated bodies).
 * A newly claimed item only homes on the NEXT walk. The pinned-engine moving
 * player/NPC oracles distinguish detection poses from callback-time Node poses.
 * Handler order here: player consumables, evil_mob gold, player gold, pet gold. */
BT_HD static int bt_item_callback_pass(BT_DEVICE BtState* s) {
    /* Non-combat core steps advance menu actions, not arena item physics.
     * The shop is a separate scene; upgrades are Main's UI after EndWaveTimer
     * (main.gd:1075-1125), not a separate Player-less scene. Do not turn retained
     * slot storage into fresh pickup callbacks during either menu phase.
     * A dead player's areas are disabled separately (player.gd:619-639), while
     * surviving mobs and pets can still receive their own area callbacks. */
    if (s->phase != 0) return 0;
    const int player_live = !bt_player_dead(s);
    if (s->end_wave_active) {
        /* The wave-end window's own flushed callbacks: the GoldBag's gold area and
         * the player's ItemPickupArea for the consumables main.gd:1005-1010 handed
         * to a live player.  Their flight is bt_loot_wave_end_step, later in the
         * frame. */
        bt_loot_wave_end_query(s, player_live);
        return 0;
    }
    /* After die() the player's two areas are inert (player.gd:619-639), so its own
     * claims and takes are skipped below -- but the evil_mobs' and the pets' own
     * areas are nodes of THEIR scenes and keep firing, and only their
     * player-steal clauses (which compare against the player's magnet area) stop
     * with it. */
    float attract = bt_scalar_attract_radius(s);

    /* 1. consumables: the player's ItemAttractArea claim (its health gate) and the
     * ItemPickupArea take (player.gd:1005-1013, 1015-1035; consumable.gd:9-11
     * pickup() + main.gd:667-698 on_consumable_picked_up). */
    for (int i = 0; player_live && i < (int)s->con_used; i++) {
        if (!s->conalive[i]) continue;
        /* Item.monitorable is FALSE until the idle phase's own step turns it on
         * (item.gd:26-45 reset() -> set_deferred("monitorable", false)), and an
         * Area2D only reports peers that are monitorable, so before that step
         * neither the player's magnet nor its pickup can see the item. */
        /* player.gd:1192-1201 attracts healing consumables only */
        if (s->con_arc[i][BT_LOOT_ARC_MON] != 0.0f && s->hp < s->p_max_hp &&
            s->conkind[i] < BT_CONS_MECA_FRUIT &&
            bt_loot_player_attract_overlap(s->px, s->py, attract, s->conx[i], s->cony[i], 0.0f))
            s->con_attr[i] = 1;
        if (s->con_arc[i][BT_LOOT_ARC_MON] != 0.0f &&
            (s->con_attr[i] == 0 || s->con_attr[i] == 1) &&
            bt_loot_player_pickup_overlap(s->px, s->py, s->conx[i], s->cony[i], 0.0f)) {
            /* player.gd:1208-1212 can_pick_up_consumable */
            if (bt_evo_can_pick_up(s, (int)s->conkind[i])) bt_loot_consumable_take(s, i);
            else if (s->con_attr[i] == 1) s->con_attr[i] = 0;
        }
    }

    /* 2. evil_mob gold areas (the claim and the eat). */
    bt_mob_gold_query(s, player_live);

    /* 3. the player's gold areas (player.gd:1026-1035): steal a mob's gold when
     * the player is closer AND inside its magnet area, claim an unowned/unclaimed
     * gold (`attracted_by == null`, or an instant_gold_attracting drop which homes
     * from any distance), then the ItemPickupArea bank.  Gold/XP are 1:1
     * (main.gd:844-854). */
    int gold_collected = 0;
    for (int m = 0; player_live && m < (int)s->mat_used; m++) {
        if (!s->matalive[m]) continue;
        if (s->mat_by[m] != 0 || s->mat_attr[m] == 2) continue;   /* a pet owns it */
        if (s->mat_mob[m] >= 0) {
            int om = (int)s->mat_mob[m];
            if (!s->ealive[om] || s->eneutral[om]) {
                /* item.gd:62-66: the attractor died -> released. */
                s->mat_mob[m] = -1;
                s->mat_attr[m] = 0;
                s->mat_arc[m][BT_LOOT_ARC_SPEED] = BT_LOOT_ITEM_ATTRACT_SPEED;
            } else if (bt_loot_player_attract_overlap(s->px, s->py, attract,
                                                      s->matx[m], s->maty[m], s->mat_rot[m])) {
                /* (this whole loop only runs for a live player: its area is the
                 * one that steals, player.gd:1026-1030) */
                float pdx = s->px - s->matx[m], pdy = s->py - s->maty[m];
                float pd2 = pdx * pdx + pdy * pdy;
                float mdx = s->ehx[om] - s->matx[m], mdy = s->ehy[om] - s->maty[m];
                if (pd2 < mdx * mdx + mdy * mdy) {
                    s->mat_mob[m] = -1;      /* the player steals it */
                    s->mat_attr[m] = 0;
                }
            }
        }
        if (s->mat_mob[m] >= 0) continue;   /* an evil_mob owns and moves it */
        /* The area claim carries the same monitorable gate as the consumable
         * one; the instant_gold_attracting drop does NOT -- main.gd:738-746 sets
         * `attracted_by` directly at spawn, so it homes from any distance without
         * waiting for the idle phase (that is what mat_home records). */
        if (s->mat_home[m] ||
            (s->mat_arc[m][BT_LOOT_ARC_MON] != 0.0f &&
             bt_loot_player_attract_overlap(s->px, s->py, attract,
                                            s->matx[m], s->maty[m], s->mat_rot[m])))
            s->mat_attr[m] = 1;
        if (s->mat_arc[m][BT_LOOT_ARC_MON] != 0.0f &&
            (s->mat_attr[m] == 0 || s->mat_attr[m] == 1) &&
            bt_loot_player_pickup_overlap(s->px, s->py, s->matx[m], s->maty[m], s->mat_rot[m])) {
            int val = bt_scalar_gold_pickup(s, (int)s->matval[m]);
            bt_drain_death_events(s);
            s->materials += (float)val;
            bt_progress_add_xp(s, (float)val);
            if (val > 0) gold_collected += val;
            s->matalive[m] = 0;
            s->matcount--;
            s->mat_attr[m] = 0;
            s->mat_by[m] = 0;
            s->mat_home[m] = 0;
        }
    }

    /* 4. pet gold areas (the Lootworm's own claim/eat plus the player's steal). */
    gold_collected += bt_pet_gold_query(s, player_live);
    return gold_collected;
}

BT_CORE_LINKAGE BT_HD void bt_core_step(BT_DEVICE BtState* s, int action, BT_DEVICE float* obs,
                        BT_THREAD float* reward, BT_THREAD float* terminal) {
    float r = 0.0f;
    /* Materials/Consumables containers precede the Player's node walk. Their
     * homing target is its entry pose, not the movement performed below.
     * Retail seed-2 gold motion at ticks 257-261 measures this directly. */
    const float item_player_x = s->px, item_player_y = s->py;
    /* Potential-based shaping, start-of-transition Phi (see brotato_reward.h).
     * bt_reward_phi writes the per-group decomposition into rw_p0; the matching
     * F = gamma*Phi(s') - Phi(s) is added at each exit below. With no configured
     * weights bt_reward_shaping returns exactly 0.0f. */
    float rw_p0[BT_RW_NTERMS];
    if (!s->defer_step_shaping) (void)bt_reward_phi(s, rw_p0);
    float base_pos0 = 0.0f, base_death0 = 0.0f;
    BT_SERIAL({
        if (!s->defer_step_shaping && s->rew.dmg_norm && s->rew.dmg < 0.0f) {
            base_pos0 = s->ep_rew_kill + s->ep_rew_gold + s->ep_rew_wave;
            base_death0 = s->ep_rew_death;
        }
    });
    /* Frame boundary: the deferred MessageQueue flush of the RunData
     * _physics_process emit and the StatsManager _physics_process refresh of the
     * previous frame (bt_player_stat_sync_step).  Runs before the shop/level-up
     * early return so the pipeline advances in every phase, exactly like the
     * RunData autoload's _physics_process. */
    BT_SERIAL( bt_player_stat_sync_step(s); );
    BT_SERIAL( if (s->hp < 0.0f) s->hp = 0.0f; );

    /* Deferred melee hitbox scans, with the previous frame's pose and against
     * the enemy bodies as they still stand here -- the engine's Area2D reports
     * the pair one frame after the state that formed it (wpn_melee_scan_* in
     * brotato_state.h records the measurement).  Runs before the enemy pass and
     * before bt_spawn_poll, like the physics step that owns the report. */
    bt_melee_scan_deferred(s);

    /* Measured history of this site, so the ordering is not re-litigated:
     *   - the itemsfx phase was tried here too ([melee drain, hurt, itemsfx] at
     *     the boundary): melee passes 192/0 but test_brotato_core gains a failure
     *     in [72] "wave events preserve first-time versus repeat queue order",
     *     so the explosion phase cannot move -- its position after the deferred
     *     shots is pinned by the wave-event queue order;
     *   - the contact SCAN stays at core.h:7603 (it must read the post-enemy-pass
     *     node positions, the pair resolution) and the deferred shots stay late
     *     (their slot-ordered FIFO);
     *   - the hurt delivery here moves the spawns' utils-RNG draws with it
     *     (bt_explode -> bt_item_expl_char_explode rolls the chance and two
     *     bounded offsets), so any test that pins a synthetic RNG outcome across
     *     this move is testing the stream, not the timing.
     * NOT LANDED, and now REFUTED BY THE ACCEPTANCE SWEEP (measured 2026-11-09):
     * hoisting only the hurt delivery to this boundary fixes the Knight capture's
     * row-492 spawn speed roll (42.7237 -> the engine's 42) and its twelfth hit
     * event, passes test_brotato_contact_timing (24/24, once its decaying-slow
     * expectation accounts for the single decay step -- see its comment) and keeps
     * the melee suite at 192/0 -- but it REGRESSES EVERY capture in the sweep:
     * 610->597, 854->286 (twice), 1119->1039 (three times), 280->279, with only
     * script_shops unchanged at 1415.  Moving just this one queue member is a
     * stream SHIFT, not the engine's order: it makes the Knight draws land right
     * while displacing the enemy-block draws that gate every other capture.  The
     * engine's queue has more members than this one, and the sweep -- not a single
     * oracle -- is what decides.  Re-attempt only with the complete queue, and
     * gate it on the whole sweep being >= the baseline table. */

    /* A GO pressed on a previous shop frame.  base_shop.gd:339-349 ends the
     * handler chain in get_tree().change_scene(MenuData.game_scene), and
     * SceneTree::change_scene_to (scene/main/scene_tree.cpp:1550-1558) defers it
     * with call_deferred("_change_scene", ...): the new Main is instanced right
     * away but only ENTERS THE TREE in SceneTree::iteration's MessageQueue flush
     * (scene/main/scene_tree.cpp:605-607), i.e. after that frame's
     * `physics_process` walk.  So the GO frame's physics belongs to the scene
     * being torn down -- the Shop, which has no player and no arena -- and every
     * node of the freshly built Main (the Player, its Weapon nodes, the spawner,
     * the enemy pool) runs its first `_physics_process` in the NEXT frame.  This
     * tick is that GO frame: it reproduces the scene swap and NO arena frame,
     * exactly like bt_core_reset for a run's first wave.
     *
     * The swap does carry the new scene's idle (`_process`) phase into this
     * frame's row, because that phase runs after the flush: Godot's Timer
     * defaults to TIMER_PROCESS_IDLE, so the freshly started WaveTimer has
     * already ticked once when the next frame observes it (measured on
     * v5_demon_s1 wave 2: row 309 reads wave_time_left = duration - 1/60 with a
     * weapon cooldown of 1.0 -- the untouched wave-begin draw -- and row 310 is
     * the first row showing one decrement, 12/13).  Consuming exactly one clock
     * frame here keeps obs[66] on the game's timer and leaves tick_in_wave at 0
     * for the wave's first arena frame, i.e. the same (time_left, tick_in_wave)
     * relation bt_core_reset produces for wave 1. */
    if (s->shop_go_pending && !s->done) {
        BT_SERIAL( bt_progress_shop_go(s); );
        /* WARP-UNIFORM: like the shop/level-up exit below, the guard reads
         * s->shop_go_pending/s->done, which are identical on every lane, so the
         * whole tick leaves through the same branch. */
        BT_SERIAL({
            s->time_left -= (bt_clock_t)BT_DT;
            if (s->time_left < (bt_clock_t)0.0f) s->time_left = (bt_clock_t)0.0f;
            float step_r = bt_reward_shaping(s, rw_p0, 0);
            float drip = bt_reward_drip_wave(s);
            if (drip != 0.0f) step_r += drip;
            *reward = step_r;
            s->episode_return += step_r;
            /* Same fail-closed latch as the shop and combat paths: the frame
             * that builds a new arena must not hide a capacity loss. */
            bt_capacity_latch_scan(s);
        });
        *terminal = 0.0f;
        BT_SERIAL( bt_core_observe(s, obs); );
        return;
    }
    if ((s->phase == 1 || s->phase == 2) && !s->done) {
        /* WARP-UNIFORM: the guard reads s->phase/s->done, identical on every
         * lane, so every lane leaves the tick the same way. The purchase and the
         * shaping ledger draw RNG and mutate shared state (s->episode_return,
         * s->log), so lane 0 owns them; the capacity latch and the observation
         * then run at the phase boundary before the uniform return. */
        BT_SERIAL({
            int was_upgrade = (s->phase == 2);
            float base_r = was_upgrade ? bt_progress_choose_upgrade(s, action)
                                       : bt_progress_shop_action(s, action);
            if (was_upgrade) s->ep_rew_upgrade += base_r;
            else s->ep_rew_buy += base_r;
            float step_r = base_r + bt_reward_shaping(s, rw_p0, 0);
            float drip = bt_reward_drip_wave(s);
            if (drip != 0.0f) step_r += drip;
            *reward = step_r;
            s->episode_return += step_r;
            /* Same fail-closed latch as the combat path below: a shop/level-up frame
             * must not be the one that hides a capacity loss. */
            bt_capacity_latch_scan(s);
        });
        *terminal = 0.0f;
        BT_SERIAL( bt_core_observe(s, obs); );
        return;
    }
    if (action < 0) action = 0;
    if (action > BT_ACTIONS - 1) action = BT_ACTIONS - 1;
    /* --- Timer rank (SceneTree::iteration's "physics_process_internal" pass):
     * the burning tick, BEFORE this frame's group pass and BEFORE the deferred
     * area hits.  See the BT_TIMER_PHASE definition. --- */
    BT_SERIAL({
        if (s->enemy_slow_frames > 0 && --s->enemy_slow_frames == 0) s->enemy_time_factor = 1.0f;
    });
    BT_COOP( BT_TIMER_PHASE(s, &r); );
    BT_SERIAL({
        /* Timer stores binary64 but exposes float time_left. WaveManager only
         * evaluates groups when that getter's integer part changes. */
        if (!s->end_wave_active) {
            float remaining;
#if BT_RNG_HAS_F64
            remaining = (float)((double)s->wave_duration -
                        (double)(s->tick_in_wave + 1) * (double)BT_DT);
#else
            BtRngF64 passed = bt_rf64_mul_ff((float)(s->tick_in_wave + 1), BT_DT);
            passed.sign ^= 1u;
            remaining = bt_rf64_to_float(bt_rf64_add(bt_rf64_from_float(s->wave_duration), passed));
#endif
            if ((int)remaining != s->group_last_second) {
                s->group_last_second = (int)remaining;
                bt_fire_groups(s, s->wave_duration - remaining);
            }
        }
    });

    /* Main::iteration: query flush -> node callbacks -> MessageQueue flush ->
     * physics step (main.cpp:2389-2408). The spawner drains during the node
     * walk; deferred projectile hits, births and pool returns run later, in
     * that order, before weapon deferred shoots and the ensuing physics step. */
    BT_SERIAL({
    /* entity_spawner.gd:117-119 _physics_process early-returns on _cleaning_up,
     * which clean_up_room (:580-581) sets for the whole wave-end window
     * (end_wave_active here).  The spawner's drain pass and its EntityBirth
     * children (freed by the same clean-up) therefore consume NOTHING from the
     * wave clock's expiry until the next wave's fresh scene: without this gate
     * the four owner-queue shuffles below still drew 3 global words every
     * BT_SPAWN_DELAY frames (measured: 119 extra draws by the shop transition
     * at tick 299 of v4_demon_s1, which moved the whole shop roll ~120 draws
     * down the stream and picked different offers).  cur_spawn_delay is
     * deliberately left un-advanced too, matching the early return. */
    if (!s->end_wave_active) {
    s->cur_spawn_delay += 1;
    if (s->cur_spawn_delay >= BT_SPAWN_DELAY) {
        bt_spawn_poll(s);
        s->cur_spawn_delay = 0;
    }
    }
    /* SceneTree's process-group snapshot excludes births attached this walk. */
    bt_birth_advance(s);
    if (s->charm_count[0]) bt_charm_contact_step(s, &r);
    for (int i = bt_enemy_next(s, 0, 1); i < (int)s->e_used; i = bt_enemy_next(s, i + 1, 1)) {
        if (!s->ealive[i]) continue;
        /* The enemy contact-Hitbox AREA (a child of a MODE_CHARACTER body) is
         * still at the position this step's integration started from -- the
         * Node transform the server has not pushed back yet (BtState.ehx). */
        s->ehx[i] = s->ex[i]; s->ehy[i] = s->ey[i];
        if (!s->eneutral[i]) {
            BtVec2 target = bt_v2zero();
            int has_target = bt_enemy_force_target(s, i, &target);
            BT_CONST_PTR(BtMovSpec) root = &BT_MOV_ROOT[s->ekind[i]];
            if (root->beh == BT_INITBEH_MOV_BORDER_OPPOSITE && bt_v2lensq(s->phys.bodies[i].vel) > 0.0f) {
                /* unit.gd:228 横穿地图时每次积分都会重新抽取目标。 */
                target = bt_mov_opposite_target(s, root, s->ex[i], s->ey[i]);
                has_target = 1;
            }
            int locked = s->ebeh[i] == BT_BEH_CHARGE &&
                         (s->ewind[i] == 1 || s->echarge[i] > 0.0f);
            /* unit.gd:164-212: commit the previous command and clamp/snap its
             * body before the node walk computes this frame's new command. */
            BtIntegrateResult integrated = bt_integrate_forces(
                s->phys.bodies[i].pos, s->phys.bodies[i].vel, BT_DT,
                0.0f, 0.0f, bt_generation_map_width(s), bt_generation_map_height(s), BT_KIND_BORDER_CLAMP[s->ekind[i]],
                has_target, target, 1, locked);
            s->phys.bodies[i].pos = integrated.origin;
            s->phys.bodies[i].vel = integrated.velocity;
        }
    }
    });
    // player.gd:384,805–807，帧内基础移速固定，油污减速在移动后可能改变。
    float live_speed = 0.0f;
    BT_SERIAL({
        /* player.gd:807-822 _clean_up() (run from main.gd clean_up_room's
         * player.on_room_cleanup(), i.e. the expiry frame, for the frame AFTER
         * it): cleaning_up = true, _can_move = false, _current_movement = ZERO and
         * set_physics_process(false).  unit.gd:137 then yields a zero
         * _current_movement, so the player does not move at all until the next
         * wave builds a fresh Main/Player.  The expiry frame itself still
         * integrates this frame's action (the timer callback runs after the
         * physics step), which is why this tests end_wave_active -- it is set by
         * bt_progress_end_wave at the END of that frame.  The moving/not-moving
         * latch is frozen too: the source pauses _moving_timer/_not_moving_timer. */
        if (!s->end_wave_active)
            bt_temporal_set_moving(s, BT_MOVE_X[action] != 0.0f || BT_MOVE_Y[action] != 0.0f);
        /* player.gd:352 max_stats.speed / unit.gd:615 get_movement speed: the
         * player moves at the DEFERRED LiveStats speed (p_speed_pct), which
         * lags a stat_speed change by the stat-sync pipeline. */
        bt_player_update_petrol(s);
        live_speed = bt_player_live_speed(s->p_speed_pct);
        float spd = live_speed / (1.0f + s->petrol_malus);
        BtVec2 vel = s->end_wave_active ? bt_v2(0.0f, 0.0f)
                                        : bt_v2mul(bt_v2(BT_MOVE_X[action], BT_MOVE_Y[action]), spd);
        /* get_move_input_without_bonus_speed (unit.gd:262-269): the player has no
         * bonus_speed source in v1.2, so it equals vel; player.gd:237's
         * petrol_malus divisor must stay out of it once puddles exist. */
        s->p_cmd_vx = vel.x;
        s->p_cmd_vy = vel.y;
        BtPhysicsBody player = bt_phys_body_circle(bt_v2(s->px, s->py), bt_v2(0.0f, BT_PLAYER_BODY_Y),
                                     BT_PLAYER_BODY_R, 1.0f, BT_LAYER_PLAYER, BT_MASK_PLAYER,
                                     BT_PHYS_MODE_KINEMATIC);
        BtPhysMotionResult res;
        BtVec2 motion = bt_v2mul(vel, BT_DT);
        /* unit.gd:148-154 applies `global_position += result.motion` after EACH
         * test_motion call, colliding or not.  The engine's result.motion is
         * `p_motion` PLUS the shift the STEP-1 free-body recovery made to
         * body_transform (space_2d_sw.cpp:1207-1209), not the raw p_motion: a body
         * resting inside the 0.08 test-motion margin of a wall is recovered away
         * from it every frame, and that recovery term rides result.motion even on
         * the frames whose cast completes untouched.  Adding raw `motion` in the
         * not-colliding branch dropped it: measured on demon1b_full tick 199
         * (player leaving the top wall) the game moved y +5.311707 and the sim
         * +5.303303, and that 0.008404 px rode the rest of the episode.  Both
         * calls therefore take res.motion unconditionally. */
        int player_collided = bt_phys_test_body_motion(&s->phys, &player, motion, 0.08f, &res);
        player.pos = bt_v2add(player.pos, res.motion);
        BtVec2 displacement = res.motion;
        /* unit.gd:151 branches on `is_colliding`, which is the SCRIPT-LEVEL
         * test_motion wrapper and NOT the server's own collided flag (see
         * bt_phys_test_motion_colliding).  The two disagree whenever the STEP-1
         * recovery put the body back inside the 0.08 margin while the STEP-2 cast
         * swept the WHOLE p_motion untouched: the engine still reports the resting
         * contact (collided true, so the recovery is in res.motion) but leaves
         * collision_safe_fraction at exactly 1.0, and unit.gd:151 must then SKIP
         * the slide call.  Measured on the pinned engine (Godot 3.7-dev1, circle
         * r24 at offset (0,-12), margin 0.08) with the player pinned against the
         * top arena wall by an up-push: moving right gives collided=true,
         * collision_safe_fraction=1.0 and motion=(7.5, 0.008404) from exactly ONE
         * test_motion call -- 7.5 px of x.  Driving the slide off res.collided
         * instead ran the second call and advanced x 15 px, which is the tick-163
         * divergence of the current capture (game x 1031.5, sim x 1039). */
        if (bt_phys_test_motion_colliding(&res, player_collided)) {
            BtVec2 slide = bt_v2sub(vel, bt_v2mul(res.collision_normal, bt_v2dot(vel, res.collision_normal)));
            bt_phys_test_body_motion(&s->phys, &player, bt_v2mul(slide, BT_DT), 0.08f, &res);
            player.pos = bt_v2add(player.pos, res.motion);
            displacement = bt_v2add(displacement, res.motion);
        }
        s->px = player.pos.x; s->py = player.pos.y;
        if (!s->end_wave_active && (s->gold_step_interval || s->step_weapon_count))
            bt_movement_step_effects(s, displacement, spd);
    });

    BT_SERIAL({
        if (!s->end_wave_active && s->not_moving_bonuses_applied) {
            s->gold_stat_timer -= 1.0f;
            if (s->gold_stat_timer <= 0.0f) {
                s->gold_stat_timer = 60.0f;
                bt_temporal_gold_stat_tick(s);
            }
        }
    });

    /* player.gd:491-492, 714-715: the regeneration timer starts on damage
     * and stops at full health; it does not run throughout full-health combat.
     * player.gd:588-591 set_hp_regen_timer_value: the `torture` effect
     * (items/all/torture) pins the interval to 1 s and player.gd:704-708 then
     * heals `torture_effect` per loop instead of `_hp_regen_val*(1+bonus)`, with
     * from_torture=true so heal()'s gate lets it through while every OTHER heal
     * is absorbed (bt_scalar_heal). */
    BT_SERIAL({
    float torture = s->scalar_effect[BT_ISTR_TORTURE];
    float regen_period = torture > 0.0f ? 1.0f : bt_regen_period(s->regen);
    /* player.gd:584/714 check_hp_regen + the regen loop compare
     * current_stats.health against max_stats.health: both are the deferred
     * LiveStats snapshot, so the gate uses p_max_hp. */
    /* player.gd:807-822 _clean_up() pauses _health_regen_timer, so the wave-end
     * window neither counts the regen period down nor heals (the node's
     * _physics_process is off); the countdown resumes in the next wave. */
    if (s->end_wave_active) { /* timer paused */ }
    else if (s->hp >= s->p_max_hp) s->regen_timer = regen_period;
    else s->regen_timer -= BT_DT;
    if (!s->end_wave_active && s->hp < s->p_max_hp && s->regen_timer <= 0.0f) {
        s->regen_timer = regen_period;
        if (torture > 0.0f) {
            (void)bt_scalar_heal_raw(s, torture);
        } else {
        float mult = 0.0f;   /* #5 hp_regen_bonus: sum while below the HP threshold */
        for (int a = 0; a < s->n_bk_active; a++) {
            int r = (int)s->bk_active[a];
            BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[r];
            if (!bt_eff_is(E, BT_ISTR_HP_REGEN_BONUS)) continue;
            for (int c = 0, nown = bt_row_owned(s, r); c < nown; c++) {
                int v, v2;
                if (!bt_row_get(s, r, E, c, &v, &v2)) break;
                if (s->hp < s->p_max_hp * ((float)v2 * 0.01f)) mult += (float)v;
            }
        }
        /* DocMoth BoostZone (bt_step_pet_motion): while a DocMoth's zone covers
         * the player its own hp_regen_bonus effect is in force
         * (doc_moth_effect_1: value 1, value2 100, SUM_VALUE_1 -> +1 while below
         * 100% HP, exactly the consumer rule player.gd:695-702 applies). */
        if (s->zone_hp_regen_bonus > 0.0f &&
            s->hp < s->p_max_hp * ((float)s->zone_hp_regen_threshold * 0.01f))
            mult += s->zone_hp_regen_bonus;
        (void)bt_scalar_heal(s, 1.0f * (1.0f + mult));
        }
    }
    /* s->iframe is a RUNNING-state count, not seconds: see bt_iframe_frames.
     * player.gd:807-822 _clean_up() stops and pauses _invincibility_timer, so the
     * wave-end window freezes the count (obs[6] keeps reading 1) instead of
     * counting it down. */
    if (!s->end_wave_active && s->iframe > 0.0f) s->iframe -= 1.0f;
    /* linked_stats.gd: dynamic sources refresh on the half-second flag */
    s->link_refresh_timer -= BT_DT;
    if (s->link_refresh_timer <= 0.0f) {
        s->link_refresh_timer = 0.5f;
        bt_recompute_links(s);
    }
    if (s->hp < s->p_max_hp * 0.85f) r += s->rew.regen;
    });

    /* player.gd:805-807 the puddle pairs, the acid DOT and the petrol malus */
    float updated_speed = 0.0f;
    BT_SERIAL({
        bt_puddle_step(s, &r);
        updated_speed = live_speed / (1.0f + s->petrol_malus);
    });
    BT_SERIAL({ bt_item_fire_puddle_step(s); });

    /* Player-node interval effects run after the player's movement callback. */
    BT_SERIAL({
    (void)bt_scalar_hot_tick(s);
    (void)bt_scalar_lose_hp_tick(s);
    (void)bt_scalar_alien_eyes_tick(s);

    });


    /* --- enemy update: cached velocity (PhysicsMath) -> body.vel --- */
    BT_SERIAL({
    for (int i = bt_enemy_next(s, 0, 1); i < (int)s->e_used; i = bt_enemy_next(s, i + 1, 1)) {
        if (!s->ealive[i]) continue;
        /* Newborn hold (entity_spawner.gd:319-331 spawn_entity from the deferred
         * birth boundary): Godot does not visit the freshly added node in this
         * frame's _physics_process walk, so the source runs no Unit update for
         * it yet -- no movement input and no attack-timer tick.  Its body has
         * already been integrated by this frame's bt_phys_step, so it keeps
         * that post-step position, and the command for the NEXT step is the
         * velocity the Unit still carries from before the spawn:
         * Unit._integrate_forces_velocity is a node member (unit.gd:149-155,
         * read back by _integrate_forces at the call_queries boundary), so a
         * REUSED node carries its previous life's last value -- the frozen
         * pool_lastvx/pool_lastvy seeded by bt_spawn_kind_at -- while a FRESH
         * node starts at zero (a new Body2DSW has no velocity and its script
         * member defaults to zero).  That is why the source's first live row
         * shows the birth position for both cases but the row after it moves
         * only a reused node's leftover (measured: seed-3 pooled baby_alien
         * newborn moves 0.0449 px on the frame after it appears, 0.81x the last
         * observed step of its previous life's death drift, in that drift's
         * direction; the fresh newborn stays put). */
        if (s->e_hold_tick[i] == s->ticks) {
            s->phys.bodies[i].vel = bt_v2(s->edvx[i], s->edvy[i]);
            s->e_cmdvx[i] = s->edvx[i]; s->e_cmdvy[i] = s->edvy[i];
            s->phys.bodies[i].active = 1;
            continue;
        }
        if (s->eneutral[i]) {
            s->phys.bodies[i].vel = bt_v2zero();
            s->e_cmdvx[i] = 0.0f; s->e_cmdvy[i] = 0.0f;
            continue; /* Neutral has no enemy attack/state/boost behavior. */
        }
        int kind = s->ekind[i];
        float dx = s->px - s->ex[i], dy = s->py - s->ey[i];
        float d2 = dx * dx + dy * dy;
        int beh = (int)s->ebeh[i];
        int can_move = 1;
        int self_die = 0;   /* spawning behaviour whose root dies on the emit */

        /* The attack clock `eatk` counts FRAMES of the behaviour's own clock,
         * not seconds.  charging_attack_behavior.gd:63-67 (and enemy.gd:95 for
         * `_current_attack_cd`) do `_current_cd = max(_current_cd - 60 * delta, 0)`
         * with the counter in frames from get_cd(), and every attack behaviour's
         * animation clock is `shoot_at_f`/`anim_len_f` frames, so ONE decrement
         * per physics frame is the exact model.  A float32 SECONDS accumulator
         * (eatk = frames/60, decremented by BT_DT) is one frame late whenever the
         * exact remaining lands on 0: the accumulated rounding residue stays
         * POSITIVE (measured on the deep-start capture: the wave-20 predator's
         * 120-frame cooldown left +1.233e-6 s after its 120th decrement, so the
         * charge telegraph -- and with it start_shoot's `_can_move = false` --
         * began one frame after the source's, and the capture's first divergence
         * at tick 185 obs[35] was that extra step).  The Godot-Timer clocks in
         * this file (bt_timer_frames, ebtimer) count frames for the same reason. */
        float time_factor = bt_enemy_time_factor(s, i);
        s->eatk[i] -= time_factor;
        /* boss.gd:92-101 / boss.tscn:32-34: CheckStateTimer (autostart, default
         * 1.0 s) increments elapsed_time by 1 -> the state clock is 1 Hz.  A
         * scene's own wait_time sets the period; carnotaurus.gd:10-13 replaces
         * the handler with the request flag. */
        if (BT_KIND_BRACHIO[kind] >= 0) bt_brachio_tween_step(s, i);
        int check_state = 0;
        if (BT_NKIND_STATES[kind] > 0) {
            float period = BT_KIND_STATE_TIMER[kind].wait;
            s->estate_timer[i] += BT_DT;
            if (s->estate_timer[i] >= period) {
                s->estate_timer[i] -= period;
                if (BT_KIND_STATE_TIMER[kind].mode == BT_STATE_TIMER_LANDING) {
                    s->e_state_req[i] = 1;
                } else if (BT_KIND_STATE_TIMER[kind].mode == BT_STATE_TIMER_BRACHIO) {
                    bt_brachio_state_changed(s, i);
                } else {
                    s->eelapsed[i] += 1.0f;
                    check_state = 1;
                }
            }
        }

        /* boss/elite state escalation: hp threshold OR elapsed (boss.gd) */
        {
            int ns = (int)BT_NKIND_STATES[kind];
            if (ns > 0 && check_state) {
                int idx = s->estate[i] == BT_INIT_ROOT_STATE ? -1 : (int)s->estate[i];
                double emax = s->emax[i] > 0.0f ? s->emax[i] : 1.0f;
                for (int st = idx + 1; st < ns; st++) {
                    BT_CONST_PTR(BtAtkState) ss = &BT_ATTACK_STATES[kind][st];
                    if (s->ehp[i] <= emax * ss->hp_start || s->eelapsed[i] >= ss->timer_start)
                        bt_enemy_enter_state(s, i, kind, st);
                }
            }
        }

        /* the root scripts' _physics_process, after the Timers (carnotaurus.gd,
         * tyranosaurus.gd) */
        bt_enemy_landing_state_switch(s, i, kind);
        bt_enemy_trex_script(s, i, kind);
        bt_brachio_script(s, i, kind);
        if (bt_foot_script(s, i, kind)) continue;

        /* unit.gd:214-215 get_movement(): the active MovementBehavior's vector
         * for the movement node selected AFTER this frame's state escalation
         * (a Timer's internal physics notification precedes node callbacks, so
         * the source switches _current_movement_behavior before it integrates).
         * The attack branches keep dx/dy (player - self) for their own target
         * math and receive this vector exactly as the source's
         * shoot_in_unit_direction case reads _parent.get_movement(). */
        bt_enemy_lockshot(s, i);
        /* jump_attack_behavior.gd:64-80 先更新跳跃和落地锁，再由 Unit 取移动方向。 */
        BtVec2 movement = beh == BT_BEH_JUMP ? bt_v2zero() : bt_enemy_move(s, i);
        float bonus = s->ebonus[i];   /* detect_target_movement_behavior.gd:37 当帧加速 */
        if (bt_mov_despawn_requested(s, i)) {
            /* entity.gd:83-100 despawn(): cleaning_up die-args, no loot or credit */
            bt_mark_enemy_dead(s, i, 0, 1);
            continue;
        }

        BT_CONST_PTR(BtAttack) root_atk = bt_enemy_root_attack(s, i, kind);
        BT_CONST_PTR(BtAttack) atk = root_atk;
        BT_CONST_PTR(BtAtkState) sst = 0;
        int ns = (int)BT_NKIND_STATES[kind];
        if (ns > 0 && (int)s->estate[i] < ns) sst = &BT_ATTACK_STATES[kind][s->estate[i]];
        if (sst) {
            atk = bt_enemy_state_attack(s, i, kind, (int)s->estate[i]);
            beh = (int)atk->beh;
            s->ebeh[i] = (unsigned char)beh;
        } else if (atk != &BT_ATTACKS[kind]) {
            beh = (int)atk->beh;
            s->ebeh[i] = (unsigned char)beh;
        }
        if (BT_KIND_TREX[kind] >= 0 && s->e_cur_beh[i] != BT_TREX_STATE) {
            int cb = (int)s->e_cur_beh[i];
            atk = cb == BT_TREX_ROOT ? root_atk
                : &BT_TREX_ROWS[BT_KIND_TREX[kind]][cb == BT_TREX_CHANGE ? 0 : 2];
            beh = (int)atk->beh;
            s->ebeh[i] = (unsigned char)beh;
        }
        if (BT_KIND_BRACHIO[kind] >= 0 && s->e_cur_beh[i] == BT_BRACHIO_LASER) {
            atk = bt_brachio_laser_row(s, i, kind);
            beh = (int)atk->beh;
            s->ebeh[i] = (unsigned char)beh;
        }
        BtAttack angler_attack;
        if (bt_anglerfish_enabled(kind)) {
            angler_attack = *atk;
            bt_anglerfish_apply_attack(s, i, kind, &angler_attack);
            atk = &angler_attack;
        }

        if (beh == BT_BEH_SHOOT) {
            /* shooting_attack_behavior.gd:70-81: the cooldown expiring (and the
             * range test) starts the scene's `shoot` animation; enemy.gd:325-330
             * arms the next cooldown with get_cd() when it finishes.  The
             * animation's "." method track calls shoot() at shoot_at_f frames and
             * the AnimationPlayer fires animation_finished at anim_len_f, so a
             * `shoot` key that sits before the animation end (the default
             * shoot.tres: 0.8 of 1.0 s) both delays the volley and leaves a tail
             * of animation still playing.  ewind: 1 = animation running (the
             * volley has not fired yet), 2 = the tail after the volley; only one
             * behaviour is active for a slot at a time.
             *
             * A tail of zero frames (the charge-prep animation the slashers and
             * the Butcher use: shoot == length) arms the cooldown in the same
             * frame the method fires, exactly as the AnimationPlayer emits both
             * in that frame. */
            /* :91-101: move_locked holds the unit while the shoot animation
             * plays and until _recovery_cooldown has run out; the recovery also
             * blocks the next shot (:103). */
            if (s->ewind[i] != 0 && atk->move_locked) { s->e_move_locked[i] = 1; s->e_cant_move[i] = 1; }
            if (s->erecover[i] > 0) {
                s->erecover[i]--;
                if (s->erecover[i] == 0 && atk->move_locked) { s->e_move_locked[i] = 0; s->e_cant_move[i] = 0; }
            }
            if (s->ewind[i] != 0) {
                if (s->eatk[i] <= 0.0f) {
                    int fired = s->ewind[i] == 1;
                    int tail = (int)atk->anim_len_f - (int)atk->shoot_at_f;
                    if (fired && tail > 0) {
                        bt_fire_shot_phase(s, i, *atk, movement.x, movement.y, 1);
                        s->ewind[i] = 2;
                        s->eatk[i] = (float)tail - 0.5f;   /* frames */
                    } else {
                        BtAttack A = *atk;
                        float cd_f;
                        if (A.long_cd_every != 0 && (int)s->eshots[i] >= (int)A.long_cd_every) {
                            s->eshots[i] = 0;
                            BT_CONST_PTR(BtSpeedEvents) V = &BT_KIND_SPEED_EVENTS[s->ekind[i]];
                            if (V->long_pct != BT_STATE_SPEED_KEEP) {
                                s->espd[i] = bt_enemy_slot_speed(s, i, (float)bt_kunit(s, i)->speed + s->espeed_rand[i], (float)V->long_pct);
                                s->e_speed_event_long[i] = 1;
                            }
                            cd_f = (float)A.long_cooldown;
                        } else {
                            float cd_r = (float)A.max_cd_rand;
                            cd_f = bt_rand_range(s, bt_maxf(1.0f, (float)A.cooldown_f - cd_r),
                                                    (float)A.cooldown_f + cd_r);
                        }
                        s->eatk[i] = cd_f;   /* frames */
                        s->ewind[i] = 0;
                        if (s->e_finish_shot[i] && BT_KIND_FINISH_SHOT[s->ekind[i]] >= 0)
                            bt_fire_shot_phase(s, i, BT_FINISH_SHOTS[BT_KIND_FINISH_SHOT[s->ekind[i]]], movement.x, movement.y, 1);
                        s->erecover[i] = A.recovery_cd;   /* animation_finished (:282-289) */
                        if (A.move_locked && A.recovery_cd == 0) { s->e_move_locked[i] = 0; s->e_cant_move[i] = 0; }
                        /* enemy.gd:461-466 末帧先调用 animation_finished，再执行延迟的 shoot。 */
                        if (fired) bt_fire_shot_phase(s, i, A, movement.x, movement.y, 1);
                    }
                }
            } else if (s->eatk[i] <= 0.0f && s->erecover[i] == 0 &&
                       bt_range_between(d2, (int)atk->min_range, (int)atk->max_range)) {
                s->ewind[i] = 1;
                s->eatk[i] = (float)atk->shoot_at_f - 0.5f;   /* frames (the -0.5 half-frame key window) */
            }
        } else if (beh == BT_BEH_CHARGE) {
            float cdur = atk->charge_duration;
            float cspd = atk->charge_speed;
            /* charging_attack_behavior.gd:73–76,150–154：冲刺倒计时本身也是移动锁。 */
            s->e_chg_frames[i]++;
            if ((s->echarge[i] > 0.0f || s->e_move_locked[i]) &&
                s->e_chg_frames[i] % BT_PUDDLE_CHARGE_PERIOD == 0)
                bt_puddle_enemy_spawn(s, i, 0);
            /* the recovery Timer runs beside the cooldown clock: only movement
             * is held, a new wind-up may still start */
            if (s->erecover[i] > 0) { s->erecover[i]--; can_move = 0; }
            /* charging_attack_deflect_bullet_behavior.gd:10-13, after the base
             * physics_process (the cooldown decrement above) */
            if (atk->deflect_stop > 0.0f && s->eatk[i] <= atk->deflect_stop) s->e_deflect[i] = 0;
            if (s->echarge[i] > 0.0f) {
                /* charging: timed directional dash, direction sampled once */
                s->echarge[i] -= 1.0f;   /* frames: the unlock Timer's own countdown */
                if (s->echarge[i] <= 0.0f) s->e_move_locked[i] = 0;   /* charging:166-167 */
                movement = bt_v2(s->echarge_dx[i], s->echarge_dy[i]);
                bonus = cspd;
                if (s->echarge[i] <= 0.0f) {
                    float m = s->emass[i];
                    s->phys.bodies[i].mass = m; s->phys.bodies[i].inv_mass = 1.0f / m;
                    /* on_unlock_move_timer_timeout (charging:124-125) zeroes
                     * bonus_speed, wiping any detect_target bonus too, and
                     * starts the recovery Timer. */
                    s->ebonus[i] = 0.0f;
                    s->erecover[i] = (unsigned short)bt_timer_frames(atk->recovery_duration);
                    bt_anglerfish_finished_charging(s, i, kind);
                }
            } else if (s->ewind[i] == 1) {
                /* telegraph prep: movement input suppressed, mass x5, knockback stays */
                can_move = 0;
                if (s->eatk[i] <= 0.0f) {
                    /* the animation's `shoot` method: lock the direction (for
                     * Timing.SHOOT), unlock the dash and arm the cooldown.
                     * charging_attack_behavior.gd:110-121:
                     *   _current_cd = get_cd() + charge_duration * 60
                     * (the EXPORT charge_duration, not the scaled dash time). */
                    s->ewind[i] = 0;
                    if (atk->charge_timing != 0)   /* Timing.SHOOT */
                        bt_charge_target_dir(s, i, *atk, dx, dy,
                                             &s->echarge_dx[i], &s->echarge_dy[i]);
                    /* shoot(): _shots_taken += 1, then get_cd() returns
                     * long_cooldown (resetting the count) every x shots. */
                    s->eshots[i]++;
                    float ccd_f;
                    if (atk->long_cd_every != 0 && (int)s->eshots[i] >= (int)atk->long_cd_every) {
                        s->eshots[i] = 0;
                        bt_anglerfish_entered_long_cooldown(s, i, kind);
                        ccd_f = (float)atk->long_cooldown;
                    } else {
                        float ccd_r = (float)atk->max_cd_rand;
                        ccd_f = bt_rand_range(s, bt_maxf(1.0f, (float)atk->cooldown_f - ccd_r),
                                              (float)atk->cooldown_f + ccd_r);
                    }
                    s->eatk[i] = ccd_f + cdur * 60.0f;   /* frames */
                    s->e_cant_move[i] = 0;   /* shoot(): _can_move = true (:150) */
                    if (atk->deflect_stop > 0.0f) s->e_deflect[i] = 1;   /* deflect shoot() :15-18 */
                    /* _unlock_move_timer.wait_time = charge_duration
                     * (charging_attack_behavior.gd:43-46), raised by
                     * length/250/60 under scale_charge_duration_with_range
                     * (:96-98).  Its fire frame is the Timer's own countdown, so
                     * the dash length is bt_timer_frames(wait_time) FRAMES. */
                    float wait = cdur;
                    if (atk->scale_charge_with_range)
                        wait += bt_sqrtf(s->echarge_dx[i] * s->echarge_dx[i] +
                                         s->echarge_dy[i] * s->echarge_dy[i]) / 250.0f / 60.0f;
                    s->echarge[i] = bt_timer_frames(wait);
                }
            } else if (s->eatk[i] <= 0.0f && bt_charge_in_range(atk, dx, dy)) {
                /* start_shoot (charging:68-75): the animation's t=0 method sets
                 * _can_move = false, mass x5, and locks the direction for
                 * Timing.START_SHOOT -- the two/three set_target draws land in
                 * THIS frame, not at the dash. */
                s->ewind[i] = 1;
                s->eatk[i] = (float)atk->shoot_at_f - 0.5f;   /* frames (the -0.5 half-frame key window) */
                bt_anglerfish_started_charging(s, i, kind);
                if (atk->charge_timing == 0)
                    bt_charge_target_dir(s, i, *atk, dx, dy,
                                         &s->echarge_dx[i], &s->echarge_dy[i]);
                float m = s->emass[i] * 5.0f;   /* charging_attack_behavior mass_multiplier */
                s->phys.bodies[i].mass = m; s->phys.bodies[i].inv_mass = 1.0f / m;
            }
        } else if (beh == BT_BEH_JUMP) {
            /* jump_attack_behavior.gd:64-197.  The timers are seconds in binary64. */
            BT_DEVICE unsigned char* jf = &s->e_jump_flags[i];
            if (*jf & 1u) {
                can_move = 0;
                s->e_jump_t[i] += (double)BT_DT * time_factor;
                double since = s->e_jump_t[i] - (double)atk->jump_delay;
                if (since >= 0.0) {
                    double p = since / (double)atk->jump_dur;
                    float px, py;
                    if (p >= 1.0) {
                        /* _land: on the target, collision and hitbox back,
                         * cooldown restarted, landShoot.shoot() */
                        px = s->e_jump_tx[i]; py = s->e_jump_ty[i];
                        *jf = 2u;
                        s->e_jump_timer[i] = (double)atk->jump_cd;
                        s->phys.bodies[i].layer = bt_enemy_body_layer(s, i);
                        s->phys.bodies[i].mask = bt_enemy_body_mask(s, i);
                    } else {
                        double v = p;
                        if (p >= 0.5) {
                            /* 0.5 + ease((p - 0.5) * 2, -3.0) * 0.5 (Math::ease, c < 0) */
                            double t = (p - 0.5) * 2.0;
                            double a2 = t * 2.0, b2 = (1.0 - t) * 2.0;
                            double e = t < 0.5 ? 0.5 * a2 * a2 * a2 : 1.0 - 0.5 * b2 * b2 * b2;
                            v = 0.5 + e * 0.5;
                        }
                        float h = (float)(sin(v * 3.141592653589793) * (double)atk->jump_height);
                        float pf = (float)p;
                        px = s->e_jump_sx[i] + (s->e_jump_tx[i] - s->e_jump_sx[i]) * pf;
                        py = s->e_jump_sy[i] + (s->e_jump_ty[i] - s->e_jump_sy[i]) * pf - h;
                    }
                    s->ex[i] = s->ehx[i] = px; s->ey[i] = s->ehy[i] = py;
                    s->phys.bodies[i].pos = bt_v2(px, py);
                    if (!(*jf & 1u)) {
                        short ls = BT_KIND_LAND_SHOT[kind];
                        if (ls >= 0) bt_fire_shot(s, i, BT_LAND_SHOTS[ls], movement.x, movement.y);
                    }
                }
            } else {
                s->e_jump_timer[i] -= (double)BT_DT * time_factor;
                if (*jf & 2u) {
                    can_move = 0;
                    s->e_land_timer[i] -= (double)BT_DT * time_factor;
                    if (s->e_land_timer[i] <= 0.0) {
                        /* _can_move_again */
                        *jf = 0u;
                        can_move = 1;
                        s->e_land_timer[i] = (double)atk->landing_cd;
                    }
                }
                if (s->e_jump_timer[i] <= 0.0 &&
                    bt_range_between(d2, (int)atk->min_range, (int)atk->max_range)) {
                    /* _try_start_jump: locked, hitbox and collision off */
                    *jf = 1u;
                    s->e_jump_t[i] = 0.0;
                    s->e_jump_sx[i] = s->ex[i]; s->e_jump_sy[i] = s->ey[i];
                    s->e_jump_tx[i] = s->px; s->e_jump_ty[i] = s->py;
                    s->phys.bodies[i].layer = bt_enemy_body_layer(s, i);
                    s->phys.bodies[i].mask = bt_enemy_body_mask(s, i);
                    can_move = 0;
                }
            }
            if (can_move) movement = bt_enemy_move(s, i);
        } else if (beh == BT_BEH_SPAWN) {
            int maxn = (int)(sst ? sst->atk.max_nb_spawns : atk->max_nb_spawns);
            if (maxn == 0 && sst) maxn = (int)atk->max_nb_spawns;
            int can = (maxn < 0) || (maxn > 0 && (int)s->espawn_n[i] < maxn);
            /* spawning_attack_behavior.gd:28-34,55-60: the same animation
             * structure as a shooting behaviour (trigger -> `shoot` method at
             * shoot_at_f -> animation_finished arms the cooldown, or
             * Utils.LARGE_NUMBER once `_current_nb_of_spawns` is spent). */
            if (s->ewind[i] != 0) {
                if (s->eatk[i] <= 0.0f) {
                    int spawned = 0;
                    if (s->ewind[i] == 1) {
                        s->espawn_n[i] = (unsigned char)(s->espawn_n[i] +
                                                         bt_spawn_attack_volley(s, i, kind, atk));
                        /* mom.gd:11–15 在召唤完成后额外射击一次，数量与子单位数无关。 */
                        int shot = BT_KIND_SPAWN_SHOT[kind];
                        if (s->estate[i] == 0 && shot >= 0)
                            bt_fire_shot_phase(s, i, BT_SPAWN_SHOTS[shot], movement.x, movement.y, 1);
                        spawned = 1;
                    }
                    int tail = (int)atk->anim_len_f - (int)atk->shoot_at_f;
                    if (spawned && tail > 0) {
                        s->ewind[i] = 2;
                        s->eatk[i] = (float)tail - 0.5f;   /* frames */
                    } else {
                        BtAttack A = *atk;
                        if (maxn > 0 && (int)s->espawn_n[i] >= maxn) {
                            s->eatk[i] = 1.0e9f;   /* Utils.LARGE_NUMBER frames */
                        } else {
                            float sr = (float)A.max_cd_rand;
                            float cd_f = bt_rand_range(s, bt_maxf(1.0f, (float)A.cooldown_f - sr),
                                                          (float)A.cooldown_f + sr);
                            s->eatk[i] = cd_f;   /* frames */
                        }
                        s->ewind[i] = 0;
                        /* slasher_egg.gd:4-6 / iron_lung.gd:27-30: the root
                         * script dies inside its wanted_to_spawn handler, right
                         * after the emit -- ONE child per egg, not a volley. */
                        self_die = (int)atk->kill_self_on_spawn;
                    }
                }
            } else if (can && s->eatk[i] <= 0.0f) {
                s->ewind[i] = 1;
                s->eatk[i] = (float)atk->shoot_at_f - 0.5f;   /* frames (the -0.5 half-frame key window) */
            }
        } else if (BT_KIND_BOOST[kind].radius > 0.0f) {
            if (BT_KIND_MOVK[kind] & BT_MOVK_HEALER) {
                /* healer.gd has NO BoostTimer: its BoostZone heals on
                 * body_entered (bt_enemy_lifecycle_heal_step, once per frame). */
            } else {
                /* buffer.gd:31-60: BoostTimer (initial_cd, then boost_cooldown);
                 * a charmed Buffer's zone holds the player/structures, so the
                 * sample goes to the retargeted boost instead. */
                bt_zone_update(s, i);
                s->ebtimer[i] -= 1.0f;   /* frames, not seconds (bt_timer_frames) */
                if (s->ebtimer[i] <= 0.0f) {
                    s->ebtimer[i] = bt_timer_frames((float)BT_KIND_BOOST[kind].cooldown);
                    if (bt_enemy_charmed(s, i)) bt_enemy_lifecycle_charmed_boost(s, i);
                    else bt_buffer_boost(s, i, kind);
                }
            }
        }

        /* pursuer.gd:50-52 _on_BoostTimer_timeout: an INDEPENDENT autostart
         * BoostTimer (its own child node), so it ticks whatever the attack
         * behavior does.  It fires every boost_cooldown seconds and boosts while
         * nb_times_boosted < max_boosts and the unit is alive.  The timer
         * reloads BEFORE the handler runs (Godot's Timer adds wait_time before
         * emitting timeout), so the next fire is one cooldown later either way. */
        if (bt_anglerfish_enabled(kind)) {
            bt_anglerfish_tick(s, i, kind);
        } else if (BT_KIND_SELFBOOST[kind].max_boosts > 0) {
            s->ebtimer[i] -= 1.0f;   /* frames (bt_timer_frames) */
            if (s->ebtimer[i] <= 0.0f) {
                s->ebtimer[i] = bt_timer_frames((float)BT_KIND_SELFBOOST[kind].cooldown);
                if ((int)s->enboost[i] < (int)BT_KIND_SELFBOOST[kind].max_boosts) {
                    bt_enemy_self_boost(s, i, kind);
                }
            }
        }

        /* unit.gd:170: a persistent shooting/jump lock holds the unit; the dash
         * moves along _current_movement whatever the flags say */
        if (!(s->echarge[i] > 0.0f) && (s->e_move_locked[i] || s->e_cant_move[i])) can_move = 0;
        /* enemy.gd:153-154: the stuck check closes Enemy._physics_process */
        bt_enemy_check_stuck(s, i, can_move && !(s->echarge[i] > 0.0f));
        BT_CONST_PTR(BtBodyPhysics) G = bt_kgeom(s, i);
        float base_spd = s->espd[i];
        if (BT_KIND_SPEED_CAP[kind] > 0.0f) {
            /* baby_trex.gd:5-21: min(speed + bonus_speed, player speed * cap) */
            float cap = updated_speed * BT_KIND_SPEED_CAP[kind];
            if (base_spd + bonus > cap) { base_spd = cap; bonus = 0.0f; }
        }
        BtVec2 mv = can_move ? bt_v2mul(bt_move_input(movement, base_spd, bonus, s->edecay[i]), time_factor) : bt_v2zero();
        BtVec2 kb = bt_v2mul(bt_v2(s->ekbx[i], s->ekby[i]), bt_knockback_scale(G->knockback_resistance));
        s->esup[i] = (bt_v2lensq(kb) > bt_v2lensq(mv)) ? 1 : 0;

        /* enemy.gd:157-162, unit.gd:259-274，时间倍率仅作用于移动输入。 */
        BtKnockbackTick tick = bt_knockback_advance(bt_v2(s->ekbx[i], s->ekby[i]), G->knockback_resistance);
        BtVec2 vel = bt_v2add(mv, tick.velocity);
        s->ekbx[i] = tick.stored.x; s->ekby[i] = tick.stored.y;
        /* unit.gd:158-161: bonus-speed decay AFTER this tick's velocity.  The
         * accumulator is binary64 (bt_decay_t, brotato_physics_math.h) and the
         * steps are 60 * (double)BT_DT and that * 5 -- 1.0000000521540642 and
         * 5.000000260770321, not exact 1.0 / 5.0 -- so the sum and the
         * max/min with 0.0 stay in the accumulator's precision. */
        if (s->edecay[i] > (bt_decay_t)0.0) {
            s->edecay[i] = bt_decay_maxf(s->edecay[i] - (bt_decay_t)BT_DECAY_STEP_POS, (bt_decay_t)0.0);
        } else if (s->edecay[i] < (bt_decay_t)0.0) {
            /* unit.gd:199-203: a held slow counts its hold down first */
            if (s->e_slow_hold[i] > 0.0) {
                s->e_slow_hold[i] -= (double)BT_DT;
                if (s->e_slow_hold[i] < 0.0) s->e_slow_hold[i] = 0.0;
            } else {
                s->edecay[i] = bt_decay_minf(s->edecay[i] + (bt_decay_t)BT_DECAY_STEP_NEG, (bt_decay_t)0.0);
            }
        }
        s->e_cmd_factor[i] = time_factor;
        s->e_cmd_kbx[i] = tick.velocity.x;
        s->e_cmd_kby[i] = tick.velocity.y;
        s->e_cmdvx[i] = vel.x; s->e_cmdvy[i] = vel.y;   /* Unit._integrate_forces_velocity */
        s->phys.bodies[i].active = 1;
        /* the deferred death boundary has already queued the spawned child, so
         * the egg dies after this frame's slot update (slasher_egg.gd:4-6). */
        if (self_die) { bt_credit_kill(s, i, 1); self_die = 0; }
    }

    /* Killed units keep their node for BT_POOL_DEATH_FRAMES and keep drifting
     * on the death knockback; their cached velocity for the next step is
     * produced here, exactly where a live slot's is. */
    bt_enemy_dying_step(s);
    });
    unsigned int live_before_deferred[(BT_MAX + 31) / 32];
    for (int w = 0; w < (BT_MAX + 31) / 32; ++w)
        live_before_deferred[w] = s->e_live_bits[w];

    BT_SERIAL( if (BT_MOVE_X[action] != 0.0f) s->player_facing = BT_MOVE_X[action] > 0.0f ? 1 : -1; );
    /* A stat that feeds a weapon changed (item acquired, upgrade, temp stat
     * expired, class-set tier): stats_manager.gd:36-45's deferred re-init of
     * every weapon reduces to ONE reset_cooldown clamp per live weapon -- ZERO
     * RNG (never get_next_cooldown) and only on frames a stat actually changed,
     * since `wpn_dirty` is set by bt_core_stat_add/_add_temp and by every
     * loadout mutation.  Placed before this frame's shots so a faster attack
     * speed takes effect immediately, like the next StatsManager frame did. */
    BT_SERIAL( if (s->wpn_dirty) { bt_weapon_stats_changed(s); s->wpn_dirty = 0; } );
    BT_COOP( BT_WPROJ_PHASE(s, &r); );
    BT_SERIAL({
        if (!s->end_wave_active) bt_birth_flush(s);
        bt_enemy_pool_step(s);
        bt_neutral_uid_step(s);
        bt_struct_pool_tick(s);
    });
    BT_SERIAL({
        bt_melee_step(s, BT_MOVE_X[action] != 0.0f || BT_MOVE_Y[action] != 0.0f, BT_MOVE_X[action]);
        bt_ranged_step(s, BT_MOVE_X[action] != 0.0f || BT_MOVE_Y[action] != 0.0f, s->player_facing);
    });

    /* Player/enemy contact damage is resolved at the END of this frame, after
     * every _physics_process system, because the engine forms the Area2D pair
     * in Physics2DServer::step and only delivers it (deferred) one frame later;
     * see the block just before the death check. */

    /* --- projectiles (projectile.gd:28-64; shapes from the attack table) --- */
    if (!s->end_wave_active) {
        BT_SERIAL( bt_orbit_step(s); );
        BT_COOP( BT_EPROJ_PHASE(s, &r); );
        BT_SERIAL( bt_bullet_hell_step(s); );
    }

    /* --- consumables: the Item lifecycle + pickup (consumable.gd extends Item) ---
     * During the wave-end window the attraction/pickup is driven by
     * bt_loot_wave_end_step (gold flies to the bag, consumables to the player with
     * the health gate bypassed), so the ordinary player-driven loop is skipped. */
    BT_SERIAL( if (!s->end_wave_active)
    for (int i = 0; i < (int)s->con_used; i++) {
        if (!s->conalive[i]) continue;
        /* item.gd:26-70's own movement for a dropped consumable: push back to its
         * destination, the 10-frame idle phase that turns `monitorable` on, then
         * the attract step toward the owner from the previous query flush.
         * The next callbacks run at the returned-snapshot boundary below.
         * Only the player attracts a consumable (player.gd:1005-1013). */
        float ax = item_player_x, ay = item_player_y + BT_ATTRACT_Y;
        /* item.gd:62-66: an item whose attractor is a DEAD player clears it and
         * stops (the player's own `dead` flag is exactly the hp<=0 the run-lost
         * path uses), so pass that through. */
        (void)bt_loot_item_step(&s->conx[i], &s->cony[i], s->con_arc[i], &s->con_attr[i],
                                bt_player_dead(s), ax, ay, BT_DT);
        s->conspd[i] = s->con_arc[i][BT_LOOT_ARC_SPEED];   /* _current_speed */
    }
    );

    /* --- materials (gold entities): the item.gd lifecycle + pickup ---
     * item.gd:26-70's own movement for every dropped gold: push-back to its drop
     * destination, the 10-frame idle phase that turns `monitorable` on, then the
     * attract step toward `attracted_by` with _current_speed += 20 per frame.
     * The flushed area callbacks that claim a gold, steal one from an evil_mob,
     * or bank it (bt_scalar_gold_pickup -> materials + 1:1 XP, main.gd:844-854)
     * run at the returned-snapshot boundary. Gold owned by a pet
     * (mat_by != 0, mat_attr == 2) is moved by bt_pet_gold_step, and gold owned by
     * an evil_mob (mat_mob >= 0) by bt_enemy_lifecycle_tick, so this pass only
     * moves the player's own gold. */
    BT_SERIAL({
    bt_generation_step(s);
    bt_enemy_lifecycle_tick(s);
    /* The wave-end window uses bt_loot_wave_end_step instead: the gold target is
     * the GoldBag; banking runs at the returned-snapshot query flush. */
    if (!s->end_wave_active)
    {
        float ax = item_player_x, ay = item_player_y + BT_ATTRACT_Y;
        for (int m = 0; m < (int)s->mat_used; m++) {
            if (!s->matalive[m]) continue;
            if (s->mat_by[m] != 0 || s->mat_attr[m] == 2) continue;   /* a pet owns it */
            if (s->mat_mob[m] >= 0) continue;                         /* a mob owns it */
            /* item.gd:62-66: a dead player is a dead attractor. */
            (void)bt_loot_item_step(&s->matx[m], &s->maty[m], s->mat_arc[m], &s->mat_attr[m],
                                    bt_player_dead(s), ax, ay, BT_DT);
        }
    }
    });
    /* --- StructureTimer (global/entity_spawner.gd:526-567
     * _on_StructureTimer_timeout): main.tscn's StructureTimer is an autostart
     * Timer with the default 1 s wait_time, so it fires once per whole second of
     * wave time (tick_in_wave % 60 == 0, cur_time = tick_in_wave / 60). The tick
     * queues the entities; nothing is instantiated until the spawner poll. --- */
    BT_SERIAL( if (!s->end_wave_active && s->tick_in_wave > 0 && (s->tick_in_wave + 2) % 60 == 0)
        bt_structure_timer(s); );

    /* pet motion + interaction zones (brotato_pet_motion.h): movement for every
     * pet, the DocMoth BoostZone on the player, Scapegoat damage/revive, the
     * Lootworm's own gold attract/pickup and tree melee, CatlingGun mad mode.
     * Runs after the player's magnet pass and before the firing block, so the
     * positions and zones this frame's shots use are the current ones. */
    BT_SERIAL( bt_step_pet_motion(s); );

    /* Ammosaurus.update_data copies the best owned WeaponData, selected by tier
     * and then DPS, and falls back to its scene default.  The copied Weapon node
     * is represented by the same resolved stats used by the player weapon. */
    BT_SERIAL({
    for (int p = 0; p < s->pet_n; p++) {
        if (!s->pet_alive[p] || s->pet_weapon_ready[p]) continue;
        int ai = bt_pet_ai_index_row((int)s->pet_opcode[p], (int)s->pet_row[p]);
        if (ai < 0 || BT_PET_AI[ai].subclass != 2) continue;
        BtPlayerWeaponStats resolved;
        bt_ammosaurus_weapon(s, p, ai, &resolved);
    }
    });

    /* pets/turrets fire on their real WeaponStats cooldown at the nearest enemy
     * in range (BT_ITEM_WSTATS damage/cooldown/range; no scalar DPS). */
    BT_SERIAL({
    for (int p = 0; p < s->pet_n; p++) {
        if (!s->pet_alive[p]) continue;
        /* A plain StructureEffect entity (the landmines item's mine and the
         * BotOMine's dropped bombs) extends Structure, which has no attack: only
         * Turret.shoot fires projectiles.  The mine is armed and triggered by its
         * own Area2D instead (bt_item_expl_landmine_tick below). */
        if (s->pet_opcode[p] == BT_ITEMEFF_DART_TRAP) { bt_dart_trap_step(s, p); continue; }
        if (s->pet_opcode[p] == BT_ITEMEFF_RATZILLA) { bt_ratzilla_attack(s, p, &r); continue; }
        if (s->pet_opcode[p] == BT_ITEMEFF_HUNGRY_HUNGRY_DINOSAUR) { bt_dinosaur_attack(s, p, &r); continue; }
        if (s->pet_opcode[p] == BT_ITEMEFF_STRUCTURE) continue;
        /* Garden: an is_spawning TurretEffect shoots no projectile; it emits a
         * fruit on its own cooldown with no target requirement (garden.gd:5-11).
         * Owned by bt_structure_spawning_tick (brotato_structures.h) below. */
        if (s->pet_opcode[p] == BT_ITEMEFF_TURRET &&
            BT_ITEM_EFF_ROWS[s->pet_row[p]].is_spawning) continue;
        float ox = s->pet_x[p], oy = s->pet_y[p];
        /* BotOMineEffect: the pet drops a landmine (its nested effect's scene)
         * into the structures queue every landmine spawn_cooldown
         * (bot_o_mine.gd:53-54,107-113). The cooldown was initialised to the
         * curse-transformed landmine spawn_cooldown at spawn. */
        if (s->pet_opcode[p] == BT_ITEMEFF_BOT_O_MINE && s->pet_lm_cd[p] > 0.0f) {
            s->pet_lm_timer[p] -= BT_DT;
            if (s->pet_lm_timer[p] <= 0.0f) {
                s->pet_lm_timer[p] = s->pet_lm_cd[p];
                BT_CONST_PTR(BtItemEff) PE = &BT_ITEM_EFF_ROWS[s->pet_row[p]];
                if (PE->child != BT_ITEM_EFF_NONE) {
                    float lx, ly;
                    bt_pos_in_area(s, ox, oy, 100.0f, 0.0f, 0, &lx, &ly);
                    bt_queue_struct(s, 0xFFFF, PE->child, lx, ly);
                }
            }
        }
        s->pet_timer[p] -= BT_DT;
        /* Turret.should_shoot refuses while `_pending_die` (turret.gd:78), but
         * turret.gd:39 keeps decrementing `_cooldown` every frame the node is
         * alive: a structure killed by MAX_STRUCTURES only plays its death
         * animation 5.0 s later (structure.gd:69-76), so its cooldown keeps
         * running until then, it just cannot fire.  A Garden overrides
         * should_shoot without that test (garden.gd:9-10) and is handled by
         * bt_structure_spawning_tick below. */
        if (s->pet_pool_pending[p]) continue;
        if (s->pet_opcode[p] == BT_ITEMEFF_BONK_DOG && bt_bonk_attack(s, p)) continue;
        if (s->pet_opcode[p] == BT_ITEMEFF_BLAZEMANDER && bt_blazemander_attack(s, p)) continue;
        int builder = s->pet_opcode[p] == BT_ITEMEFF_BUILDER_TURRET;
        int turret = builder || (s->pet_opcode[p] == BT_ITEMEFF_TURRET &&
                     BT_ITEM_EFF_ROWS[s->pet_row[p]].scene == BT_ISTR_RES___ENTITIES_STRUCTURES_TURRET_TURRET_TSCN);
        if (s->pet_timer[p] > 0.0f && !(turret && s->pet_lm_timer[p] > 0.0f)) continue;
        int tgt = -1; float bd = s->pet_range[p] * s->pet_range[p];
        /* the pet TargetBehavior scans the ENEMY list only; neutral trees are
         * never a shooting target (the Lootworm reaches them through its own
         * TreeArea2D melee in pet_motion). Friendly shots still collide with a
         * tree Hurtbox if one lies along the path. */
        for (int i = bt_enemy_next(s, 0, 1); i < (int)s->e_used; i = bt_enemy_next(s, i + 1, 1)) {
            if (!s->ealive[i] || s->eneutral[i]) continue;
            float dx = s->ex[i] - ox, dy = s->ey[i] - oy;
            float d2 = dx * dx + dy * dy;
            if (s->pet_opcode[p] == BT_ITEMEFF_MOSQUITOR) {
                if (s->e_charmed[i] || d2 > s->pet_range[p] * s->pet_range[p]) continue;
                int old = tgt >= 0 && bt_mosquitor_debuffed(s, tgt, s->pet_row[p]);
                int debuffed = bt_mosquitor_debuffed(s, i, s->pet_row[p]);
                if (tgt < 0 || old > debuffed || (old == debuffed && d2 < bd)) { bd = d2; tgt = i; }
            } else if (d2 < bd) { bd = d2; tgt = i; }
        }
        if (turret) {
            if (!bt_turret_animation_shoot(s, p, tgt >= 0)) continue;
        } else if (tgt < 0) continue;
        /* weapon_service.gd:237-249 applied the percent-damage bonus once, at
         * init: the shot carries pet_dmg as spawned, never a per-shot
         * stat_percent_damage multiply. */
        float dmg = s->pet_dmg[p];
        if (dmg < 1.0f) dmg = 1.0f;
        /* A Turret / BuilderTurret fires through turret.gd:88-104: the volley
         * draws the accuracy rotation (:94, 3 G), the shooting-sounds pick
         * (:96, 1 G) and one spread draw per projectile (:113, 3 G each), and
         * the animation-finished _get_next_cooldown (:155-157 -> :121-128, 3 G)
         * then sets the timer.  Every other pet class fires on its own fixed
         * cooldown with a deterministic fan here. */
        int is_turret_shoot = (s->pet_opcode[p] == BT_ITEMEFF_TURRET ||
                               s->pet_opcode[p] == BT_ITEMEFF_BUILDER_TURRET);
        float next_rot = tgt >= 0 ? bt_atan2f(s->ey[tgt] - oy, s->ex[tgt] - ox) : s->pet_tx[p];
        if (is_turret_shoot || s->pet_subclass[p] == 3) {
            BT_CONST_PTR(BtItemWeaponStats) W = bt_summon_base(s, &BT_ITEM_EFF_ROWS[s->pet_row[p]]);
            if (tgt >= 0) next_rot += bt_rand_range(s, -1.0f + W->accuracy, 1.0f - W->accuracy);
            if (turret) {
                s->pet_tx[p] = next_rot;
                // builder_turret.tscn:29–30，builder_turret.gd:219–228，turret_shoot_animation.tres:13–28。
                float muzzle = builder ? 2.0f - 58.5f * bt_minf(1.0f, bt_structure_range(s) / 300.0f) : -12.0f;
                oy += -18.0f + muzzle * 0.8f;
            }
            if (!is_turret_shoot) s->pet_timer[p] = s->pet_cd[p];
            if (is_turret_shoot) (void)bt_rng_bounded(&s->rng, 1u);   /* shooting_sounds pick (1 draw) */
        } else if (s->pet_opcode[p] == BT_ITEMEFF_CATLING_GUN) {
            s->pet_timer[p] = bt_catling_interval(s->pet_cd[p], s->pet_mad[p]) / 60.0f;
        } else {
            s->pet_timer[p] = s->pet_cd[p];
        }
        if ((s->pet_subclass[p] == 2 && !s->pet_weapon_ranged[p]) ||
            (BT_ITEM_EFF_ROWS[s->pet_row[p]].stats < BT_NITEM_WSTATS &&
             BT_ITEM_WSTATS[BT_ITEM_EFF_ROWS[s->pet_row[p]].stats].kind == 1)) {
            bt_enemy_hurtbox_entered(s, tgt, BT_HIT_FROM_PET_SHOOTER);
            int melee_kill = 0;
            (void)bt_item_expl_hit_enemy(s, tgt, s->pet_dmg[p], 0, 1.0f,
                                         s->pet_burn_chance[p], s->pet_burn_dmg[p], s->pet_burn_dur[p], 0.0f, 0.0f, -1,
                                         0, &melee_kill, 0);
            if (melee_kill) { r += s->rew.kill; s->ep_rew_kill += s->rew.kill; }
            continue;
        }
        /* real projectile, not direct damage: pet fires at the target on its
         * WeaponStats speed/spread/count (player-style, hits enemies). The
         * weapon's burning_data rides the shot (init_burning_data at spawn,
         * weapon_service.gd:296-333): the hitbox applies it to the target. */
        int np = (int)s->pet_nproj[p];
        for (int k = 0; k < np; k++) {
            float a;
            if (is_turret_shoot || s->pet_subclass[p] == 3) {
                a = bt_rand_range(s, next_rot - s->pet_spread[p], next_rot + s->pet_spread[p]);
            } else {
                a = next_rot;
                if (np > 1) a += s->pet_spread[p] * ((float)k / (float)(np - 1) - 0.5f) * 2.0f;
            }
            if (s->pet_opcode[p] == BT_ITEMEFF_TURRET && BT_ITEM_EFF_ROWS[s->pet_row[p]].is_burning) {
                bt_flame_turret_shot(s, p, ox, oy, a);
                continue;
            }
            int pj = bt_spawn_projectile(s, ox, oy, a, s->pet_pspeed[p], dmg, BT_SHAPE_CIRCLE,
                                         s->pet_proj_r[p], 0.0f, 0.0f, a, 1);
            if (pj >= 0) {
                /* fly.gd:10 keys on `hitbox.from is Pet and
                 * from.shoot_projectiles`: pet.gd:6's export is true only for
                 * catling_gun.tscn / bot_o_mine.tscn, i.e. exactly these two
                 * effect classes (a Turret is a Structure and never triggers). */
                if (s->pet_opcode[p] == BT_ITEMEFF_MOSQUITOR || s->pet_opcode[p] == BT_ITEMEFF_CATLING_GUN ||
                    s->pet_opcode[p] == BT_ITEMEFF_BOT_O_MINE)
                    s->pr_pet[pj] = 1;
                s->pr_data[pj].shot.burn_chance = s->pet_burn_chance[p];
                s->pr_data[pj].shot.burn_dmg = s->pet_burn_dmg[p];
                s->pr_data[pj].shot.burn_dur = s->pet_burn_dur[p];
                s->pr_data[pj].shot.crit_chance = s->pet_crit_chance[p];
                s->pr_data[pj].shot.crit_dmg = s->pet_crit_dmg[p];
                /* the ExplodingEffect this entity hands to its shots (turret.gd
                 * :115 `_spawn_projectile_args.effects = effects`): the impact
                 * spawns it AT THE TARGET instead of the direct hit
                 * (unit.gd:552-578).  Empty for every other shooter. */
                s->pr_summon[pj] = (unsigned char)(p + 1);
                s->pr_expl[pj] = bt_item_expl_shot_effect(s, p);
            }
        }
        if (is_turret_shoot && !turret) s->pet_timer[p] = bt_roll_turret_cooldown(s, p);
    }
    });

    /* structures that move: wandering_bot.gd:18-21 (_physics_process directly
     * assigns global_position = players[player_index].global_position +
     * Vector2(cos(_angle), sin(_angle)) * distance, with `_angle += delta *
     * rotation_speed`).  This runs AFTER the turret firing loop above so the
     * turret targets from the bot's PRE-move position -- Godot calls
     * Turret._physics_process before WanderingBot._physics_process inside the
     * node's call_multilevel (base script level before the derived level), and
     * the shared core's pet_motion step runs before this firing block. */
    BT_SERIAL({
    for (int p = 0; p < s->pet_n; p++) {
        if (!s->pet_alive[p]) continue;
        if (bt_pet_ai_index_row((int)s->pet_opcode[p], (int)s->pet_row[p]) >= 0) continue;   /* not a structure */
        if (BT_ITEM_EFF_ROWS[s->pet_row[p]].key != BT_ISTR_WANDERING_BOT) continue;
        s->pet_wb_angle[p] += BT_DT * s->pet_wb_rots[p];
        s->pet_x[p] = s->px + bt_cosf(s->pet_wb_angle[p]) * s->pet_wb_dist[p];
        s->pet_y[p] = s->py + bt_sinf(s->pet_wb_angle[p]) * s->pet_wb_dist[p];
    }
    });

    /* Garden: the is_spawning turrets emit a fruit on their own cooldown (no
     * target requirement), handled after the projectile-firing block. */
    /* landmines: the trigger Area2D arms the mine on body_entered and explodes
     * it at its own position on body_exited (landmine.gd:29-46).  Runs after the
     * firing block so this frame's positions are the current ones. */
    /* burning on hit (BT_ITEM_BURNING): eburn counts the remaining FRAMES and
     * eburndmg is the damage of one tick; unit.tscn's BurningTimer deals it once
     * per bt_burn_period_frames() and decrements the duration (unit.gd:661-707).
     * The body lives in bt_burn_tick() so a parallel schedule can precompute the
     * tick set (bt_burn_scan) and run the ordered RNG/kill side through the same
     * per-enemy function (bt_burn_tick_one). */
    /* --- the deferred half of the player/enemy contact (BtState.epend): the
     * queued hurt_area_entered_deferred call, applied BEFORE this frame's
     * explosion tick.
     *
     * ENGINE ORDER.  One physics iteration is (main/main.cpp:2383-2410)
     *   1. iteration_prepare
     *   2. PhysicsServer::flush_queries / Physics2DServer::sync /
     *      Physics2DServer::flush_queries -- the pairs the PREVIOUS step's
     *      _update_shapes queued are delivered HERE (Space2DSW::call_queries ->
     *      Area2DSW::call_queries -> Area2D::_area_inout -> the script's
     *      area_entered handler unit.gd:610-611, which call_deferred()s
     *      hurt_area_entered_deferred),
     *   3. main_loop->iteration() -- SceneTree::iteration: the
     *      "physics_process" group pass (every _physics_process, tree order) and
     *      then MessageQueue::flush() (scene/main/scene_tree.cpp:603-609), which
     *      RUNS hurt_area_entered_deferred,
     *   4. Physics2DServer::step -- the collide/pair resolution
     *      (Step2DSW::step -> Space2DSW::update + island setup ->
     *      AreaPair2DSW::setup does the overlap test and queues the NEXT
     *      signal).
     *
     * So inside ONE frame the deferred contact hit is applied BEFORE that
     * frame's Area2D pair resolution, never after it.  The previous placement
     * (the frame's tail, after BT_ITEMSFX_PHASE, inside BT_CONTACT_PHASE) gave
     * every effect the player's hurt path spawns a one-frame phase error: the
     * Bull's explode_on_hit (player.gd:475-480 -> bt_explode) instantiates the
     * explosion node from this path, and an explosion spawned AFTER the
     * explosion tick can only have its deferred-collision age-0 frame consumed
     * by the NEXT frame's bt_item_expl_tick, so it silently loses the first of
     * its three overlap frames (brotato_item_explosions.h:528-580).  The trace
     * oracle pins the phase: migration/game/rl_trace.contact161_normal.jsonl
     * has the contact damage first visible on tick 278 (hp 30 -> 29) and both
     * Bull-explosion kills on tick 279 (5 -> 3 enemies) -- exactly ONE frame
     * apart, never two.
     *
     * The deferred callback runs after node callbacks and before the physics
     * step, so the explosion uses the player's post-move position. --- */
    BT_COOP( BT_CONTACT_APPLY_PHASE(s, &r); );
    /* The same flush continues with the deferred shots (weapon.gd:192-194
     * call_deferred("deferred_shoot") for EVERY Weapon, melee and ranged): the
     * hurt handler was queued first (flush_queries precedes iteration), so its
     * two draws precede every shot's.  The FIFO is SLOT ORDER -- each Weapon is
     * a direct child of the container, added in acquisition order
     * (player.gd:376-390), so the physics_process group walk and its
     * call_deferred order follow the dense slot order -- so ONE slot-ordered
     * pass interleaves the ranged and melee halves, exactly as the source's
     * single MessageQueue does.  Serial: it draws from the global stream and
     * mutates the weapon world. */
    BT_SERIAL({
    /* The flush's FIRST queued calls are the deferred timeouts and the deferred
     * hurt handlers queued before this frame's _physics_process; the weapon-hit
     * deliveries queued during the PREVIOUS frame's physics (unit.gd:610-611)
     * come next, and this frame's own deferred shots last.  Draining here is
     * what makes a melee overlap damage exactly one frame later. */
    bt_melee_mhit_drain(s);
    int fcount = (int)s->wpn_count;
    if (fcount > BT_WEAPON_CAPACITY) fcount = BT_WEAPON_CAPACITY;
    BT_WEAPON_LOOP
    for (int fslot = 0; fslot < fcount; fslot++) {
        bt_ranged_flush_slot(s, fslot);
        bt_melee_flush_slot(s, fslot);
    }
    });


    /* position-based item explosions (rocket turret / landmines / BotOMine
     * bombs / explode_on_consumable / explode_on_death): age the pool, expire
     * past the 3-frame window and hit every target once
     * (brotato_item_explosions.h).  Runs after every producer of this frame.
     * The garden, landmine, burning and explosion calls are ONE phase
     * (bt_itemsfx_phase_serial) with a single re-schedulable entry point. */
    BT_COOP( BT_ITEMSFX_PHASE(s, &r); );

    /* TempStatsPerIntervalEffect: grant `value` of `key` every `interval` s
     * (stacks accumulate; reset_on_hit clears them via bt_player_damage). */
    BT_SERIAL({
    for (int t = 0; t < s->n_tsi; t++) {
        s->tsi_timer[t] -= BT_DT;
        if (s->tsi_timer[t] <= 0.0f) {
            s->tsi_timer[t] += s->tsi_interval[t];
            s->tsi_stacks[t] += 1.0f;
            bt_core_stat_add_temp(s, (int)s->tsi_id[t], s->tsi_val[t]);
        }
    }
    });
    /* enemy_percent_damage_taken debuff records: percent_damage_taken_enemy_
     * effect_behavior.gd:23-28 _process -- each active record's timer counts
     * FRAMES and on expiry only that record's own added percent is removed
     * (:121-137).  Runs once per step, after every producer of this frame. */
    BT_SERIAL( bt_enemy_hit_tick(s); );

    /* #9/#10 decaying temp stats: expire and remove */
    BT_SERIAL({
    for (int d = 0; d < s->n_dt; d++) {
        if (s->dt_remain[d] <= 0.0f) continue;
        s->dt_remain[d] -= BT_DT;
        if (s->dt_remain[d] <= 0.0f) bt_core_stat_add_temp(s, (int)s->dt_id[d], -s->dt_val[d]);
    }
    });

    /* --- player/enemy contact: player Hurtbox (21 @ (0,-12)) vs enemy contact
     * Hitbox (real per-kind radius/offset).  This is the discrete Area2D overlap
     * Physics2DServer::step resolves, so it runs at the frame's end, after every
     * _physics_process system -- and its two engine timing rules (BtState.ehx /
     * BtState.epend) are:
     *   1. the enemy Hitbox AREA is sampled at the enemy's PREVIOUS-step
     *      position (ehx/ehy) -- a MODE_CHARACTER body's Node transform is one
     *      step behind the integrated body -- while the player's MODE_KINEMATIC
     *      Hurtbox is already at this step's position (px/py);
     *   2. the pair only QUEUES the hit: unit.gd:610-611's area_entered handler
     *      call_deferred()s hurt_area_entered_deferred, which runs in the NEXT
     *      frame's flush -- and, inside that frame, BEFORE its explosion tick
     *      (BT_CONTACT_APPLY_PHASE above), never after it: the Bull explosion
     *      the hit spawns must not lose the age-0 promotion of its first frame.
     * The player and enemy BODIES never physically collide (masks exclude it),
     * which the solver already enforces. --- */
    /* fly.gd:11 call_deferred("shoot"): the reaction volley a hitbox entry
     * queued during this frame's hit resolution fires at the deferred boundary,
     * one step after the roll -- the same boundary the queued contact hurt
     * above crosses. */
    BT_SERIAL( bt_enemy_fly_flush(s); );
    BT_COOP( BT_CONTACT_PHASE(s, &r); );
    BT_SERIAL({
        if (!s->end_wave_active && s->p_hurtbox_frames > 0.0f)
            s->p_hurtbox_frames -= 1.0f;
    });

    BT_SERIAL( if (s->hp < 0.0f) s->hp = 0.0f; );
    if (bt_player_dead(s)) {
        BT_SERIAL({
            bt_combat_audio_run_lost(s);
            bt_combat_audio_end_wave(s);
            s->done = 1;
            s->pending_wave_rew = 0.0f;
            s->ep_rew_death += s->rew.death;
        });
        r += s->rew.death;
    }
    BT_SERIAL( if (!s->done) bt_progress_award_levels(s); );

    BT_SERIAL( s->ticks++; );
    BT_SERIAL({
    if (s->end_wave_active) {
        /* Wave-end window (main.gd:1178-1234 then the 2.0 s EndWaveTimer): the
         * WaveTimer is stopped (time_left stays 0), the room is empty and the
         * spawners are off (entity_spawner.gd:580-608 / wave_manager.gd:259-263
         * clean_up_room), so only the player, the window timers and the
         * observation advance.  obs[7] phase stays 0 until the EndWaveTimer
         * expires (bt_progress_wave_end_finish flips it). */
        bt_progress_wave_end_step(s);
    } else {
        s->tick_in_wave++;
        if (!s->half_wave_converted &&
                (float)s->tick_in_wave >= s->wave_duration * 30.0f) {
            bt_character_convert_half_wave(s);
            s->half_wave_converted = 1;
        }
        s->time_left -= (bt_clock_t)BT_DT;
        /* The bridge observes the game's WaveTimer AFTER this frame's decrement
         * (the observed_time convention above: "the live timer has already
         * advanced for the upcoming step"), so the game's timeout -- its binary64
         * time_left reaching 0, RunData.on_wave_end / the clean_up_room kill --
         * corresponds to THIS clock being one frame from 0: fire at BT_DT, not at
         * 0.  Measured on v4_demon_s1 wave 1: the game's timer reads 0 and
         * RunData.current_living_enemies snaps 5 -> 0 on row 179, while this
         * clock's raw value there is BT_DT + float dust; the old `<= 0` test fired
         * two rows later.  The tolerance covers that accumulation dust (1e-4 s is
         * well under half a tick). */
        if (s->time_left <= 1e-4f && !s->done) {
        s->waves_cleared++;
        s->birth_audio_head = s->birth_audio_count = 0; /* main.gd:1078-1079 */
        s->main_audio_head = s->main_audio_count = 0;
        float wb = bt_reward_wave_bonus(s);
        if (s->rew.wave_drip_max > 0.0f) {
            s->pending_wave_rew += wb;
        } else {
            r += wb;
            s->ep_rew_wave += wb;
        }
        if (s->wave == BT_WAVES && !s->endless) {
            s->cleared_game = 1;
            s->won = 1;
            /* main.gd:909-933 clean_up_room still runs on a wave-20 win: it
             * appends the next decade's elite schedule (init_elites_spawn(
             * current_wave + 10, 0.0)) BEFORE the end_wave sound pick. */
            if (s->wave % 10 == 0 && s->wave >= 10)
                bt_schedule_elites_endless(s, s->wave + 10, 0.0f);
            bt_combat_audio_end_wave(s);
            bt_combat_audio_run_won(s);
            s->done = 1;
            if (s->rew.wave_drip_max > 0.0f) {
                if (s->rew.win != 0.0f) s->pending_wave_rew += s->rew.win;
            } else {
                r += s->rew.win;
            }
        } else {
            /* Campaign waves 1..19, and (in endless) wave 20 and every wave past
             * it: main.gd:_set_run_states leaves _is_run_won false for an endless
             * run with live players, so the run continues into the next wave
             * forever (it ends only when every player dies). */
            bt_progress_end_wave(s);
        }
        }
        bt_wave_tick_timer_step(s);
    }
    });

    BT_SERIAL({
    bt_main_audio_step(s);
    bt_birth_audio_step(s);

    int visual_steps = bt_player_visual_step(s,
        BT_MOVE_X[action] != 0.0f || BT_MOVE_Y[action] != 0.0f,
        updated_speed / BT_PLAYER_SPEED);
    bt_player_visual_emit_steps(s, visual_steps);
    });
    /* weapon.gd:181-185 -- the Player's _physics_process runs before the
     * physics server integrates this frame, so the weapon angle it stores is
     * built from the PREVIOUS frame's end positions (verified against the
     * retail capture: hb_rot(179)=1.60339 equals the angle from the weapon to
     * the swing target's row-178 position, not its row-179 one).  Place this
     * before the integration/readback below so the core aims with the same
     * frame-start positions. */
    BT_SERIAL( bt_melee_reaim_frame(s); );
    BT_SERIAL({
        /* An enemy killed by this walk's deferred hit still performs the
         * movement commanded before it died; death disables body collision. */
        for (int i = 0; i < s->e_used; ++i) {
            if ((live_before_deferred[i >> 5] & (1u << (i & 31))) &&
                !s->ealive[i] && s->edying[i]) {
                s->ex[i] += s->phys.bodies[i].vel.x * BT_DT;
                s->ey[i] += s->phys.bodies[i].vel.y * BT_DT;
            }
        }
    });
    BT_COOP( bt_phys_step(&s->phys); );
    BT_SERIAL({
        for (int i = 0; i < s->e_used; ++i) if (s->ealive[i]) {
            s->ex[i] = s->phys.bodies[i].pos.x;
            s->ey[i] = s->phys.bodies[i].pos.y;
            s->phys.bodies[i].vel = bt_v2(s->e_cmdvx[i], s->e_cmdvy[i]);
        }
    });
    /* Publish the next query flush in the returned snapshot: the bridge records
     * after that flush, before its next node walk. Detection uses this walk's
     * item/player poses and the NPC Area poses retained in ehx/pet_hx. */
    BT_SERIAL({
        int gold_collected = bt_item_callback_pass(s);
        if (gold_collected > 0 && s->rew.gold != 0.0f) {
            float gr = s->rew.gold * (float)gold_collected;
            r += gr;
            s->ep_rew_gold += gr;
        }
    });
    /* F = gamma*Phi(s') - Phi(s) for this transition (brotato_reward.h).  The
     * next statement's state is still the end-of-transition state: bt_core_reset
     * only runs below, so Phi(s') is read here.  On an episode end Phi is taken
     * as 0 (episodic convention) and the transition pays -Phi(s). */
    BT_SERIAL({
        if (!s->defer_step_shaping) {
            if (s->rew.dmg_norm && s->rew.dmg < 0.0f) {
                float pos_delta = (s->ep_rew_kill + s->ep_rew_gold + s->ep_rew_wave) - base_pos0;
                if (s->won && s->rew.wave_drip_max <= 0.0f) pos_delta += s->rew.win;
                float death_delta = s->ep_rew_death - base_death0;
                float raw_dmg_r = r - pos_delta - death_delta;
                if (raw_dmg_r < s->rew.dmg) r += (s->rew.dmg - raw_dmg_r);
            }
            if (!s->done || !bt_player_dead(s)) {
                float drip = bt_reward_drip_wave(s);
                if (drip != 0.0f) r += drip;
            }
            r += bt_reward_shaping(s, rw_p0, s->done);
        }
        *reward = r;
        s->episode_return += r;
        bt_core_observe(s, obs);

        /* Latch EVERY capacity loss BEFORE the end-of-episode reset below zeroes the
         * per-episode flags: a loss in this step (including a per-entity refusal whose
         * shot died in the same tick) must survive the reset, because the wrapper
         * reads bt_capacity_mask() only after bt_core_step returns. */
        bt_capacity_latch_scan(s);
    });
    *terminal = 0.0f;

    if (s->done) {
        BT_SERIAL({
            if (!s->defer_step_shaping) {
                bt_core_add_log(s);
                if (!s->defer_reset) {
                    bt_core_reset(s);
                    bt_core_observe(s, obs);
                }
            }
        });
        *terminal = 1.0f;
    }
}

/* Per-id action legality - the SINGLE source of truth for the legality row.
 * bt_action_mask (CPU env) and btgo_action_mask_warp (the lane-strided GPU
 * observation writer) both call exactly this, so the row can never drift
 * between backends.  Conditions mirror what the game's own handlers accept
 * (see the per-branch comments). */
BT_CORE_LINKAGE BT_HD int bt_action_legal(BT_DEVICE BtState* s, int id) {
    if (id < 0 || id >= BT_ACTIONS) return 0;
    if (s->phase == 0) return id < BT_ACT_MOVE_COUNT;
    if (s->phase == 2) {
        /* crate: one consumable is shown, take (opt 0 / opt 1 if meca) / recycle */
        if (s->crate_kind != BT_SHOP_NONE) {
            if (s->crate_kind == BT_SHOP_WEAPON) {
                if (id == BT_ACT_CRATE_TAKE) return bt_crate_can_take_weapon(s);
                if (id == BT_ACT_CRATE_TAKE_OPT1)
                    return s->crate_meca && bt_crate_can_take_weapon(s);
                return id == BT_ACT_CRATE_RECYCLE;
            }
            return id == BT_ACT_CRATE_TAKE || id == BT_ACT_CRATE_RECYCLE;
        }
        /* level-up: only a present offer; reroll needs >1 offer and gold
         * (upgrades_ui_player_container.gd:75 hides the button for one offer). */
        if (id >= 0 && id < 4) return bt_lvl_offer_present(s, id);
        if (id == BT_ACT_REROLL) {
            int offers = 0;
            for (int i = 0; i < 4; i++) offers += bt_lvl_offer_present(s, i);
            long long price = s->lvl_reroll_price > 0 ? s->lvl_reroll_price : 0;
            return offers > 1 && s->materials >= price;
        }
        return 0;
    }
    /* phase 1: the shop */
    if (id == BT_ACT_SKIP) return 1;
    /* Training-only action budget: once exhausted, refuse every other shop
     * action so lock/unlock oscillation cannot stall an episode. Game rules
     * have no cap (shop_action_budget == 0). */
    if (s->shop_action_budget > 0 && s->shop_actions_used >= s->shop_action_budget)
        return 0;
    int ready = s->shop_timer <= 0;
    if (id <= 3) {
        int slot = id;
        if (!ready) return 0;                      /* purchase delay */
        unsigned char kind = s->shop_kind[slot];
        unsigned short oid = s->shop_id[slot];
        double price;
        if (kind == BT_SHOP_ITEM && (int)oid < BT_NITEMS) {
            price = bt_shop_slot_price(s, slot);
        } else if (kind == BT_SHOP_WEAPON && bt_weapon_valid(oid)) {
            if (!bt_wshop_slot_can_buy(s, slot)) return 0;
            price = bt_shop_slot_price(s, slot);
        } else {
            return 0;                              /* empty / unsupported offer */
        }
        return bt_wshop_currency(s) >= price;
    }
    if (id == BT_ACT_REROLL) {
        if (bt_wshop_all_locked(s)) return 0;
        int free_reroll = s->free_rerolls_remaining > 0 || s->has_bonus_free_reroll;
        if (free_reroll) return 1;
        long long rr = s->shop_reroll_price > 0 ? s->shop_reroll_price : bt_discounted_reroll(s, s->paid_rerolls);
        return s->materials >= rr;
    }
    if (id >= BT_ACT_RECYCLE0 && id < BT_ACT_RECYCLE0 + 6) {
        if (bt_wshop_lock_current_weapons(s)) return 0;
        int slot = id - BT_ACT_RECYCLE0;
        return slot < (int)s->wpn_count && s->wpn_id[slot] != BT_WEAPON_NONE;
    }
    if (id >= BT_ACT_COMBINE0 && id < BT_ACT_COMBINE0 + 6) {
        if (bt_wshop_lock_current_weapons(s)) return 0;
        int slot = id - BT_ACT_COMBINE0;
        if (slot >= (int)s->wpn_count || s->wpn_id[slot] == BT_WEAPON_NONE) return 0;
        return bt_weapon_can_combine(s, slot);     /* the game's own can_combine */
    }
    if (id >= BT_ACT_LOCK0 && id < BT_ACT_LOCK0 + 4) {
        int slot = id - BT_ACT_LOCK0;
        return bt_shop_offer_is_lockable(s, slot) && !bt_wshop_lock_cap_reached(s, slot);
    }
    if (id >= BT_ACT_BAN0 && id < BT_ACT_BAN0 + 4) {
        int slot = id - BT_ACT_BAN0;
        if (s->shop_kind[slot] != BT_SHOP_ITEM) return 0;   /* weapons cannot be banned */
        return s->ban_mode && s->ban_tokens > 0 && bt_wshop_bannable_item(s, slot);
    }
    if (id >= BT_ACT_BUY_OPT1_0 && id < BT_ACT_BUY_OPT1_0 + 4) {
        int slot = id - BT_ACT_BUY_OPT1_0;
        return bt_meca_offer_live(s, slot) && ready && bt_wshop_slot_can_buy(s, slot) &&
               bt_wshop_currency(s) >= bt_shop_slot_price(s, slot);
    }
    if (id >= BT_ACT_DISMANTLE0 && id < BT_ACT_DISMANTLE0 + 4)
        return bt_meca_can_dismantle(s, id - BT_ACT_DISMANTLE0);
    if (id >= BT_ACT_MECHANIZE0 && id < BT_ACT_MECHANIZE0 + 2 * BT_SLOTS)
        return bt_meca_can_mechanize_option(s, (id - BT_ACT_MECHANIZE0) / 2);
    if (id >= BT_ACT_STEAL0 && id < BT_ACT_STEAL0 + 4) {
        /* shop_items_container.gd:101-110 + base_shop.gd:698 */
        int slot = id - BT_ACT_STEAL0;
        if (!ready || s->shop_item_steals == 0) return 0;
        unsigned char kind = s->shop_kind[slot];
        unsigned short oid = s->shop_id[slot];
        if (kind == BT_SHOP_ITEM && (int)oid < BT_NITEMS) return 1;
        if (kind == BT_SHOP_WEAPON && bt_weapon_valid(oid))
            return bt_wshop_slot_can_buy(s, slot);
        return 0;
    }
    return 0;
}

/* The whole legality row (CPU env, and any backend that writes it in one go). */
BT_CORE_LINKAGE BT_HD void bt_action_mask(BT_DEVICE BtState* s, BT_DEVICE unsigned char* mask) {
    if (mask == 0) return;
    for (int i = 0; i < BT_ACTIONS; i++) mask[i] = (unsigned char)(bt_action_legal(s, i) ? 1 : 0);
}
