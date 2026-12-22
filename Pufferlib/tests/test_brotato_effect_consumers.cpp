#include "../ocean/brotato/brotato_core.h"
#include <cassert>
#include <cmath>
#include <cstdio>

static BtState s;

static void reset() {
    bt_core_init(&s, 8375u, 0, 1, BT_CHARACTER_WELL_ROUNDED, BT_CHARACTER_NO_WEAPON);
}

static void fossils() {
    // fossil_left_arm_effect_0/2/3.tres:9, fossil_tooth_effect_0.tres:9, linked_stats.gd:67-77
    reset();
    // fossil_*_effect_2.tres:16-24, linked_stats.gd:67-77
    const struct { unsigned short item; int stat, gain; } parts[] = {
        {BT_ITEM_IDX_FOSSIL_LEFT_ARM, 2, 1}, {BT_ITEM_IDX_FOSSIL_RIGHT_ARM, 0, 2},
        {BT_ITEM_IDX_FOSSIL_LEFT_LEG, 3, 3}, {BT_ITEM_IDX_FOSSIL_RIGHT_LEG, 18, 10},
        {BT_ITEM_IDX_FOSSIL_TAIL, 12, 3}, {BT_ITEM_IDX_FOSSIL_SKULL, 5, 4},
        {BT_ITEM_IDX_FOSSIL_SPINE, 1, 2}, {BT_ITEM_IDX_FOSSIL_JAW, 17, 1},
    };
    for (auto part : parts) {
        reset();
        bt_apply_item(&s, part.item);
        bt_recompute_links(&s);
        float before = s.link_stat[part.stat];
        assert(before == part.gain);
        bt_apply_item(&s, BT_ITEM_IDX_FOSSIL_TOOTH);
        bt_recompute_links(&s);
        assert(s.link_stat[part.stat] == before + part.gain);
    }
    reset();
    float armor = bt_core_stat_read(&s, 2);
    bt_apply_item(&s, BT_ITEM_IDX_FOSSIL_TOOTH);
    bt_recompute_links(&s);
    assert(bt_core_stat_read(&s, 2) == armor);
    bt_apply_item(&s, BT_ITEM_IDX_FOSSIL_LEFT_ARM);
    bt_recompute_links(&s);
    assert(bt_core_stat_read(&s, 2) == armor + 2 + 2);
    // dlc_1_data.gd:264-269
    s.curse_apply = 1;
    bt_apply_item(&s, BT_ITEM_IDX_FOSSIL_TOOTH);
    bt_recompute_links(&s);
    assert(bt_core_stat_read(&s, 2) == armor + 2 + 4);
}

static void raptor_eye() {
    // pistol_stats.tres:16, raptor_eye_effect_0.tres:9, weapon_service.gd:267-270
    reset();
    BtPlayerWeaponStats stats;
    bt_weapon_stats_resolve(&s, BT_WEAPON_IDX_WEAPON_PISTOL_1, 0, 0.0f, &stats);
    assert(stats.crit_damage == 2.0f);
    bt_apply_item(&s, BT_ITEM_IDX_RAPTOR_EYE);
    bt_weapon_stats_resolve(&s, BT_WEAPON_IDX_WEAPON_PISTOL_1, 0, 0.0f, &stats);
    assert(stats.crit_damage == 2.5f);
}

static void failsafe(bool equip, int gold, int damage, int remaining, bool dead) {
    // player.gd:494-503,536-537,631
    reset();
    if (equip) bt_apply_item(&s, BT_ITEM_IDX_FAILSAFE_CORE);
    s.hp = 3;
    s.materials = (float)gold;
    s.p_armor = 0;
    float reward = 0;
    bt_player_damage(&s, (float)damage, 0, -1, &reward);
    assert(s.hp == 0 && s.materials == remaining);
    float obs[BT_OBS_SIZE], terminal = 0;
    bt_core_step(&s, 0, obs, &reward, &terminal);
    assert(terminal == (float)dead);
}

