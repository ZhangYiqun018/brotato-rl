#include "../ocean/brotato/brotato_core.h"
#include <cassert>
#include <cstring>

static BtState s;

static void reset() {
    bt_core_init(&s, 4711, 0, 1, BT_CHARACTER_DEMON, BT_WEAPON_NONE);
}

static int baby() {
    for (int i = 0; i < BT_NKINDS; ++i)
        if (strstr(BT_KIND_SCENE[i], "/baby_alien.tscn")) return i;
    assert(false);
    return -1;
}

static int spawn(int op) {
    for (int row = 0; row < BT_NITEM_EFF_ROWS; ++row) {
        if (BT_ITEM_EFF_ROWS[row].opcode != op) continue;
        int p = bt_spawn_summon_row(&s, row, 800, 800, !bt_eff_is_pet_class(op), 0, 0, 0, 0);
        assert(p >= 0);
        return p;
    }
    assert(false);
    return -1;
}

static void test_burn_entry_order() {
    reset();
    bt_apply_item(&s, BT_ITEM_IDX_SNAKE);
    bt_apply_item(&s, BT_ITEM_IDX_SNAKE);
    // burning_particles.gd:43-51,89-95 按 body_entered 追加顺序选择。仿真以 e_act 表示同帧入区顺序。
    bt_spawn_kind_at(&s, 0, baby(), 800, 800, 0);
    bt_spawn_kind_at(&s, 3, baby(), 820, 800, 0);
    bt_spawn_kind_at(&s, 2, baby(), 900, 800, 0);
    bt_spawn_kind_at(&s, 1, baby(), 810, 800, 0);
    bt_apply_enemy_burn(&s, 0, 7, 3);
    bt_apply_enemy_burn(&s, 3, 2, 1);
    s.eburn_spread[3] = 0;
    auto before = s.rng;
    bt_combat_audio_enemy_burn_apply(&s, baby(), 0);
    auto after_sound = s.rng.state;
    s.rng = before;
    bt_burn_spread(&s);
    assert(s.rng.state == after_sound && s.eburndmg[3] == 2);
    assert(s.eburn_spread[0] == 0 && s.eburn_spread[2] == 1);
    assert(s.eburndmg[2] == 7 && s.eburn[1] == 0);
    bt_burn_spread(&s);
    assert(s.eburndmg[1] == 7 && s.eburn_spread[1] == 0);
}

static void test_builder_volley() {
    // builder_turret.gd:92-101,139-148, weapon_service.gd:94-99, summons.gd profiles 5,6,8.
    const int ranges[] = {29, 30, 149, 150, 299, 300};
    const int levels[] = {0, 1, 1, 2, 2, 3};
    for (int i = 0; i < 6; ++i) {
        reset();
        s.scalar_effect[BT_ISTR_STRUCTURE_RANGE] = ranges[i];
        s.scalar_effect[BT_ISTR_PROJECTILES] = 2;
        int p = spawn(BT_ITEMEFF_BUILDER_TURRET);
        assert(s.pet_nproj[p] == 3 + levels[i]);
        assert(s.pet_range[p] == 300 + ranges[i]);
        assert(bt_spawn_kind(&s, baby(), 930, 800));
        float obs[BT_OBS_SIZE], reward, terminal;
        bt_core_step(&s, 0, obs, &reward, &terminal);
        int shots = 0;
        for (int j = 0; j < s.pr_used; ++j)
            shots += s.pralive[j] && s.pr_summon[j] == p + 1;
        assert(shots == 3 + levels[i]);
    }
}

static void test_pet_targets_and_speed() {
    reset();
    // closest_non_burning_enemy_target_behavior.gd:41-63, pet.gd:53-58, summons.gd profile 5.
    s.stat_raw[3] = 15;
    bt_core_stat_sync(&s);
    int p = spawn(BT_ITEMEFF_BLAZEMANDER);
    auto& a = BT_PET_AI[bt_pet_ai_index_row(s.pet_opcode[p], s.pet_row[p])];
    assert(bt_pet_speed(&s, p, &a) == 459);
    assert(bt_spawn_kind(&s, baby(), 850, 800));
    assert(bt_spawn_kind(&s, baby(), 1000, 800));
    unsigned char claim[BT_MAX] = {};
    bt_apply_enemy_burn(&s, 0, 1, 3);
    assert(bt_pet_pick_enemy(&s, &a, p, 800, 800, claim) == 1);
    claim[1] = 0;
    bt_apply_enemy_burn(&s, 1, 1, 3);
    assert(bt_pet_pick_enemy(&s, &a, p, 800, 800, claim) == 0);
}

