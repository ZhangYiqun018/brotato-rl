/*
 * c++ -O2 -std=c++17 -ffp-contract=off -Wno-narrowing -I. -Isrc -Iocean/brotato -Itests/headless_raylib tests/test_brotato_shop_lock_cap.cpp -lm
 */
#include <cassert>
#include <cstdio>
#include <memory>

#include "ini.h"
#include "brotato.h"

static void act(BtState* s, int action) {
    assert(bt_action_legal(s, action));
    float obs[BT_OBS_SIZE], reward, terminal;
    bt_core_step(s, action, obs, &reward, &terminal);
    assert(!terminal);
}

static void test_offers(BtState* s) {
    bt_progress_open_shop(s);
    assert(!s->shop_lock_toggle_cap && !s->shop_lock_toggles);
    for (int i = 0; i < 100; i++) {
        act(s, BT_ACT_LOCK0 + 1);
        assert(s->shop_locked[1] == (i + 1) % 2);
    }
    assert(s->shop_lock_toggles == (3u << 2));
    s->shop_lock_toggle_cap = 2;
    bt_progress_open_shop(s);
    assert(!s->shop_lock_toggles);
    s->materials = 10000;
    act(s, BT_ACT_LOCK0 + 2);
    act(s, BT_ACT_LOCK0 + 2);
    unsigned char mask[BT_ACTIONS];
    bt_action_mask(s, mask);
    for (int i = 0; i < 4; i++) assert(mask[BT_ACT_LOCK0 + i] == (i != 2));
    assert(!bt_action_legal(s, BT_ACT_LOCK0 + 2));
    bt_wshop_toggle_lock(s, 2);
    assert(!s->shop_locked[2] && s->shop_lock_toggles == (2u << 4));

    act(s, BT_ACT_LOCK0 + 3);
    int kind = s->shop_kind[3], id = s->shop_id[3];
    act(s, BT_ACT_REROLL);
    assert(s->shop_kind[0] == kind && s->shop_id[0] == id && s->shop_locked[0]);
    assert(s->shop_lock_toggles == 1 && bt_action_legal(s, BT_ACT_LOCK0 + 2));
    act(s, BT_ACT_LOCK0);
    assert(!bt_action_legal(s, BT_ACT_LOCK0));
    act(s, BT_ACT_LOCK0 + 1);
    act(s, 0);
    assert(s->shop_kind[0] == BT_SHOP_NONE && s->shop_lock_toggles == (1u << 2));
    act(s, BT_ACT_REROLL);
    assert(s->shop_locked[0] && s->shop_lock_toggles == 1);
    s->shop_item_steals = 1;
    act(s, BT_ACT_STEAL0);
    assert(s->shop_kind[0] == BT_SHOP_NONE && !s->shop_locked[0] && !s->shop_lock_toggles);

    act(s, BT_ACT_LOCK0 + 3);
    act(s, BT_ACT_SKIP);
    act(s, BT_ACT_SKIP);
    assert(!s->shop_lock_toggles && s->shop_carried[3]);
    bt_progress_open_shop(s);
    assert(!s->shop_lock_toggles && bt_action_legal(s, BT_ACT_LOCK0));
    act(s, BT_ACT_LOCK0);
    bt_core_reset(s);
    assert(!s->shop_lock_toggles && s->shop_lock_toggle_cap == 2);
    s->hp = 0;
    float obs[BT_OBS_SIZE], reward, terminal;
    bt_core_step(s, 0, obs, &reward, &terminal);
    assert(terminal && s->shop_lock_toggle_cap == 2 && !s->shop_lock_toggles);
}

