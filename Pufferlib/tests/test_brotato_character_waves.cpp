#include "../ocean/brotato/brotato_core.h"

#include <cassert>
#include <cstring>
#include <initializer_list>

static BtState caveman, control, shifter;

static void test_permanent_fog() {
    const auto hatchet = bt_weapon_id_from_name("weapon_hatchet_3");
    bt_core_init(&caveman, 40, 0, 1, BT_CHARACTER_CAVEMAN, hatchet);
    bt_core_init(&control, 40, 0, 1, BT_CHARACTER_WELL_ROUNDED, hatchet);
    // caveman_effect_1.tres:7-11, main.gd:249-253,295-312, fog_viewport.gd:45-47
    assert(caveman.wave_fog && !control.wave_fog);
    assert(caveman.scalar_effect[BT_ISTR_FOG_VISIBILITY] == -(15.0f + 1.5f));
    for (BtState* s : {&caveman, &control}) {
        s->difficulty = 6;
        s->constant_projectile = 2;
        bt_core_reset(s);
    }
    assert(caveman.wave_fog && !caveman.wave_bullet_hell && !caveman.bh_active);
    assert(!control.wave_fog && control.wave_bullet_hell && control.bh_active);

    // run_data.gd:303-304,2041-2049, fog_viewport.gd:45-47
    for (BtState* s : {&caveman, &control}) {
        bt_progress_end_wave(s);
        bt_progress_open_shop(s);
        assert(s->wpn_id[0] == hatchet);
        bt_progress_shop_action(s, 9);
        bt_progress_shop_action(s, 8);
        bt_progress_shop_go(s);
        assert(s->wave == 2);
    }
    const float after_burn = -16.5f + 30.0f * (2 + 1);
    assert(caveman.wave_fog && !caveman.bh_active && control.bh_active);
    assert(caveman.scalar_effect[BT_ISTR_FOG_VISIBILITY] == after_burn);
    assert(control.scalar_effect[BT_ISTR_FOG_VISIBILITY] == 0.0f);
    bt_progress_end_wave(&caveman);
    bt_enter_wave(&caveman, 3);
    assert(caveman.scalar_effect[BT_ISTR_FOG_VISIBILITY] == after_burn - 19.5f);
    bt_enter_wave(&caveman, 21);
    assert(caveman.scalar_effect[BT_ISTR_FOG_VISIBILITY] == after_burn - 19.5f - 45.0f);
}

static bool copied_candle_visibility(BtState* s, unsigned short character, int difficulty) {
    bt_core_init(s, 80, 0, 1, character, BT_WEAPON_NONE);
    s->difficulty = difficulty;
    s->evo_active = 1;
    bt_apply_item(s, BT_ITEM_IDX_CANDLE);
    // candle_effect_5.tres:16-20, dlc_2_data.gd:29,35-37,701-708,725-726,773
    s->stat_raw[BT_STAT_EVOLUTION] = -130.0f;
    float before = s->scalar_effect[BT_ISTR_FOG_VISIBILITY];
    for (int i = 0; i < 64; i++) {
        s->pending_mutations = 1;
        bt_mut_wave_end(s);
        if (s->scalar_effect[BT_ISTR_FOG_VISIBILITY] != before)
            return s->scalar_effect[BT_ISTR_FOG_VISIBILITY] == before + 25.0f;
    }
    return false;
}

static void test_mixed_waves() {
    // zone_service.gd:28-29,90-134, time_shifter_effect_7.tres:7-11
    bt_core_init(&control, 12, 2, 1, BT_CHARACTER_WELL_ROUNDED, BT_WEAPON_NONE);
    bt_enter_wave(&control, 4);
    assert(control.wave_duration == 35.0f && control.hole_n > 0);
    bool moved_holes = false;
    for (int seed = 1; seed <= 16; seed++) {
        bt_core_init(&shifter, seed, 2, 1, BT_CHARACTER_TIME_SHIFTER, BT_WEAPON_NONE);
        unsigned char mapping[20];
        std::memcpy(mapping, shifter.time_shifter_wave_mapping, sizeof mapping);
        assert(mapping[0] == 1 && mapping[19] == 20);
        int changed = 0;
        for (int wave = 1; wave <= 20; wave++) {
            int resource = mapping[wave - 1];
            assert(resource >= 1 && resource <= 20 && mapping[resource - 1] == wave);
            assert(resource >= wave - 3 && resource <= wave + 3);
            changed += resource != wave;
            if (wave > 1) bt_enter_wave(&shifter, wave);
            // zone_3_jungle/001..009/wave_*.tres:8-14, 010,016,020/wave_*.tres:14-16
            int duration = resource < 9 ? 15 + 5 * resource : (resource == 20 ? 90 : 60);
            assert(shifter.wave == wave && shifter.wave_duration == duration);
            if (wave > 1) assert(shifter.time_left == duration);
            assert((shifter.hole_n > 0) == (resource == 4 || resource == 10 || resource == 16));
            if (resource != 4 || wave == 4) continue;
            moved_holes = true;
            // zone_3_jungle/004/wave_4.tres:4,15, group_1.tres:9-11
            bt_fire_groups(&shifter, 1.0f);
            assert(!shifter.group_fired[0]);
            bt_fire_groups(&shifter, 2.0f);
            assert(shifter.group_fired[0] && shifter.group_next_elapsed[0] == 6.0f);
        }
        assert(changed == 8);
        // zone_service.gd:136-148
        bt_enter_wave(&shifter, 21);
        assert(shifter.wave == 21 && shifter.wave_duration == 60.0f && !shifter.hole_n);
        assert(std::memcmp(mapping, shifter.time_shifter_wave_mapping, sizeof mapping) == 0);
    }
    assert(moved_holes);
}

int main() {
    test_permanent_fog();
    assert(copied_candle_visibility(&caveman, BT_CHARACTER_CAVEMAN, 5));
    assert(!copied_candle_visibility(&control, BT_CHARACTER_WELL_ROUNDED, 5));
    assert(copied_candle_visibility(&control, BT_CHARACTER_WELL_ROUNDED, 6));
    test_mixed_waves();
}