static void scanner() {
    // base_shop.gd:423-437, run_data.gd:2869-2880, lifeform_scanner_effect_knockback.tres:9
    reset();
    s.wave = 10;
    s.elite_wave[0] = 10;
    s.elite_wave[1] = 11;
    s.elite_wave[2] = 12;
    s.elite_type[0] = s.elite_type[1] = 0;
    s.elite_type[2] = 1;
    s.oe_n = 0;
    bt_apply_item(&s, BT_ITEM_IDX_LIFEFORM_SCANNER);
    bt_apply_item(&s, BT_ITEM_IDX_LIFEFORM_SCANNER);
    bt_progress_shop_action(&s, 8);
    assert(!bt_wave_is_horde(&s, 10) && bt_wave_is_horde(&s, 11));
    assert(s.item_owned[BT_ITEM_IDX_LIFEFORM_SCANNER] == 1);
    assert(s.item_owned[BT_ITEM_IDX_USED_LIFEFORM_SCANNER] == 1);
    assert(s.scalar_effect[BT_ISTR_KNOCKBACK] == 6);
    s.oe_n = 1;
    s.oe_wave[0] = 23;
    s.oe_type[0] = 0;
    bt_progress_shop_action(&s, 8);
    assert(bt_wave_is_horde(&s, 23));
    assert(!s.item_owned[BT_ITEM_IDX_LIFEFORM_SCANNER]);
    assert(s.item_owned[BT_ITEM_IDX_USED_LIFEFORM_SCANNER] == 2);
}

static int loot_rolls(int group) {
    int count = 0;
    for (int i = 0; i < 20000; ++i) {
        s.n_pend_enemy = 0;
        bt_spawn_group(&s, (unsigned short)group);
        count += s.n_pend_enemy;
    }
    return count;
}

static void whistle() {
    // zone_1_crash/000_all/unit_2.tres:13, whistle_effect_0/1.tres:9, wave_manager.gd:39-43
    reset();
    int group = BT_ZONE_ALLWAVE_GROUPS[0][1];
    assert(std::abs(loot_rolls(group) - 2000) < 200);
    bt_apply_item(&s, BT_ITEM_IDX_WHISTLE);
    assert(std::abs(loot_rolls(group) - 3000) < 250);
    // looter_stats.tres:11, enemy.gd:300-302, unit.gd:144-148
    int loot = 0;
    bt_spawn_kind_at(&s, loot, BT_ZONE_UNIT(0, BT_GROUPS[group].unit_first)->index, 500, 500, 0);
    assert(s.espd[loot] == std::round((350 + s.espeed_rand[loot]) * 1.2f * s.danger_speed));
    int other = 1;
    bt_spawn_kind_at(&s, other, 0, 600, 500, 0);
    assert(s.espd[other] == std::round((100 + s.espeed_rand[other]) * s.danger_speed));
    for (int i = 0; i < 20; ++i) bt_apply_item(&s, BT_ITEM_IDX_WHISTLE);
    assert(loot_rolls(group) == 20000);
}

static void fish_hook() {
    // base_shop.gd:1092-1119, fish_hook_effect_0.tres:9
    for (int equip = 0; equip <= 1; ++equip) {
        reset();
        bt_progress_open_shop(&s);
        if (equip) bt_apply_item(&s, BT_ITEM_IDX_FISH_HOOK);
        bt_wshop_toggle_lock(&s, 2);
        bt_wshop_toggle_lock(&s, 3);
        s.shop_cursed[2] = 0;
        s.shop_cursed[3] = 1;
        int original = s.shop_id[2];
        int wave = s.wave;
        s.curse_locked_shop_items_pity = equip ? 80 : 0;
        bt_progress_shop_action(&s, 8);
        bt_progress_shop_go(&s);
        bt_progress_open_shop(&s);
        assert(s.shop_id[0] == original && s.shop_price_wave[0] == wave);
        assert(s.shop_cursed[0] == equip && s.shop_cursed[1]);
        assert(!s.shop_locked[0] && !s.curse_locked_shop_items_pity);
    }
    reset();
    bt_apply_item(&s, BT_ITEM_IDX_FISH_HOOK);
    int misses = 0;
    for (int i = 0; i < 10; i++) {
        bt_progress_open_shop(&s);
        bt_wshop_toggle_lock(&s, 2);
        s.shop_cursed[2] = 0;
        int prior = s.curse_locked_shop_items_pity;
        bt_progress_shop_action(&s, 8);
        bt_progress_shop_go(&s);
        if (!s.shop_cursed[2]) misses++;
        assert(s.curse_locked_shop_items_pity == (s.shop_cursed[2] ? 0 : prior + 5));
    }
    assert(misses > 0);
}

