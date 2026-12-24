#include <vector>
static std::vector<int> health_losses;
#define BT_PLAYER_HIT_OBSERVER(state, value) health_losses.push_back((int)(value))
#include "../ocean/brotato/brotato_core.h"
#include <cassert>
#include <cstdio>
#include <cstring>

static BtState s;

static void reset() {
    bt_core_init(&s, 1, 0, 1, bt_character_id_from_name("character_demon"), BT_WEAPON_NONE);
}

static void test_player_damage() {
    reset();
    // combat_formulas.gd _player(39, -3, 52, 70, 0, 0, 137, 0, 1, 20, 447030, 0)
    s.p_armor = -3;
    assert(bt_player_damage_value(&s, 39, 0, 1).value == 45);
    // player.gd:529-545,583-586
    s.p_armor = 15;
    s.hp = s.p_max_hp = 100;
    s.scalar_effect[BT_ISTR_DIE_IN_ONE_HIT] = 1;
    s.hit_prot = 1;
    float reward = 0;
    health_losses.clear();
    assert(bt_player_damage(&s, 8, 0, -1, &reward) == 0);
    assert(s.hp == 100 && s.hit_prot == 0);
    assert(health_losses.empty());
    assert(bt_player_damage(&s, 8, 1, -1, &reward) == 4);
    assert(bt_player_dead(&s) && s.iframe == 0);
    // player.gd:538、583–586，首次扣血已经致死时，第二次信号没有生命损失。
    assert(health_losses == std::vector<int>({4, 96}));
    s.hp = 4;
    health_losses.clear();
    assert(bt_player_damage(&s, 8, 0, -1, &reward) == 4);
    assert(health_losses == std::vector<int>({4}));

    // player.gd:1000-1006,326-335
    reset();
    s.scalar_effect[BT_ISTR_LOSE_HP_PER_SECOND] = 3;
    s.p_armor = 100;
    s.hp = 10;
    s.hit_prot = 1;
    s.iframe = 2;
    s.tick_in_wave = 58;
    assert(bt_scalar_lose_hp_tick(&s) == 0 && s.hit_prot == 0);
    s.tick_in_wave = 118;
    assert(bt_scalar_lose_hp_tick(&s) == 3 && s.hp == 7);
}

static void test_critical_and_burn_damage() {
    reset();
    int kind = 0;
    while (kind < BT_NKINDS && !strstr(BT_KIND_SCENE[kind], "/baby_alien.tscn")) ++kind;
    assert(kind < BT_NKINDS);
    bt_apply_item(&s, BT_ITEM_IDX_GREEK_FIRE);
    bt_apply_item(&s, BT_ITEM_IDX_SNAKE);
    for (int i = 0; i < 3; ++i) {
        assert(bt_spawn_kind(&s, kind, i == 2 ? 600 : i * 40, 0));
        s.ehp[i] = s.emax[i] = 109;
    }
    // combat_formulas.gd _enemy(90, 46, 50, 0, 60, 1, 115, 1, 1, 32, 0, 0, 0, 0, 60)
    s.ehitfx.total[0] = 32;
    assert(bt_enemy_hit_value(&s, 0, 90, 1, 1.15f, 46, nullptr) == 90);
    s.ehitfx.total[0] = 0;
    bt_apply_item(&s, BT_ITEM_IDX_GIANT_BELT);
    // enemy.gd:421-440, giant_belt_effect_1.tres:9, greek_fire_effect_0.tres:9
    bt_apply_enemy_burn(&s, 0, 3, 3);
    int killed = 0;
    float hit = bt_enemy_take_hit(&s, 0, 2, 1, 2, 0, 0, 0, 0, 0, 0, 0, &killed, nullptr, 1);
    assert(hit == 14 && s.ehp[0] == 95);
    float reward = 0;
    for (int i = 0; i < 30; ++i) bt_burn_tick(&s, &reward);
    assert(s.ehp[0] == 83);
    // burning_particles.gd:43-51, unit_burning_particles.tscn:48
    assert(s.eburn_spread[0] == 0 && s.eburn[1] > 0 && s.eburn[2] == 0);
    assert(s.eburndmg[1] == 3);

    // sickle_effect_0.tres:9-14, unit.gd:557-560
    unsigned short row = bt_weapon_effect_row(BT_WEAPON_IDX_WEAPON_SICKLE_1, 0);
    s.emax[0] = 100000;
    s.ehp[0] = 30000;
    assert(bt_wfx_hit_bonus_pct(&s, 0, &row, 1, 0, 0) == 20);
    ++s.ehp[0];
    assert(bt_wfx_hit_bonus_pct(&s, 0, &row, 1, 0, 0) == 0);
}

static void test_consumable_remainder() {
    reset();
    // combat_formulas.gd _healing(1, 100, 1, 0, 3, 0, 50)
    s.hp = 1;
    s.p_max_hp = 50;
    s.scalar_effect[BT_ISTR_CONSUMABLE_HEAL_PERCENT] = 50;
    assert(bt_scalar_consumable_heal(&s, 3) == 4);
    assert(bt_scalar_consumable_heal(&s, 3) == 5);
    assert(s.hp == 10);
}

static void test_harvest_growth() {
    reset();
    // combat_formulas.gd _economy(19, -54, 164, 100, 83, 2, 900, 9, 20)
    s.wave = 20;
    s.scalar_effect[BT_ISTR_HARVESTING_GROWTH] = 9;
    s.stat_raw[12] = 900;
    bt_core_stat_sync(&s);
    bt_progress_harvest_timer(&s);
    assert(s.harvest == 1027);
}

int main() {
    test_player_damage();
    test_critical_and_burn_damage();
    test_consumable_remainder();
    test_harvest_growth();
    puts("PASS");
}
