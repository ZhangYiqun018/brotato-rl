#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>
#include "../../ocean/brotato/brotato_core.h"

using namespace std;
using Row = vector<int64_t>;
using Ids = vector<string>;
static BtState state;
static map<string, Row> values;
static map<string, Ids> pools;

static int64_t bits(double d) {
    int64_t n;
    memcpy(&n, &d, sizeof(n));
    return n;
}

static void tiers(BtState* s, istream& in) {
    int increase;
    in >> s->luck >> increase;
    map<string, array<double, 4>> table;
    double prev = 0;
    for (int i = 3; i >= 0; --i) {
        double cut = i ? bt_tier_threshold(i, s->wave, bt_loot_luck(s)) : 1.0;
        double mass = cut - prev;
        prev = cut;
        int tier = clamp(i + increase, 0, 3);
        table["item"][tier] += mass;
        table["weapon"][bt_weapon_tier_clamp(s, tier)] += mass;
        table["box"][i] += mass;
        table["legendary"][3] += mass;
        table["upgrade"][bt_upgrade_tier(s->wave, i + 1) - 1] += mass;
    }
    for (auto& [key, probs] : table)
        for (double x : probs) values[key].push_back(bits(x));
    int offered = 0;
    for (int i = 0; i < 4; ++i) {
        bool low = bt_progress_shop_kind(s, offered, 0, s->guaranteed_bait_count) == BT_SHOP_WEAPON;
        bool high = bt_progress_shop_kind(s, offered, 1, s->guaranteed_bait_count) == BT_SHOP_WEAPON;
        double p = low == high ? double(low) : BT_WSHOP_CHANCE_WEAPON;
        auto& row = values["slot" + to_string(i)];
        row.push_back(bits(p));
        for (int t = 0; t < 4; ++t)
            row.push_back(bits(p * table["weapon"][t] + (1.0 - p) * table["item"][t]));
        offered += low;
    }
}

static void prices(BtState* s, istream& in) {
    int coupons, weapon, recycling, reroll, free, bonus;
    in >> coupons >> weapon >> recycling >> reroll >> free >> bonus;
    for (int i = 0; i < coupons; ++i) bt_apply_item(s, BT_ITEM_IDX_COUPON);
    s->scalar_effect[BT_ISTR_WEAPONS_PRICE] += weapon;
    s->scalar_effect[BT_ISTR_RECYCLING_GAINS] += recycling;
    s->scalar_effect[BT_ISTR_REROLL_PRICE] += reroll;
    s->scalar_effect[BT_ISTR_FREE_REROLLS] += free;
    s->scalar_effect[BT_ISTR_ITEM_BOX_RECYCLING_GAINS] = 50;
    for (int i = 0; i < BT_NITEMS; ++i)
        values[string("item_") + BT_ITEMS[i].name] = {
            int(bt_wshop_price_units(s, BT_SHOP_ITEM, i)), bt_wshop_item_recycle_value(s, i),
            bt_progress_box_value(s, BT_SHOP_ITEM, i)};
    for (int i = 0; i < BT_NWEAPONS; ++i) {
        s->wpn_count = 1;
        s->wpn_id[0] = i;
        values[BT_WEAPONS[i].my_id] = {
            int(bt_wshop_price_units(s, BT_SHOP_WEAPON, i)), bt_weapon_recycle_value(s, 0),
            bt_progress_box_value(s, BT_SHOP_WEAPON, i)};
    }
    s->wpn_count = 0;
    s->materials = 100000;
    bt_progress_open_shop(s);
    s->has_bonus_free_reroll = bonus;
    bt_wshop_refresh_reroll_price(s);
    for (int i = 0; i < 12; ++i) {
        s->lvl_reroll_count = i;
        int before = int(s->materials);
        bt_progress_shop_action_core(s, BT_ACT_REROLL);
        values["rerolls"].push_back(before - int(s->materials));
        values["rerolls"].push_back(bt_progress_lvl_reroll_price(s));
        values["rerolls"].push_back(s->free_rerolls_remaining);
        values["rerolls"].push_back(s->paid_rerolls);
    }
    s->materials = 500;
    s->ban_tokens = 1;
    s->shop_kind[0] = BT_SHOP_ITEM;
    s->shop_id[0] = BT_ITEM_IDX_ACID;
    bt_progress_shop_action_core(s, BT_ACT_LOCK0);
    values["locked"] = {int(s->materials), s->ban_tokens, s->shop_locked[0] ? s->shop_price_wave[0] : -1};
    bt_progress_shop_action_core(s, BT_ACT_BAN0);
    values["banned"] = {int(s->materials), s->ban_tokens, s->shop_locked[0],
                        bt_wshop_offer_banned(s, BT_SHOP_ITEM, BT_ITEM_IDX_ACID)};
}