static void test_ratzilla_target() {
    reset();
    // closest_enemy_target_behavior.gd:39-43,70-84,105-123，ratzilla.tscn:224-225,337-346。
    int p = spawn(BT_ITEMEFF_RATZILLA);
    assert(bt_spawn_kind(&s, baby(), 1600, 800));
    bt_step_pet_motion(&s);
    assert(s.pet_melee_tgt[p] == 0);
    ++s.ticks;
    assert(bt_spawn_kind(&s, baby(), 1200, 800));
    bt_step_pet_motion(&s);
    assert(s.pet_melee_tgt[p] == 1);
    ++s.ticks;
    assert(bt_spawn_kind(&s, baby(), 850, 800));
    bt_step_pet_motion(&s);
    assert(s.pet_melee_tgt[p] == 1);
    bt_enemy_set_alive(&s, 1, 0);
    bt_step_pet_motion(&s);
    assert(s.pet_melee_tgt[p] == 2);
}

static void test_turret_animation() {
    // turret_shoot_animation.tres:5,37–41，turret_effect_1.tres:25，turret.gd:35–43,154–158。
    reset();
    s.n_live_groups = 0;
    int p = bt_spawn_summon_row(&s, BT_ITEM_EFF_ROW_TREE_TURRET, 800, 800, 1, 0, 0, 0, 0);
    assert(p >= 0);
    float obs[BT_OBS_SIZE], reward, terminal;
    bt_core_step(&s, 0, obs, &reward, &terminal);
    assert(s.pet_lm_timer[p] == 0 && s.pr_cre_next == 0);
    assert(bt_spawn_kind(&s, baby(), 950, 800));
    for (int frame = 1; frame <= 18; ++frame) {
        bt_core_step(&s, 0, obs, &reward, &terminal);
        assert(s.pr_cre_next == (frame >= 12 ? 1u : 0u));
        if (frame < 18) assert(s.pet_timer[p] <= 0);
    }
    // turret_stats.tres:16，turret.gd:121–128。
    assert(s.pet_timer[p] * 60 >= 32 * 0.7f && s.pet_timer[p] * 60 <= 32 * 1.3f);
}

static void test_pet_secondary_attacks() {
    reset();
    // blazemander.gd:120-145, blazemander_ranged_weapon_stats.tres:13.
    int p = spawn(BT_ITEMEFF_BLAZEMANDER);
    s.pet_melee_cd[p] = 0;
    assert(bt_blazemander_attack(&s, p) && s.pr_used == 0);
    assert(bt_spawn_kind(&s, baby(), 830, 800));
    assert(bt_blazemander_attack(&s, p) && s.pr_used == 6);
    assert(s.pet_melee_cd[p] == 240);
    assert(!bt_blazemander_attack(&s, p) && s.pr_used == 6);

    reset();
    // bonk_dog.gd:114-148, bonk_dog.tscn:799-800, bonk_dog_explosion_stats.tres:7.
    p = spawn(BT_ITEMEFF_BONK_DOG);
    s.pet_melee_cd[p] = 0;
    assert(bt_spawn_kind(&s, baby(), 840, 820));
    assert(bt_bonk_attack(&s, p) && !s.pet_melee[p] && s.pet_melee_cd[p] == 120);
    assert(bt_spawn_kind(&s, baby(), 900, 800));
    assert(bt_spawn_kind(&s, baby(), 1050, 800));
    s.emax[2] = 1000;
    s.pet_melee_cd[p] = 0;
    assert(bt_bonk_attack(&s, p));
    for (int i = 0; i < 29; ++i) assert(bt_bonk_attack(&s, p));
    assert(!s.expl.n_spawned);
    assert(bt_bonk_attack(&s, p) && s.expl.n_spawned == 1);
    assert(s.pet_melee_cd[p] == 300 && s.pet_x[p] == 1050);
}

int main() {
    test_pet_secondary_attacks();
    test_turret_animation();
    test_burn_entry_order();
    test_builder_volley();
    test_pet_targets_and_speed();
    test_ratzilla_target();
}
