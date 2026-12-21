#include "../ocean/brotato/brotato_core.h"
#include <cassert>
#include <cstdio>

static BtState s;

static void reset(int character) {
    bt_core_init(&s, 1, 0, 1, character, BT_WEAPON_NONE);
}

static BtPlayerWeaponStats resolve(const char* id) {
    BtPlayerWeaponStats stats;
    bt_weapon_stats_resolve(&s, bt_weapon_id_from_name(id), 0, 0, &stats);
    return stats;
}

static void test_item_effects() {
    // swap_max_min_stat_effect.gd:65-90 and item_apply.gd, Bull.
    reset(BT_CHARACTER_BULL);
    bt_core_stat_add(&s, 3, -5);
    bt_apply_item(&s, BT_ITEM_IDX_AXOLOTL);
    assert(bt_core_stat_read(&s, 0) == 10);
    assert(bt_core_stat_read(&s, 2) == 30);
    assert(bt_core_stat_read(&s, 3) == -5);

    // temp_stats.gd:35-39 and swap_max_min_stat_effect.gd:25-49.
    reset(BT_CHARACTER_BULL);
    bt_core_stat_add(&s, 2, -10);
    bt_core_stat_add_temp(&s, 1, 1);
    bt_apply_item(&s, BT_ITEM_IDX_AXOLOTL);
    assert(bt_core_stat_read(&s, 1) == 30 && s.stat_raw[1] == 19);
    assert(bt_core_stat_read(&s, 0) == 24);

    // coil_effect_0.tres:9, coil_effect_1.tres:9-15, linked_stats.gd:66-78.
    reset(BT_CHARACTER_WELL_ROUNDED);
    bt_apply_item(&s, BT_ITEM_IDX_COIL);
    assert(bt_core_stat_read(&s, 5) == 5);
    bt_apply_item(&s, BT_ITEM_IDX_COIL);
    assert(bt_core_stat_read(&s, 5) == 20);

    // null_effect.gd:10-11 and item_apply.gd, builder_turret_2.
    reset(BT_CHARACTER_WELL_ROUNDED);
    bt_apply_item(&s, BT_ITEM_IDX_BUILDER_TURRET_2);
    assert(s.n_summon_fx == 1);
    assert(s.scalar_effect[BT_ISTR_PROJECTILES] == 0);
    assert(resolve("weapon_pistol_1").nb_projectiles == 1);
}

static void test_penguin() {
    // penguin_effect_{0,1}.tres:9-11 and player.gd:1103-1109.
    reset(BT_CHARACTER_WELL_ROUNDED);
    bt_apply_item(&s, BT_ITEM_IDX_PENGUIN);
    assert(s.stat_raw[1] == 1 && s.temp_stat[1] == 0);
    s.conkind[0] = BT_CONS_FRUIT;
    s.hp = s.p_max_hp - 1;
    bt_loot_consumable_take(&s, 0);
    assert(s.temp_stat[1] == 0);
    s.hp = s.p_max_hp;
    bt_loot_consumable_take(&s, 0);
    assert(s.temp_stat[1] == 1);
    s.end_wave_active = 1;
    bt_loot_consumable_take(&s, 0);
    assert(s.temp_stat[1] == 1 && s.stat_raw[1] == 1);
}

static void test_weapon_modifiers() {
    // weapon_oracle.gd catalogue, Brawler and mid. weapon_service.gd:236-247.
    reset(BT_CHARACTER_BRAWLER);
    assert(resolve("weapon_cestus_2").cooldown == 28);
    assert(resolve("weapon_pistol_1").cooldown == 60);
    reset(BT_CHARACTER_WELL_ROUNDED);
    auto shotgun = resolve("weapon_combat_shotgun_2");
    assert(bt_fabsf(shotgun.cooldown * shotgun.additional_cd_multiplier - 109) < 1e-4f);
    bt_core_stat_add(&s, 15, 35);
    auto chain = resolve("weapon_chain_gun_4");
    assert(chain.cooldown == 2 && chain.additional_cd_multiplier == 44);
    assert(resolve("weapon_pistol_1").additional_cd_multiplier == -1);
}

static void test_projectile_rectangles() {
    // weapon_oracle.gd projectile geometry and particle_accelerator_projectile.gd:14-23.
    const char* ids[] = {"weapon_blowgun_1", "weapon_particle_accelerator_3"};
    for (int beam = 0; beam <= 1; ++beam) {
        int id = bt_weapon_id_from_name(ids[beam]);
        bt_core_init(&s, 1, 0, 1, BT_CHARACTER_WELL_ROUNDED, id);
        auto stats = resolve(ids[beam]);
        bt_ranged_shoot(&s, 0, 1, id, &stats, 0);
        const auto& p = s.wproj.p[0];
        assert(p.alive && p.shape == BT_WPROJ_RECT);
        float hx = beam ? 100.0f + stats.max_range / 2.0f : 42.0f;
        float hy = beam ? 22.5f : 10.0f;
        assert(p.rad == hx && p.offx == (beam ? hx : -5.0f));
        const auto* body = bt_kgeom(&s, 0);
        float x = s.ex[0] + body->hurt_x, y = s.ey[0] + body->hurt_y;
        assert(bt_wproj_overlaps(&s, 0, 0, x + hx - 1, y));
        assert(!bt_wproj_overlaps(&s, 0, 0, x, y + hy + body->hurt_radius + 1));
    }
}

int main() {
    test_item_effects();
    test_penguin();
    test_weapon_modifiers();
    test_projectile_rectangles();
    puts("PASS");
}
