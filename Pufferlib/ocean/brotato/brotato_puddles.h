/* brotato_puddles.h -- DLC 2 evolution puddles for the shared Brotato core.
 *
 * OWNERSHIP
 *   The acid and petrol puddles an evolved enemy leaves behind, their pools,
 *   their area against the player's body, and the player's acid DOT, petrol
 *   malus and in-puddle temp stats.  Constants come from
 *   extract_enemy_evolution.py (BT_PUDDLE_*, BT_ACID_*, BT_KIND_ACID_TRAIL).
 *
 * SOURCE (recovered single-pack v1.2)
 *   global/gpe_spawner.gd:31-110       the pools, the eviction, the sizes
 *   entities/gpe/acid_puddle/acid_puddle.gd, petrol_puddle/petrol_puddle.gd
 *                                      init draws, spawn tween, lifetime, despawn
 *   entities/units/enemies/enemy.gd:480-490 spawn_evolution_puddle_at
 *   entities/units/enemies/attack_behaviors/charging_attack_behavior.gd:72-76,
 *   charging_attack_with_warning_line.gd:83-90   the charge's puddle period
 *   projectiles/projectile.gd:183-215, bullet_enemy/enemy_projectile.gd:41-45
 *                                      the shot's puddle on a stop
 *   entities/units/enemies/jungle/basic/ankylosaurus/ankylosaurus.gd:18-30
 *   entities/units/player/player.gd:237, 1348-1445   DOT, malus, temp stats
 *
 * The area test is Godot's circle-vs-circle SAT axis along the centre line:
 * the scaled CircleShape2D's support along n is radius * |S n|.
 */
#pragma once

#include "brotato_state.h"

#define BT_PUDDLE_ACID 0
#define BT_PUDDLE_PETROL 1

BT_HD static void bt_puddle_reset(BT_DEVICE BtState* s) {
    for (int t = 0; t < 2; t++)
        for (int k = 0; k < BT_PUDDLE_SLOTS; k++) {
            s->pud_state[t][k] = 0;
            s->pud_small[t][k] = 0;
            s->pud_in[t][k] = 0;
            s->pud_x[t][k] = 0.0f;
            s->pud_y[t][k] = 0.0f;
            s->pud_t[t][k] = 0.0;
            s->pud_seq[t][k] = 0u;
            s->pud_owner[t][k] = -1;
        }
    s->pud_seq_next = 0u;
    s->pud_overflow = 0;
    s->acid_dot_active = 0;
    s->acid_in_puddle = 0;
    s->acid_puddle_count = 0;
    s->acid_dot_remaining = 0.0;
    s->acid_tick_timer = 0.0;
    s->acid_damage_per_tick = 0.0f;
    s->petrol_in_puddle = 0;
    s->petrol_puddle_count = 0;
    s->petrol_malus = 0.0f;
    s->puddle_bonus_on = 0;
}

/* Tween TRANS_BACK EASE_OUT from 0 to 1 over the spawn duration. */
BT_HD static float bt_puddle_grow(float t, float dur) {
    if (t >= dur) return 1.0f;
    float u = t / dur - 1.0f;
    float k = 1.70158f;
    return u * u * ((k + 1.0f) * u + k) + 1.0f;
}

BT_HD static void bt_puddle_despawn(BT_DEVICE BtState* s, int type, int k) {
    if (s->pud_state[type][k] != 1) return;
    s->pud_state[type][k] = 2;
    s->pud_t[type][k] = 0.0;
}

/* _get_pooled_puddle + init: evict the live puddle closest to its timeout at
 * the cap, take a pooled node, then init's two rand_range draws. */
BT_HD static int bt_puddle_spawn(BT_DEVICE BtState* s, int type, float x, float y, int small) {
    int live = 0, evict = -1;
    float best = 0.0f;
    for (int k = 0; k < BT_PUDDLE_SLOTS; k++) {
        if (s->pud_state[type][k] != 1) continue;
        live++;
        float remaining = BT_PUDDLE_LIFETIME[type] - (float)s->pud_t[type][k];
        if (evict < 0 || remaining < best ||
            (remaining == best && s->pud_seq[type][k] < s->pud_seq[type][evict])) {
            best = remaining;
            evict = k;
        }
    }
    if (live >= BT_PUDDLE_MAX[type] && evict >= 0) bt_puddle_despawn(s, type, evict);
    int k = -1;
    for (int j = 0; j < BT_PUDDLE_SLOTS && k < 0; j++) if (s->pud_state[type][j] == 0) k = j;
    if (k < 0) { s->pud_overflow = 1; return -1; }
#ifdef BT_ACID_OBSERVER
    if (type == BT_PUDDLE_ACID) BT_ACID_OBSERVER(s);
#endif
    s->pud_state[type][k] = 1;
    s->pud_x[type][k] = x;
    s->pud_y[type][k] = y;
    s->pud_t[type][k] = 0.0;
    s->pud_small[type][k] = (unsigned char)(small ? 1 : 0);
    s->pud_in[type][k] = 0;
    s->pud_owner[type][k] = -1;
    s->pud_seq[type][k] = s->pud_seq_next++;
    (void)bt_rand_range(s, 0.0f, (float)(BT_PUDDLE_SPRITES[type] - 1));
    (void)bt_rand_range(s, 0.0f, 360.0f);
    return k;
}