static void spines() {
    // player.gd:918-946, infected_skin_effect_2.tres:9,17, infected_skin_stats.tres:8,19,37
    reset();
    float reward = 0;
    bt_player_damage(&s, 1, 0, -1, &reward);
    assert(!s.wproj.used);
    for (int i = 0; i < 4; i++) bt_apply_item(&s, BT_ITEM_IDX_INFECTED_SKIN);
    s.hit_prot = 1;
    bt_player_damage(&s, 1, 0, -1, &reward);
    assert(!s.wproj.used);
    bt_player_damage(&s, 1, 0, -1, &reward);
    assert(s.wproj.used == 8);
    for (int i = 0; i < 8; i++) {
        const auto& p = s.wproj.p[i];
        assert(p.alive && p.dmg == 5 + 12 * 1.5f && p.speed == 3000);
        assert(std::abs(p.rot - i * 0.7853981634f) < 1e-5f);
    }
}

static void cestus() {
    // cestus_2_effect_0.tres:9,14-15, cestus_2_stats.tres:12, weapon_service.gd:204
    reset();
    for (int knockback = 9; knockback <= 10; knockback++) {
        s.scalar_effect[BT_ISTR_KNOCKBACK] = (float)knockback;
        BtPlayerWeaponStats stats;
        // cestus_2/3/4_stats.tres:12
        const int power[] = {25, 50, 100};
        const unsigned short weapons[] = {BT_WEAPON_IDX_WEAPON_CESTUS_2,
            BT_WEAPON_IDX_WEAPON_CESTUS_3, BT_WEAPON_IDX_WEAPON_CESTUS_4};
        for (int i = 0; i < 3; i++) {
            bt_weapon_stats_resolve(&s, weapons[i], 0, 0.0f, &stats);
            assert(stats.damage == power[i] * (knockback == 10 ? 2 : 1));
        }
    }
}

static void pocket_watch() {
    // pocket_watch_effect_0.tres:9,14-15, player.gd:596-600, entity_service.gd:13-21
    for (int equip = 0; equip <= 1; equip++) {
        reset();
        if (equip) bt_apply_item(&s, BT_ITEM_IDX_POCKET_WATCH);
        s.hp = 6;
        s.p_max_hp = 10;
        s.p_armor = 0;
        float reward = 0;
        bt_player_damage(&s, 1, 0, -1, &reward);
        assert(s.enemy_time_factor == 1.0f);
        bt_player_damage(&s, 1, 0, -1, &reward);
        assert(s.enemy_slow_frames == 300 * equip);
        assert(s.enemy_time_factor == (equip ? 0.25f : 1.0f));
        // projectile.gd:51-57,174-180
        for (int friendly = 0; friendly < 2; friendly++)
            bt_spawn_projectile(&s, 500, 500, 0, 600, 1, BT_SHAPE_CIRCLE, 5, 0, 0, 0, friendly);
        bt_eproj_phase(&s, &reward, nullptr);
        assert(s.prx[0] == (equip ? 502.5f : 510.0f));
        assert(s.prx[1] == 510.0f);
        float obs[BT_OBS_SIZE], terminal = 0;
        for (int i = 0; i < 300; i++) bt_core_step(&s, 0, obs, &reward, &terminal);
        assert(s.enemy_slow_frames == 0 && s.enemy_time_factor == 1.0f);
        s.hp = 2;
        bt_player_damage(&s, 1, 0, -1, &reward);
        assert(s.enemy_slow_frames == 0);
        bt_enter_wave(&s, 2);
        assert(!s.low_hp_slow_triggered);
    }
}

static void railgun() {
    // rail_gun_1..4_stats.tres:17, rail_gun_1..4_effect.tres:9,14, railgun.gd:69-95
    const int damage[] = {10, 15, 20, 35};
    const int gain[] = {3, 4, 5, 6};
    for (int i = 0; i < 4; i++) {
        reset();
        int slot = bt_weapon_add(&s, BT_WEAPON_IDX_WEAPON_RAIL_GUN_1 + i, 0, 0.0f);
        BtPlayerWeaponStats stats;
        s.tick_in_wave = 299;
        assert(bt_weapon_stats(&s, slot, &stats) && stats.damage == damage[i]);
        s.tick_in_wave = 300;
        assert(bt_weapon_stats(&s, slot, &stats) && stats.damage == damage[i] + gain[i]);
        float reward = 0;
        s.hit_prot = 1;
        bt_player_damage(&s, 1, 0, -1, &reward);
        assert(bt_weapon_stats(&s, slot, &stats) && stats.damage == damage[i] + gain[i]);
        bt_player_damage(&s, 1, 0, -1, &reward);
        assert(bt_weapon_stats(&s, slot, &stats) && stats.damage == damage[i]);
    }
}

