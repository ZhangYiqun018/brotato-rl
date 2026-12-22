#include "../ocean/brotato/brotato_core.h"
#include <cassert>
#include <cmath>
#include <initializer_list>
#include <cstring>

static BtState s;

static void setup(unsigned seed, int character, int difficulty) {
    bt_core_init_rng(&s, seed, 0, 1, character, BT_WEAPON_NONE, 0);
    s.difficulty = difficulty;
    s.rng_ready = 0;
    bt_core_reset(&s);
}

static void elite_schedule() {
    // run_data.gd:1126–1186、1236–1242，utils.gd:438–441。
    setup(102, BT_CHARACTER_DEMON, 6);
    assert(s.elite_wave[0] == 12 && s.elite_type[0] == 1);
    assert(s.elite_wave[1] == 15 && s.elite_type[1] == 0);
    assert(!strcmp(BT_KIND_ID[s.elite_kind[1]], "elite_croco"));
    assert(s.elite_wave[2] == 17 && s.elite_type[2] == 0);
    assert(!strcmp(BT_KIND_ID[s.elite_kind[2]], "elite_butcher"));

    for (int d = 0; d <= 6; ++d) {
        s.difficulty = d;
        BtRng u = s.utils_rng, g = s.rng;
        bt_schedule_elites(&s);
        assert(s.utils_rng.state == u.state);
        int events = d < 2 ? 0 : d < 4 ? 1 : 3;
        for (int i = 0; i < 3; ++i) {
            if (i >= events) {
                assert(!s.elite_wave[i]);
                continue;
            }
            bool horde = bt_math_randf(&g) <= 0.4 && i != 2;
            assert(s.elite_type[i] == horde);
            assert(s.elite_wave[i] == 11 + i*3 + int(bt_rng_next(&g) % 2));
            if (!horde) bt_rng_next(&g);
        }
        assert(s.rng.state == g.state);
    }
    for (int c : {BT_CHARACTER_JACK, BT_CHARACTER_GANGSTER, BT_CHARACTER_OGRE}) {
        setup(19, c, 6);
        bt_schedule_elites_endless(&s, 20, 0.0f);
        for (int i = 0; i < 3; ++i) {
            bool horde = c == BT_CHARACTER_OGRE && i != 2;
            assert(s.elite_type[i] == horde);
            assert(s.oe_type[i] == horde);
            assert(s.oe_wave[i] >= 21 + 3*i && s.oe_wave[i] <= 22 + 3*i);
        }
    }
}

static void evil_group(unsigned seed, int wave, int expected, unsigned global, unsigned utils, bool overlap) {
    // zone_1_crash/000_all/group_3.tres:8–28，unit_3.tres:11–13。
    setup(seed, BT_CHARACTER_DEMON, 6);
    bt_enter_wave(&s, wave);
    int found = 0;
    for (int i = 0; i < s.n_live_groups; ++i) {
        auto g = s.live_group[i];
        const auto& group = BT_GROUPS[g];
        for (int j = 0; j < group.unit_count; ++j) {
            auto unit = BT_ZONE_UNIT(0, group.unit_first + j);
            if (unit->domain || strcmp(BT_KIND_ID[unit->index], "evil_mob")) continue;
            ++found;
            s.live_group[0] = g;
        }
    }
    assert(found == 1);
    s.n_live_groups = 1;
    s.group_fired[0] = 0;
    s.n_group_repeats = 0;
    bt_rng_seed(&s.rng, seed);
    bt_rng_seed(&s.utils_rng, seed);
    bt_fire_groups(&s, 9.99f);
    assert(!s.group_fired[0] && !s.n_pend_enemy);
    bt_fire_groups(&s, 10.0f);
    bt_fire_groups(&s, 11.0f);
    assert(s.group_fired[0] && s.n_pend_enemy == expected);
    assert(bt_rng_next(&s.rng) == global && bt_rng_next(&s.utils_rng) == utils);
    if (!expected) return;
    assert(bt_pop_to_birth(&s, s.pend_enemy, &s.n_pend_enemy, 0));
    if (overlap) {
        s.births[0].x = s.px;
        s.births[0].y = s.py - 12;
    }
    bt_birth_advance(&s);
    // entity_birth.gd:8、75–98，普通出生倒计时 60 帧。
    for (int i = 0; i < 59; ++i) bt_birth_advance(&s);
    bt_birth_flush(&s);
    assert(s.n_births == 1 && s.ecount == 0);
    if (overlap) {
        // v1.2.0.7 实测，EntityBirth 在第 60 帧碰到玩家，seed(71)。
        bt_rng_seed(&s.rng, 71);
        unsigned previous = s.draw_site[2];
        bt_birth_advance(&s);
        bt_birth_flush(&s);
        assert(s.n_births == 1 && s.ecount == 0 && s.births[0].timer == 60);
        assert(std::fabs(s.births[0].x - 1698.876465f) < 0.001f);
        assert(std::fabs(s.births[0].y - 231.365494f) < 0.001f);
        assert(s.draw_site[2] - previous == 4);
        for (int i = 0; i < 59; ++i) bt_birth_advance(&s);
        bt_birth_flush(&s);
        assert(s.n_births == 1 && s.ecount == 0);
    }
    bt_birth_advance(&s);
    bt_birth_flush(&s);
    assert(!s.n_births && s.ecount == 1);
    assert(!strcmp(BT_KIND_ID[s.ekind[0]], "evil_mob"));
}

int main() {
    elite_schedule();
    // v1.2.0.7 Godot，bridge/evil_spawn.gd，地图中心玩家。
    for (int wave = 1; wave <= 2; ++wave) {
        evil_group(1, wave, 0, 3391941925u, 683407368u, false);
        evil_group(12, wave, 1, 903237374u, 1968991205u, false);
        evil_group(12, wave, 1, 903237374u, 1968991205u, true);
    }
}