/* enemy.gd:480-490 spawn_evolution_puddle_at. */
BT_HD static void bt_puddle_enemy_spawn(BT_DEVICE BtState* s, int slot, int small) {
    if (s->e_charmed[slot]) return;
    if (s->eevo[slot] == BT_EVO_MUTANT) (void)bt_puddle_spawn(s, BT_PUDDLE_ACID, s->ex[slot], s->ey[slot], small);
    else if (s->eevo[slot] == BT_EVO_MECA) (void)bt_puddle_spawn(s, BT_PUDDLE_PETROL, s->ex[slot], s->ey[slot], small);
}

/* projectile.gd:205-215: the shot's camp, read from its shooter at set_from. */
BT_HD static void bt_puddle_projectile(BT_DEVICE BtState* s, int i) {
    if (s->pr_evo[i] == BT_EVO_MUTANT) (void)bt_puddle_spawn(s, BT_PUDDLE_ACID, s->prx[i], s->pry[i], 1);
    else if (s->pr_evo[i] == BT_EVO_MECA) (void)bt_puddle_spawn(s, BT_PUDDLE_PETROL, s->prx[i], s->pry[i], 1);
}

BT_HD static int bt_puddle_overlaps_player(BT_DEVICE BtState* s, int type, int k) {
    float size = s->pud_small[type][k] ? BT_PUDDLE_SMALL[type] : BT_PUDDLE_NORMAL[type];
    float grow = bt_puddle_grow((float)s->pud_t[type][k], BT_PUDDLE_SPAWN_DUR[type]);
    float sx = BT_PUDDLE_BASE_SX[type] * size * grow;
    float sy = BT_PUDDLE_BASE_SY[type] * size * grow;
    float dx = s->px - s->pud_x[type][k];
    float dy = (s->py + BT_PLAYER_BODY_Y) - s->pud_y[type][k];
    float d = bt_mc_sqrtf(dx * dx + dy * dy);
    if (d <= 0.0f) return 1;
    float nx = dx / d, ny = dy / d;
    float support = BT_PUDDLE_RADIUS[type] * bt_mc_sqrtf(sx * sx * nx * nx + sy * sy * ny * ny);
    return d <= support + BT_PLAYER_BODY_R;
}

/* player.gd:1426-1445 update_being_in_puddle. */
BT_HD static void bt_puddle_bonus_update(BT_DEVICE BtState* s) {
    int in = s->acid_in_puddle || s->petrol_in_puddle;
    if (!s->puddle_bonus_on && in && bt_temporal_has(s, BT_ISTR_TEMP_STATS_WHILE_BEING_IN_PUDDLE)) {
        s->puddle_bonus_on = 1;
        (void)bt_temporal_apply_bucket(s, BT_ISTR_TEMP_STATS_WHILE_BEING_IN_PUDDLE, 1.0f);
    } else if (s->puddle_bonus_on && !in) {
        s->puddle_bonus_on = 0;
        (void)bt_temporal_apply_bucket(s, BT_ISTR_TEMP_STATS_WHILE_BEING_IN_PUDDLE, -1.0f);
    }
}

BT_HD static int bt_puddle_boots(BT_DEVICE BtState* s) {
    return s->scalar_effect[BT_ISTR_HAS_PLASTIC_BOOTS] > 0.0f;
}

BT_HD static void bt_player_update_petrol(BT_DEVICE BtState* s) {
    if (!bt_puddle_boots(s)) s->petrol_malus = s->petrol_in_puddle ? 1.0f : 0.0f;
}