static void slow_target(int i, float x) {
    bt_spawn_kind_at(&s, i, 0, x, s.py, 0);
    s.ehx[i] = s.ex[i];
    s.ehy[i] = s.ey[i];
    s.ehp[i] = s.emax[i] = 10000;
    s.espd[i] = 101;
}

static void timed_slow() {
    // whip_1..4_effect_slow.tres:9,14, enemy.gd:381-382, unit.gd:930-943
    const int whip[] = {BT_WEAPON_IDX_WEAPON_WHIP_1, BT_WEAPON_IDX_WEAPON_WHIP_2,
                        BT_WEAPON_IDX_WEAPON_WHIP_3, BT_WEAPON_IDX_WEAPON_WHIP_4};
    const double duration[] = {0.5, 1, 1.5, 2};
    for (int i = 0; i < 4; i++) {
        reset();
        int slot = bt_weapon_add(&s, whip[i], 0, 0.0f);
        slow_target(0, s.px + 80);
        slow_target(1, s.px + 81);
        bt_melee_apply_hit(&s, slot, 0, 1);
        assert(s.edecay[0] == -50 && s.e_slow_hold[0] == duration[i]);
        assert(s.edecay[1] == 0 && s.e_slow_hold[1] == 0);
    }
    // tranq_rifle_2..4_effect_0.tres:9,14-15, enemy.gd:379-397
    const int radius[] = {150, 175, 200};
    for (int i = 0; i < 3; i++) {
        reset();
        int slot = bt_weapon_add(&s, BT_WEAPON_IDX_WEAPON_TRANQ_RIFLE_2 + i, 0, 0.0f);
        s.wpn_cd[slot] = 0;
        slow_target(0, s.px + 100);
        slow_target(1, s.px + 100 + radius[i]);
        slow_target(2, s.px + 101 + radius[i]);
        BtPlayerWeaponStats stats;
        assert(bt_weapon_stats(&s, slot, &stats));
        bt_ranged_shoot(&s, slot, 1, s.wpn_id[slot], &stats, 0.0f);
        assert(s.wproj.used > 0);
        float reward = 0;
        int kills = 0;
        bt_wproj_apply_hit(&s, 0, 0, &reward, &kills);
        assert(s.edecay[1] == -50 && s.e_slow_hold[1] == 2);
        assert(s.edecay[2] == 0 && s.e_slow_hold[2] == 0);
    }
}

static void molotov() {
    // molotov_projectile.gd:13-22,33-44, molotov *_effect_0.tres:16-17, *_burning_data.tres:8-11
    const float scale[] = {2.8f, 3.0f, 3.2f, 3.6f};
    const float lifetime[] = {3.0f, 3.5f, 4.0f, 4.5f};
    const int damage[] = {3, 5, 8, 12};
    const int duration[] = {4, 5, 6, 9};
    for (int i = 0; i < 4; i++) {
        reset();
        int slot = bt_weapon_add(&s, BT_WEAPON_IDX_WEAPON_MOLOTOV_1 + i, 0, 0.0f);
        BtPlayerWeaponStats stats;
        assert(bt_weapon_stats(&s, slot, &stats));
        bt_ranged_shoot(&s, slot, 1, s.wpn_id[slot], &stats, 0.0f);
        assert(s.wproj.used && s.fire_pud_count == 0);
        if (i % 2) {
            slow_target(0, s.px + 100);
            float reward = 0;
            int kills = 0;
            bt_wproj_apply_hit(&s, 0, 0, &reward, &kills);
        } else bt_wproj_stop(&s, 0);
        assert(s.fire_pud_count == 1 && s.fire_pud_scale_x[0] == scale[i]);
        assert(s.fire_pud_dmg[0] == damage[i] && s.fire_pud_dur[0] == duration[i]);
        for (int k = 1; k < lifetime[i] * 60; k++) bt_item_fire_puddle_step(&s);
        assert(s.fire_pud_count == 1);
        bt_item_fire_puddle_step(&s);
        assert(s.fire_pud_count == 0);
    }
}

int main() {
    molotov();
    railgun();
    timed_slow();
    pocket_watch();
    fish_hook();
    spines();
    cestus();
    fossils();
    raptor_eye();
    failsafe(false, 4, 6, 4, true);
    failsafe(true, 4, 6, 1, false);
    failsafe(true, 3, 6, 0, true);
    failsafe(true, 1, 3, 1, false);
    scanner();
    whistle();
    std::puts("effect consumers PASS");
}