static void reroll(BtState* s, istream& in) {
    int seed;
    in >> seed >> s->materials >> s->level;
    s->phase = 2;
    s->pending_upgrades = 1;
    bt_rng_seed(&s->rng, seed);
    bt_progress_roll_upgrade(s);
    for (int step = 0; step < 3; ++step) {
        if (step) bt_progress_choose_upgrade(s, BT_ACT_REROLL);
        auto key = to_string(step);
        values[key] = {int(s->materials), s->lvl_reroll_count, s->lvl_reroll_price};
        for (auto offer : s->lvl_offers) {
            auto upgrade = BT_UPGRADES[bt_lvl_offer_row(offer)];
            pools[key + "offers"].push_back(BT_STAT_KEYS[upgrade.stat]);
            pools[key + "offers"].push_back(to_string(upgrade.tier - 1));
        }
    }
}

static void tokens(BtState* s, istream& in) {
    int mode;
    in >> mode;
    s->ban_mode = mode;
    values["counts"] = {s->ban_tokens};
    for (int wave : {3, 4, 4, 8, 12, 16, 19, 20, 20, 24}) {
        s->wave = wave;
        bt_progress_ban_token(s);
        values["counts"].push_back(s->ban_tokens);
    }
    s->phase = 1;
    s->shop_available = 1;
    s->shop_kind[0] = BT_SHOP_ITEM;
    values["lock"] = {bt_action_legal(s, BT_ACT_LOCK0)};
}

static void candidates(BtState* s, istream& in) {
    int disabled, evo, owned;
    in >> disabled >> evo >> owned;
    s->disabled_shop_dlcs = disabled;
    s->evo_active = !(disabled & 2);
    unsigned char kinds[4] = {BT_SHOP_ITEM, BT_SHOP_WEAPON};
    unsigned short ids[4] = {BT_ITEM_IDX_BAG, bt_weapon_id_from_name("weapon_fist_1")};
    s->wpn_count = 0;
    fill_n(s->lvl_prev, 4, 0);
    if (owned) {
        s->item_owned[BT_ITEM_IDX_ANVIL]++;
        s->item_owned[BT_ITEM_IDX_COUPON] += 5;
        s->item_owned[BT_ITEM_IDX_BROKEN_HOURGLASS]++;
        s->ban_count = 1;
        s->ban_id[0] = BT_ITEM_IDX_ACID;
        const char* loadout[] = {"weapon_pistol_2", "weapon_stick_4", "weapon_smg_1",
                                 "weapon_rock_1", "weapon_knife_1", "weapon_torch_1"};
        static_assert(size(loadout) <= BT_SLOTS);
        s->wpn_count = owned == 2 ? size(loadout) : 2;
        for (int i = 0; i < s->wpn_count; ++i) s->wpn_id[i] = bt_weapon_id_from_name(loadout[i]);
        for (int i = 0; i < BT_NUPGRADES; ++i) {
            string stat = BT_STAT_KEYS[BT_UPGRADES[i].stat];
            if (stat == "stat_attack_speed") s->lvl_prev[0] = i + 1;
            if (stat == "stat_hp_regeneration") s->lvl_offers[0] = i + 1;
        }
    }
    s->stat_raw[BT_STAT_EVOLUTION] = evo;
    double same, shared;
    bt_wshop_preferences(s, &same, &shared);
    values["rates"] = {bits(same), bits(shared), bits(bt_loot_wanted_rate(s))};
    int mask = owned ? 3 : 0;
    bool slot = s->scalar_effect[BT_ISTR_WEAPON_SLOT_UPGRADES] > s->scalar_effect[BT_ISTR_WEAPON_SLOT];
    if (slot) bt_progress_roll_upgrade(s);
    for (int i = 0; i < 4; ++i) {
        string t = to_string(i);
        for (int j = 0; j < 3; ++j) {
            auto& row = pools[(j == 2 ? "backup" : "item" + to_string(j)) + t];
            for (int it = 0; it < BT_NITEMS; ++it)
                if (bt_progress_item_candidate(s, it, i, j == 1, j == 2, kinds, ids, mask, 0))
                    row.push_back(string("item_") + BT_ITEMS[it].name);
        }
        double draws[] = {0, 0.36, 1};
        int tier = bt_weapon_tier_clamp(s, i);
        for (int j = 0; j < 4; ++j) {
            auto& row = pools[(j == 3 ? "reserve" : "weapon" + to_string(j)) + t];
            for (int w = 0; w < BT_NWEAPONS; ++w) {
                if (!bt_wshop_weapon_pool_ok(s, w, tier)) continue;
                if (bt_wshop_weapon_ban(s, w, kinds, ids, mask, 0)) continue;
                if (j == 3 || bt_wshop_pref_ok(s, w, draws[j], same, shared))
                    row.push_back(BT_WEAPONS[w].my_id);
            }
        }
        auto& row = pools["upgrade" + t];
        if (slot && s->lvl_offers[0] == BT_UPGRADE_SLOT_OFFER) {
            row.push_back("upgrade_weapon_slot");
            continue;
        }
        for (int u = 0; u < BT_NUPGRADES; ++u)
            if (BT_UPGRADES[u].tier == i + 1 && bt_upgrade_allowed(s, u, owned != 0))
                row.push_back(BT_STAT_KEYS[BT_UPGRADES[u].stat]);
    }
}