static void test_lock_order(BtState* s) {
    s->shop_lock_toggle_cap = 3;
    bt_progress_open_shop(s);
    s->materials = 10000;
    act(s, BT_ACT_LOCK0 + 3);
    act(s, BT_ACT_LOCK0);
    act(s, BT_ACT_LOCK0);
    act(s, BT_ACT_LOCK0);
    act(s, BT_ACT_LOCK0 + 2);
    act(s, BT_ACT_LOCK0 + 1);
    /* base_shop.gd:497-502，四件商品全部锁定时禁止重掷。 */
    assert(!bt_action_legal(s, BT_ACT_REROLL));
    assert(s->shop_lock_toggles == (3u | (1u << 2) | (1u << 4) | (1u << 6)));
    act(s, BT_ACT_LOCK0 + 1);
    act(s, BT_ACT_REROLL);
    assert(s->shop_lock_toggles == (1u | (3u << 2) | (1u << 4)));
    assert(!bt_action_legal(s, BT_ACT_LOCK0 + 1));
    assert(bt_action_legal(s, BT_ACT_LOCK0));
    act(s, BT_ACT_REROLL);
    assert(!bt_action_legal(s, BT_ACT_LOCK0 + 1));

    s->shop_lock_toggle_cap = 1;
    bt_progress_open_shop(s);
    s->ban_tokens = 1;
    s->shop_meca[0] = 1;
    act(s, BT_ACT_LOCK0);
    act(s, BT_ACT_LOCK0 + 3);
    assert(!bt_action_legal(s, BT_ACT_LOCK0));
    act(s, BT_ACT_BAN0 + 3);
    assert(!s->shop_locked[3] && s->shop_lock_toggles == 1);
    act(s, BT_ACT_DISMANTLE0);
    assert(!s->shop_locked[0] && !s->shop_lock_toggles);
}

static void test_resets(Dict* kwargs) {
    dict_set_str(kwargs, "characters", "well_rounded,bull");
    dict_set_str(kwargs, "starting_weapons", "auto");
    dict_set(kwargs, "snapshot_pool_size", 1);
    dict_set(kwargs, "snapshot_start_prob", 1);
    dict_set(kwargs, "shop_lock_toggle_cap", 2);
    auto env = std::make_unique<Env>();
    float obs[BT_OBS_SIZE];
    env->agents[0].observations = obs;
    puf_init(env.get(), kwargs);
    BtState* s = &env->state;
    assert(s->shop_lock_toggle_cap == 2);
    bt_progress_open_shop(s);
    act(s, BT_ACT_LOCK0);
    int character = s->character;
    bt_roster_seed(&env->draw, 1);
    puf_reset(env.get());
    assert(s->character != character && s->shop_lock_toggle_cap == 2 && !s->shop_lock_toggles);

    bt_progress_open_shop(s);
    s->shop_lock_toggle_cap = 1;
    bt_cpu_snap_save(env->snap_pool, s);
    s->shop_lock_toggle_cap = 2;
    act(s, BT_ACT_LOCK0);
    puf_reset(env.get());
    assert(s->ep_from_snapshot && s->phase == 1 && !s->shop_lock_toggles);
    assert(s->shop_lock_toggle_cap == 2);
    act(s, BT_ACT_LOCK0);
    act(s, BT_ACT_LOCK0);
    assert(!bt_action_legal(s, BT_ACT_LOCK0));
    puf_close(env.get());
}

int main() {
    Dict kwargs = {};
    dict_set(&kwargs, "zone", 0);
    dict_set(&kwargs, "shop_steps", 1);
    dict_set_str(&kwargs, "character", "well_rounded");
    dict_set_str(&kwargs, "starting_weapon", "weapon_pistol");
    auto env = std::make_unique<Env>();
    puf_init(env.get(), &kwargs);
    test_offers(&env->state);
    test_lock_order(&env->state);
    puf_close(env.get());
    dict_set(&kwargs, "shop_lock_toggle_cap", -1);
    assert(bt_shop_lock_toggle_cap(&kwargs) == 0);
    dict_set(&kwargs, "shop_lock_toggle_cap", 256);
    assert(bt_shop_lock_toggle_cap(&kwargs) == 3);
    test_resets(&kwargs);
    dict_clear(&kwargs);
    std::printf("test_brotato_shop_lock_cap PASS, sizeof(BtState) = %zu bytes\n", sizeof(BtState));
}
