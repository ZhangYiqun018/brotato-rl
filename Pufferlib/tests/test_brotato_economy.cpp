#include <cassert>
#include <cstdio>
#include <cstring>
#include "../ocean/brotato/brotato_core.h"

static BtState state;

static void test_ban_budget_and_lock() {
    bt_core_init(&state, 1, 0, 1, BT_CHARACTER_FISHERMAN, BT_WEAPON_NONE);
    state.phase = 1;
    state.shop_available = 1;
    state.shop_kind[0] = BT_SHOP_ITEM;
    state.shop_id[0] = BT_ITEM_IDX_BAIT;
    // shop_item.gd:140-154
    assert(!bt_action_legal(&state, BT_ACT_BAN0));
    bt_progress_shop_action(&state, BT_ACT_BAN0);
    assert(state.ban_tokens == 8 && state.shop_available == 1);
    state.shop_kind[0] = BT_SHOP_WEAPON;
    state.shop_id[0] = bt_weapon_id_from_name("weapon_pistol_1");
    assert(!bt_action_legal(&state, BT_ACT_BAN0));
    state.shop_kind[0] = BT_SHOP_ITEM;
    state.materials = 100;
    // run_data.gd:22-24,305-312
    for (int wave = 1; wave <= 24; ++wave) {
        state.wave = wave;
        bt_progress_ban_token(&state);
        bt_progress_ban_token(&state);
    }
    assert(state.ban_tokens == 13);
    for (int i = 0; i < 13; ++i) {
        state.shop_available = 1;
        state.shop_kind[0] = BT_SHOP_ITEM;
        state.shop_id[0] = i;
        bt_progress_shop_action(&state, BT_ACT_LOCK0);
        assert(state.shop_locked[0]);
        bt_progress_shop_action(&state, BT_ACT_BAN0);
        assert(!state.shop_locked[0] && state.has_bonus_free_reroll);
        assert(bt_wshop_offer_banned(&state, BT_SHOP_ITEM, i));
        assert(!bt_wshop_offer_banned(&state, BT_SHOP_WEAPON, i));
    }
    assert(state.ban_count == 13 && !state.ban_tokens && state.materials == 100);
    state.shop_available = 1;
    state.shop_kind[0] = BT_SHOP_ITEM;
    state.shop_id[0] = BT_ITEM_IDX_COUPON;
    assert(!bt_action_legal(&state, BT_ACT_BAN0));
}

static void test_upgrade_reroll() {
    bt_core_init(&state, 1, 0, 1, BT_CHARACTER_MAGE, BT_WEAPON_NONE);
    state.wave = 4;
    state.phase = 2;
    state.pending_upgrades = 1;
    state.level = 10;
    state.materials = 9;
    bt_progress_roll_upgrade(&state);
    // item_service.gd:941-946,1101-1107
    assert(state.lvl_reroll_price == 4);
    bt_progress_choose_upgrade(&state, BT_ACT_REROLL);
    assert(state.materials == 5 && state.lvl_reroll_price == 5);
    assert(bt_action_legal(&state, BT_ACT_REROLL));
    bt_progress_choose_upgrade(&state, BT_ACT_REROLL);
    assert(state.materials == 0 && !bt_action_legal(&state, BT_ACT_REROLL));
    for (auto offer : state.lvl_offers) {
        auto upgrade = BT_UPGRADES[bt_lvl_offer_row(offer)];
        assert(upgrade.tier == 3);
        // mage_data.tres:51
        assert(strcmp(BT_STAT_KEYS[upgrade.stat], "stat_melee_damage"));
        assert(strcmp(BT_STAT_KEYS[upgrade.stat], "stat_ranged_damage"));
    }
}

static void test_material_pickup() {
    bt_core_init(&state, 1, 0, 1, BT_CHARACTER_WELL_ROUNDED, BT_WEAPON_NONE);
    // main.gd:1083-1089,1120-1132
    state.scalar_effect[BT_ISTR_INCREASE_MATERIAL_VALUE] = 20;
    assert(bt_scalar_gold_pickup(&state, 3) == 4);
    state.scalar_effect[BT_ISTR_CHANCE_DOUBLE_GOLD] = 100;
    assert(bt_scalar_gold_pickup(&state, 3) == 8);
    state.scalar_effect[BT_ISTR_INCREASE_MATERIAL_VALUE] = 50;
    assert(bt_scalar_gold_pickup(&state, 1) == 3);
}

int main() {
    test_ban_budget_and_lock();
    test_upgrade_reroll();
    test_material_pickup();
    puts("PASS");
}