static void loot(BtState* s, istream& in) {
    int spawned, horde, boost, harvest;
    in >> s->luck >> s->scalar_effect[BT_ISTR_CRATE_CHANCE] >> spawned >> horde
       >> s->scalar_effect[BT_ISTR_ENEMY_GOLD_DROPS] >> s->scalar_effect[BT_ISTR_INCREASE_MATERIAL_VALUE]
       >> boost >> harvest;
    s->scalar_effect[BT_ISTR_CHANCE_DOUBLE_GOLD] = boost;
    for (string name : {"baby_alien", "looter", "butcher", "invoker"}) {
        for (int i = 0; i < BT_NKINDS; ++i) {
            if (string(BT_KIND_SCENE[i]).find("/" + name + ".tscn") == string::npos) continue;
            auto k = &BT_KINDS[i];
            double gold = bt_loot_gold_chance(k, s->wave, horde);
            double amount = bt_loot_gold_value(s, 0, k->value);
            double crate = clamp(bt_loot_item_chance(s, k, spawned, s->wave), 0., 1.);
            double drop = clamp(bt_loot_consumable_chance(s, k, s->wave), 0., 1.);
            if (k->always_drop_consumables) drop = 1;
            if (!k->can_drop_consumables) drop = 0;
            values[name] = {bits(gold), bits(amount), bits(gold * min(amount, 1.)), bits(drop), bits(drop * crate),
                            bits(bt_loot_box_tier(bt_loot_is_boss(i), s->wave) == 3 ? drop * crate : 0.)};
        }
    }
    values["credit"] = {bt_material_credit(s, 3, 1), bt_material_credit(s, 3, 2),
                        bits(s->scalar_effect[BT_ISTR_CHANCE_DOUBLE_GOLD] / 100.)};
    s->materials = 500;
    s->level = 1000;
    s->xp_need = 1000000;
    bt_core_stat_add(s, 12, harvest - s->harvest);
    bt_progress_harvest(s);
    bt_progress_harvest_timer(s);
    values["harvest"] = {int(s->materials), int(s->harvest)};
}

int main() {
    string line, mode, name;
    while (getline(cin, line)) {
        istringstream in(line);
        int wave, danger;
        in >> mode >> name >> wave >> danger;
        bt_core_init(&state, 1, 0, 1, bt_character_id_from_name(name.c_str()), BT_WEAPON_NONE);
        state.wave = wave;
        state.difficulty = danger;
        bt_apply_difficulty(&state);
        values.clear();
        pools.clear();
        if (mode == "tiers") tiers(&state, in);
        if (mode == "prices") prices(&state, in);
        if (mode == "pools") candidates(&state, in);
        if (mode == "loot") loot(&state, in);
        if (mode == "tokens") tokens(&state, in);
        if (mode == "reroll") reroll(&state, in);
        cout << "{";
        string sep;
        for (auto& [key, row] : values) {
            cout << sep << '"' << key << "\":[";
            for (size_t i = 0; i < row.size(); ++i) cout << (i ? "," : "") << row[i];
            cout << "]";
            sep = ",";
        }
        for (auto& [key, row] : pools) {
            if (mode != "reroll") sort(row.begin(), row.end());
            cout << sep << '"' << key << "\":[";
            for (size_t i = 0; i < row.size(); ++i) cout << (i ? "," : "") << '"' << row[i] << '"';
            cout << "]";
            sep = ",";
        }
        cout << "}\n";
    }
}
