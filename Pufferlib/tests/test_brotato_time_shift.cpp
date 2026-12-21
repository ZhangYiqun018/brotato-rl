#include "../ocean/brotato/brotato_core.h"
#include <cassert>
#include <cstdio>
#include <cstring>

static BtState s;

static void step() {
    float obs[BT_OBS_SIZE], reward, terminal;
    bt_core_step(&s, 0, obs, &reward, &terminal);
    assert(!terminal);
}

static void reset(int character, bool watch) {
    bt_core_init(&s, 8375u, 0, 1, character, BT_CHARACTER_NO_WEAPON);
    s.n_live_groups = 0;
    if (watch) bt_apply_item(&s, BT_ITEM_IDX_POCKET_WATCH);
    s.p_max_hp = 10;
    s.hp = 5;
    s.p_armor = 0;
}

static void check_motion(int character, bool watch, int duration) {
    reset(character, watch);
    float reward = 0;
    assert(bt_player_damage(&s, 1, 0, -1, &reward) == 1);
    assert(s.low_hp_slow_triggered == watch);
    assert(s.enemy_slow_frames == duration);

    int chaser = 0;
    while (chaser < BT_NKINDS && std::strcmp(BT_KIND_NAME[chaser], "chaser")) ++chaser;
    assert(chaser < BT_NKINDS);
    bt_spawn_kind_at(&s, 0, chaser, s.px - 600, s.py, 0);
    s.ehx[0] = s.ex[0];
    s.ehy[0] = s.ey[0];
    s.espd[0] = 120;
    int shot = bt_spawn_projectile(&s, 300, 300, 0, 240, 1, BT_SHAPE_CIRCLE, 5, 0, 0, 0, 0);
    assert(shot >= 0);
    s.prsrc[shot] = 0;

    // entity_service.gd:13-21,29-33，time_shifter_effect_5.tres:9，player.gd:1325
    for (int frame = 1; frame <= (watch ? 302 : 182); ++frame) {
        float x = s.ex[0], px = s.prx[shot];
        step();
        float factor = frame < duration ? 0.25f : 1.0f;
        assert(s.enemy_time_factor == factor);
        assert(s.enemy_slow_frames == (frame < duration ? duration - frame : 0));
        // enemy_projectile.gd:29-30，projectile.gd:51-62,174-180
        assert(s.pralive[shot] && s.prx[shot] - px == 240.0f / 60 * factor);
        // enemy.gd:157-162，unit.gd:230-252,259-274。物理步使用上一帧的速度。
        if (frame <= 2) continue;
        float previous = frame <= duration ? 0.25f : 1.0f;
        assert(s.ealive[0] && s.ex[0] - x == 120.0f / 60 * previous);
    }
}

static void check_hit_refresh() {
    reset(BT_CHARACTER_TIME_SHIFTER, false);
    float reward = 0;
    // player.gd:575,607-608,1317-1326，player.tscn:1402-1404
    s.hit_prot = 1;
    assert(bt_player_damage(&s, 1, 0, -1, &reward) == 0);
    assert(!s.enemy_slow_frames && s.enemy_time_factor == 1.0f);
    assert(bt_player_damage(&s, 1, 0, -1, &reward) == 1);
    for (int i = 0; i < 60; ++i) step();
    assert(s.enemy_slow_frames == 120);
    assert(bt_player_damage(&s, 1, 0, -1, &reward) == 1);
    assert(s.enemy_slow_frames == 180 && s.enemy_time_factor == 0.25f);
}

int main() {
    // player.tscn:1402-1404，player.gd:575,607-608
    check_motion(BT_CHARACTER_TIME_SHIFTER, false, 3 * 60);
    check_motion(BT_CHARACTER_BULL, false, 0);
    // pocket_watch_effect_0.tres:9,14-15，player.gd:596-600，entity_service.gd:29-33
    check_motion(BT_CHARACTER_TIME_SHIFTER, true, 5 * 60);
    check_hit_refresh();
    std::puts("test_brotato_time_shift OK");
}
