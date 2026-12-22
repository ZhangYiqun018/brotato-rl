#include "../ocean/brotato/brotato_core.h"
#define BT_RNG_JUMP_HAVE_CORE_STATS 1
#include "../ocean/brotato/brotato_rng_jump.h"
#include <cassert>
#include <cstring>

static BtState state;

static void start(int wave) {
    bt_core_init_rng(&state, 101, 0, 1, BT_CHARACTER_DEMON, BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1, 0);
    state.difficulty = 6;
    state.endless = 1;
    state.invulnerable = 1;
    state.start_wave = wave;
    state.rng_ready = 0;
    bt_core_reset(&state);
}

static int kind(const char* id) {
    for (int i = 0; i < BT_NKINDS; ++i)
        if (std::strcmp(BT_KIND_NAME[i], id) == 0) return i;
    return -1;
}

static void volley(const char* name, int phase, int count) {
    start(17);
    int k = kind(name);
    assert(k >= 0);
    int slot = bt_reserve_slot(&state);
    bt_spawn_kind_at(&state, slot, k, 400, 400, 0);
    const BtAttack* attack = phase < 0 ? &BT_ATTACKS[k] : &BT_ATTACK_STATES[k][phase].atk;
    bt_fire_shot(&state, slot, *attack, 1, 0);
    assert(state.pr_cre_next == (unsigned)count);
    assert(state.pr_dropped == 0);
    // colossus.tscn:74–104，shooting_attack_behavior.gd:109–239。首发跳过位置随机化。
    if (count == 50)
        assert(bt_rngcount_enemy_fire(attack, 0, 0) == 3u * (3 + 3*49 + 3*50));
}

static void overlapping_shot(unsigned seed, int expected) {
    start(16);
    int target = bt_reserve_slot(&state);
    bt_spawn_kind_at(&state, target, kind("helmet_alien"), 400, 400, 0);
    int fly = bt_reserve_slot(&state);
    bt_spawn_kind_at(&state, fly, kind("horned_fly"), 400, 400, 0);
    float hp = state.ehp[fly];
    BtWProjArgs shot = {};
    shot.x = 400;
    shot.y = 380;
    shot.max_range = 500;
    shot.speed = 600;
    shot.rad = 15;
    shot.dmg = 2;
    shot.src_weapon_id = BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1;
    shot.shape = BT_SHAPE_CIRCLE;
    int i = bt_wproj_spawn(&state, shot);
    assert(i >= 0 && state.hitq.n == 2);
    bt_rng_seed(&state.rng, seed);
    float reward = 0;
    bt_wproj_flush_hits(&state, &reward);
    assert(!state.wproj.p[i].alive);
    assert(state.ehp[fly] == hp);
    assert(state.pr_cre_next == (unsigned)expected);
}

static void tree_drops() {
    start(20);
    int tree = -1;
    for (int j = 0; j < BT_NNEUTRALS; ++j)
        if (!std::strcmp(BT_NEUTRAL_SCENE[j], "res://entities/units/neutral/tree.tscn")) tree = j;
    assert(tree >= 0);
    // Godot v1.2.0.7，tests/oracle/endless_crates.gd，每组独立重置 16384 个种子。
    const int samples[][4] = {
        {20, 0, 3228, 13156}, {20, 1, 1626, 14758},
        {21, 0, 3216, 12848}, {21, 1, 1536, 14532},
        {25, 0, 2491, 10125}, {25, 1, 1254, 11331},
        {30, 0, 1538, 6258}, {30, 1, 804, 7003}
    };
    for (auto& row : samples) {
        int crates = 0, fruit = 0;
        state.wave = row[0];
        const auto* stats = &BT_NEUTRALS[tree];
        double chance = bt_loot_item_chance(&state, stats, row[1], state.wave);
        for (int i = 0; i < 16384; ++i) {
            int seed = state.wave * 100000 + row[1] * 20000 + i;
            bt_rng_seed(&state.rng, seed);
            bt_rng_seed(&state.utils_rng, seed);
            int item = bt_loot_roll_consumable(&state, stats, chance, 0, state.wave);
            crates += item == BT_CONS_ITEM_BOX;
            fruit += item == BT_CONS_FRUIT;
        }
        assert(crates == row[2] && fruit == row[3]);
    }
}

static void fire_body_entry() {
    // fire_puddle.tscn:43–49、fire_puddle.gd:35–45,84–94、chaser.tscn:8,22–24。
    bt_core_init(&state, 603, 0, 1, BT_CHARACTER_ARSONIST, BT_WEAPON_NONE);
    bt_item_fire_puddle_spawn(&state, 500, 500, state.character_fire_puddle_burning, 1, 1);
    for (int i = 0; i < 12; ++i) bt_item_fire_puddle_step(&state);
    int k = kind("chaser");
    for (int i = 0; i < 4; ++i) {
        int offset = i % 2 + (i < 2 ? 59 : 47);
        bt_spawn_kind_at(&state, i, k, 500 + (i < 2 ? offset : 0), 499 + (i >= 2 ? offset : 0), 0);
    }
    bt_item_fire_puddle_step(&state);
    assert(state.eburn[0] > 0 && state.eburn[1] == 0);
    assert(state.eburn[2] > 0 && state.eburn[3] == 0);
    bt_item_fire_puddle_reset(&state);
    bt_item_fire_puddle_spawn(&state, 510, 500, state.character_fire_puddle_burning, 1, 1);
    bt_item_fire_puddle_step(&state);
    assert(state.eburn[1] == 0);
    for (int i = 1; i < 12; ++i) bt_item_fire_puddle_step(&state);
    assert(state.eburn[1] > 0);
}

