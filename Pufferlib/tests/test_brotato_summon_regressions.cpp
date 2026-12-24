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

static int burn_first_recipient(bool reverse) {
    reset();
    bt_apply_item(&s, BT_ITEM_IDX_SNAKE);
    bt_apply_item(&s, BT_ITEM_IDX_SNAKE);
    // burning_particles.gd:43–51，同帧有多个候选时只传播一次，跳过已经燃烧的对象。
    bt_spawn_kind_at(&s, 0, baby(), 800, 800, 0);
    bt_spawn_kind_at(&s, 3, baby(), 820, 800, 0);
    bt_spawn_kind_at(&s, 2, baby(), 900, 800, 0);
    bt_spawn_kind_at(&s, 1, baby(), 810, 800, 0);
    if (reverse) {
        auto order = s.e_act[1];
        s.e_act[1] = s.e_act[2];
        s.e_act[2] = order;
    }
    bt_apply_enemy_burn(&s, 0, 7, 3);
    bt_apply_enemy_burn(&s, 3, 2, 1);
    s.eburn_spread[3] = 0;
    auto before = s.rng;
    bt_combat_audio_enemy_burn_apply(&s, baby(), 0);
    auto after_sound = s.rng.state;
    s.rng = before;
    bt_burn_spread(&s);
    assert(s.rng.state == after_sound && s.eburndmg[3] == 2);
    int first = s.eburn[1] > 0 ? 1 : 2;
    int second = 3 - first;
    assert(s.eburn_spread[0] == 0 && s.eburn_spread[first] == 1);
    assert(s.eburndmg[first] == 7 && s.eburn[second] == 0);
    bt_burn_spread(&s);
    assert(s.eburndmg[second] == 7 && s.eburn_spread[second] == 0);
    return first;
}

static void test_burn_death_animation() {
    // entity.tscn:134–141，entity.gd:71–80，unit.gd:908–923。
    reset();
    bt_spawn_kind_at(&s, 0, baby(), 800, 800, 0);
    bt_apply_enemy_burn(&s, 0, 7, 3);
    // unit.tscn:51–52、unit.gd:790–814。再次点燃不重启 0.5 秒的周期。
    float reward = 0;
    for (int i = 0; i < 29; ++i) bt_burn_tick(&s, &reward);
    bt_apply_enemy_burn(&s, 0, 7, 3);
    assert(s.eburn[0] == 61);
    bt_queue_kill(&s, 0);
    bt_drain_kill_q(&s);
    assert(!s.ealive[0] && s.edying[0]);
    for (int i = 1; i < 15; ++i) {
        assert(bt_wfx_burning_enemies(&s) == 1);
        bt_enemy_dying_step(&s);
    }
    assert(s.edying[0] && bt_wfx_burning_enemies(&s) == 0);
}

static void test_melee_target_death() {
    // Godot 3.7-dev1，Knight 种子 806，第 206 帧失去目标，206–216 帧角度保持不变。
    bt_core_init(&s, 806, 0, 1, BT_CHARACTER_KNIGHT, BT_WEAPON_IDX_WEAPON_HAMMER_2);
    bt_spawn_kind_at(&s, 0, baby(), 800, 800, 0);
    s.wpn_melee_shooting[0] = 1;
    s.wpn_target[0] = 0;
    s.wpn_target_uid[0] = bt_object_uid(&s, 0);
    bt_melee_reaim_frame(&s);
    assert(s.wpn_target_uid[0]);
    float angle = s.wpn_melee_rot[0];
    assert(bt_melee_queue_hit(&s, 0, bt_object_uid(&s, 0)));
    ++s.ticks;
    bt_queue_kill(&s, 0);
    // unit.gd:676–678，待死亡目标不会触发后续近战命中的暴击判定。
    auto rng = s.rng.state;
    bt_melee_mhit_drain(&s);
    assert(s.mhit_n == 0 && s.rng.state == rng);
    bt_drain_kill_q(&s);
    s.ey[0] += 150;
    bt_melee_reaim_frame(&s);
    assert(s.edying[0] && !s.wpn_target_uid[0] && s.wpn_melee_rot[0] == angle);
}

static void test_romantic_contact() {
    // romantic_effect_0.tres:7–15，charm_enemy_effect_behavior.gd:36–69，unit.gd:754–755。
    bt_core_init(&s, 803, 0, 1, BT_CHARACTER_ROMANTIC, BT_WEAPON_IDX_WEAPON_SMG_1);
    bt_core_stat_add(&s, 0, 200.0f);
    bt_spawn_kind_at(&s, 0, baby(), 800, 800, 0);
    bt_spawn_kind_at(&s, 1, baby(), 800, 800, 0);
    s.emax[0] = s.emax[1] = s.ehp[1] = 100;
    s.ehp[0] = 25;
    bt_wfx_charm_on_hit(&s, 0, nullptr, 0);
    assert(!s.e_charmed[0]);
    s.ehp[0] = 24;
    bt_wfx_charm_on_hit(&s, 0, nullptr, 0);
    assert(s.e_charmed[0] && s.charm_count[0] == 1);
    // weapon.tscn:39–42，魅惑后的碰撞层是 PETS_BIT，不在武器的范围掩码中。
    unsigned short target;
    float distance;
    s.e_hold_tick[0] = s.e_hold_tick[1] = -1;
    assert(bt_ranged_pick_target(&s, 750, 800, 0, 400, &target, &distance) && target == 1);
    assert(bt_melee_pick_target(&s, 750, 800, 0, 400, &target, &distance) && target == 1);
    float reward = 0;
    bt_charm_contact_step(&s, &reward);
    float hp = s.ehp[1];
    assert(hp < 100);
    s.e_charm_timer[0] -= 2 * BT_DT;
    bt_charm_contact_step(&s, &reward);
    assert(s.ehp[1] == hp && reward == 0 && s.ep_rew_kill == 0);
    s.rew.kill = 0.375f;
    s.ehp[1] = 1;
    s.ehx[1] = 1100;
    bt_charm_contact_step(&s, &reward);
    assert(s.ehp[1] == 0 && reward == 0.375f && s.ep_rew_kill == 0.375f);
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
        // builder_turret.tscn:19，turret_shoot_animation.tres:37–41，0.2 秒出弹。
        for (int frame = 1; frame < 12; ++frame) {
            bt_core_step(&s, 0, obs, &reward, &terminal);
            assert(s.pr_cre_next == 0);
        }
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
    // Godot 3.7-dev1，六个物体保持 RID，改变入树顺序后连续 12 次启用区域，回调顺序一致。
    assert(burn_first_recipient(false) == burn_first_recipient(true));
    test_burn_death_animation();
    test_melee_target_death();
    test_romantic_contact();
    test_builder_volley();
    test_pet_targets_and_speed();
    test_ratzilla_target();
}