/* One frame: the timers, the mutant ankylosaurus' puddle, the area pairs with
 * the player's body and the player's own update (player.gd:805-807).  The
 * timers accumulate the engine's float delta in binary64 like GDScript, so a
 * 1 s tick and the 5 s lifetime land on frames 60 and 300. */
BT_HD static void bt_puddle_step(BT_DEVICE BtState* s, BT_THREAD float* r) {
    for (int t = 0; t < 2; t++)
        for (int k = 0; k < BT_PUDDLE_SLOTS; k++) {
            if (s->pud_state[t][k] == 0) continue;
            s->pud_t[t][k] += (double)BT_DT;
            if (s->pud_state[t][k] == 1 && s->pud_t[t][k] >= (double)BT_PUDDLE_LIFETIME[t]) {
                bt_puddle_despawn(s, t, k);
            } else if (s->pud_state[t][k] == 2 && s->pud_t[t][k] >= (double)BT_PUDDLE_DESPAWN_DUR[t]) {
                /* _return_to_pool: returned_to_pool frees the ankylosaurus' hold */
                int o = (int)s->pud_owner[t][k];
                if (o >= 0 && o < BT_MAX && (int)s->e_acid_pud[o] == k) s->e_acid_pud[o] = -1;
                s->pud_state[t][k] = 0;
                s->pud_owner[t][k] = -1;
            }
        }
    for (int i = bt_enemy_next(s, 0, 1); i < (int)s->e_used; i = bt_enemy_next(s, i + 1, 1)) {
        if (!s->ealive[i] || !BT_KIND_ACID_TRAIL[s->ekind[i]]) continue;
        if (s->eevo[i] != BT_EVO_MUTANT || s->e_charmed[i] || s->e_acid_pud[i] >= 0) continue;
        int k = bt_puddle_spawn(s, BT_PUDDLE_ACID, s->ex[i], s->ey[i], 0);
        if (k >= 0) { s->e_acid_pud[i] = (short)k; s->pud_owner[BT_PUDDLE_ACID][k] = (short)i; }
    }
    if (s->end_wave_active || s->done) return;
    for (int t = 0; t < 2; t++)
        for (int k = 0; k < BT_PUDDLE_SLOTS; k++) {
            int in = s->pud_state[t][k] == 1 && bt_puddle_overlaps_player(s, t, k);
            if (in == (int)s->pud_in[t][k]) continue;
            s->pud_in[t][k] = (unsigned char)in;
            if (t == BT_PUDDLE_ACID && in) {
                /* acid_puddle.gd:39-47 apply_acid_dot */
                s->acid_damage_per_tick = bt_enemy_final_damage(
                    s, BT_ACID_DAMAGE_PER_TICK + BT_ACID_DAMAGE_PER_WAVE * (float)(s->wave - 1), 0.0f);
                s->acid_dot_active = 1;
                s->acid_puddle_count++;
                s->acid_in_puddle = 1;
                s->acid_dot_remaining = (double)BT_ACID_DOT_AFTER_EXIT;
            } else if (t == BT_PUDDLE_ACID) {
                s->acid_puddle_count--;
                if (s->acid_puddle_count <= 0) {
                    s->acid_puddle_count = 0;
                    s->acid_in_puddle = 0;
                    s->acid_dot_remaining = (double)BT_ACID_DOT_AFTER_EXIT;
                }
            } else if (in) {
                s->petrol_puddle_count++;
                s->petrol_in_puddle = 1;
            } else {
                s->petrol_puddle_count--;
                if (s->petrol_puddle_count <= 0) {
                    s->petrol_puddle_count = 0;
                    s->petrol_in_puddle = 0;
                }
            }
        }
    /* update_acid_damage */
    s->acid_tick_timer -= (double)BT_DT;
    if (s->acid_tick_timer < 0.0) s->acid_tick_timer = 0.0;
    if (s->acid_dot_active) {
        if (!s->acid_in_puddle) {
            s->acid_dot_remaining -= (double)BT_DT;
            if (s->acid_dot_remaining <= 0.0) s->acid_dot_active = 0;
        }
        if (s->acid_dot_active && !bt_puddle_boots(s) && s->acid_tick_timer <= 0.0) {
            s->acid_tick_timer = (double)BT_ACID_TICK_INTERVAL;
            /* on_damage_effect(damage, armor_applied = true, dodgeable = false) */
            float taken = bt_player_damage(s, s->acid_damage_per_tick, 0, -1, r);
            if (taken > 0.0f) *r += bt_reward_dmg_penalty(s, taken);
        }
    }
    bt_player_update_petrol(s);
    bt_puddle_bonus_update(s);
}