static void charge_puddle(int evolution, int type) {
    bt_core_init_rng(&state, 101, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE, 0);
    state.invulnerable = 1;
    state.n_live_groups = 0;
    assert(bt_spawn_kind_src(&state, kind("charger"), state.px + 150, state.py, -1, -1, evolution));
    float obs[BT_OBS_SIZE], reward, terminal;
    // charging_attack_behavior.gd:73–76,150–154，enemy.gd:480–489。
    for (int frame = 0; frame < 240; ++frame) {
        bool due = state.echarge[0] > 0 && (state.e_chg_frames[0] + 1) % 30 == 0;
        bt_core_step(&state, BT_ACT_HOLD, obs, &reward, &terminal);
        assert(!terminal);
        if (!due) {
            assert(!state.pud_state[0][0] && !state.pud_state[1][0]);
            continue;
        }
        assert(state.pud_state[type][0] && !state.pud_state[1-type][0]);
        if (type == BT_PUDDLE_ACID) {
            // acid_puddle.gd:37–45、player.gd:1368–1388 通过身体碰撞直接扣血。
            state.px = state.pud_x[type][0];
            state.py = state.pud_y[type][0] - BT_PLAYER_BODY_Y;
            float hp = state.hp;
            bt_puddle_step(&state, &reward);
            assert(state.hp == hp - 1);
        }
        return;
    }
    assert(false && "冲刺未在 30 帧边界触发");
}

static void invoker_phase() {
    start(20);
    state.n_live_groups = state.n_group_repeats = state.n_births = 0;
    state.n_pend_enemy = state.n_pend_boss = state.n_pend_tree = state.n_pend_summons = 0;
    state.wpn_count = state.constant_projectile = 0;
    int k = kind("invoker");
    int j = bt_reserve_slot(&state);
    bt_spawn_kind_at(&state, j, k, 1324, 768, 0);
    float obs[BT_OBS_SIZE], reward, terminal;
    bt_core_step(&state, BT_ACT_HOLD, obs, &reward, &terminal);
    state.eatk[j] = 1;
    // Godot 3.7-dev1，种子 101 的 Invoker 在第 165 帧开始蓄力，第 188 帧发射。
    for (int tick = 0; tick <= 23; ++tick) {
        if (tick == 8) bt_enemy_enter_state(&state, j, k, 0);
        bt_core_step(&state, BT_ACT_HOLD, obs, &reward, &terminal);
        assert(!terminal);
        // enemy.gd:309–310，invoker.tscn:98–105，阶段切换保留动画，发射由新行为决定。
        assert(state.pr_cre_next == (tick == 23 ? 30u : 0u));
    }
    assert(BT_ATTACK_STATES[kind("predator")][0].atk.shoot_at_f == 48);
}

static int victim(unsigned seed, int ordered) {
    start(9);
    state.seed = seed;
    state.order_hurts = ordered;
    int first = bt_reserve_slot(&state);
    bt_spawn_kind_at(&state, first, kind("chaser"), 400, 400, 0);
    int second = bt_reserve_slot(&state);
    bt_spawn_kind_at(&state, second, kind("chaser"), 400, 400, 0);
    float hp = state.ehp[first];
    BtWProjArgs shot = {};
    shot.x = 400;
    shot.y = 380;
    shot.max_range = 500;
    shot.speed = 600;
    shot.rad = 15;
    shot.dmg = 2;
    shot.src_weapon_id = BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1;
    shot.shape = BT_SHAPE_CIRCLE;
    assert(bt_wproj_spawn(&state, shot) >= 0 && state.hitq.n == 2);
    float reward = 0;
    bt_wproj_flush_hits(&state, &reward);
    // unit.gd:676–678，player_projectile.gd:107–113，零穿透弹仅伤害首个受击者。
    assert((state.ehp[first] < hp) != (state.ehp[second] < hp));
    return state.ehp[first] < hp ? 1 : 2;
}

int main() {
    invoker_phase();
    // gargoyle.tscn:109、invoker.tscn:105、colossus.tscn:79。
    volley("gargoyle", 0, 25);
    volley("invoker", 0, 30);
    volley("colossus", -1, 50);
    // horned_fly.gd:6–11，horned_fly.tscn:32,83。首个 randf 分别小于和大于 0.5。
    overlapping_shot(1, 2);
    overlapping_shot(2, 0);
    tree_drops();
    fire_body_entry();
    charge_puddle(BT_EVO_MUTANT, BT_PUDDLE_ACID);
    charge_puddle(BT_EVO_MECA, BT_PUDDLE_PETROL);
    int winners = 0;
    for (unsigned seed = 1; seed <= 32; ++seed) {
        assert(victim(seed, 1) == 1);
        int selected = victim(seed, 0);
        assert(victim(seed, 0) == selected);
        winners |= selected;
    }
    assert(winners == 3);
}
