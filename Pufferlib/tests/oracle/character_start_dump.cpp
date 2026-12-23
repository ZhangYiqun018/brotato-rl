#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <map>
#include <vector>
#include <string>
#include <type_traits>
#include "../../ocean/brotato/brotato_core.h"

#include <stdio.h>
#include <string.h>

struct BtField { const char* name; size_t off, size; };
#include "../brotato_state_fields.inc"

static BtState S;

static const int CAPPED[] = {0, 3, 4, 9, BT_STAT_CURSE};

static void json_str(const char* s) {
    putchar('"');
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') putchar('\\');
        putchar(*s);
    }
    putchar('"');
}

static void slot_trace(unsigned short ch) {
    if (ch == BT_CHARACTER_BABY) {
        S.phase = 2;
        S.level = 25;
        S.pending_upgrades = 24;
        bt_progress_roll_upgrade(&S);
        for (int i = 0; i < 24; i++) {
            int n = 0;
            for (int j = 0; j < 4; j++) n += bt_lvl_offer_present(&S, j);
            if (n == 1) bt_progress_choose_upgrade(&S, 0);
            float obs[BT_OBS_SIZE];
            bt_core_observe(&S, obs);
            int cap = bt_weapon_slot_cap(&S);
            if (cap != S.weapon_slot_limit || obs[140] != cap / 6.0f) cap = -1;
            printf("%s[%d,%d]", i ? "," : "", n, cap);
        }
        return;
    }
    if (ch != BT_CHARACTER_MULTITASKER && ch != BT_CHARACTER_SURVIVOR) return;
    unsigned short weapon = S.wpn_id[0];
    for (int i = 0; i < 24 && bt_weapon_slot_available(&S, weapon); i++) {
        if (ch == BT_CHARACTER_SURVIVOR) {
            S.phase = 2;
            S.pending_items = 1;
            S.pending_item_kind[0] = BT_CONS_ITEM_BOX;
            bt_progress_next_crate_offer(&S);
            if (S.crate_kind != BT_SHOP_WEAPON || !bt_action_legal(&S, BT_ACT_CRATE_TAKE)) break;
            weapon = S.crate_id;
            bt_progress_choose_upgrade(&S, BT_ACT_CRATE_TAKE);
            if (S.wpn_id[S.wpn_count - 1] != weapon) break;
        } else {
            if (bt_weapon_buy(&S, weapon, 0, 0.0f) < 0) break;
        }
        float dmg = ch == BT_CHARACTER_MULTITASKER ? bt_core_stat_read(&S, 5) : 0;
        printf("%s[%d,%d,%.6g]", i ? "," : "", (int)S.wpn_count,
               bt_weapon_slot_cap(&S) - (int)S.wpn_count, (double)dmg);
    }
}

using namespace std;
using Lists = map<string, vector<string>>;

static string quote(const string& x) { return "\"" + x + "\""; }
static string json(const string& x) { return quote(x); }
static string json(const char* x) { return quote(x); }
template<class T> static string json(T x) { return to_string(x); }

static string json_array(const vector<string>& xs) {
    string out = "[";
    for (const auto& x : xs) {
        if (out.size() > 1) out += ',';
        out += x;
    }
    return out + "]";
}

template<class... T> static string row(T... xs) {
    return json_array({json(xs)...});
}

template<class T> static void object(const map<string, T>& values) {
    putchar('{');
    bool first = true;
    for (const auto& [name, value] : values) {
        if (!first) putchar(',');
        first = false;
        json_str(name.c_str());
        if constexpr (is_same_v<T, vector<string>>) printf(":%s", json_array(value).c_str());
        else printf(":%.9g", double(value));
    }
    putchar('}');
}

static const char* key(int i) { return BT_ITEM_STR_NAMES[i]; }
static string item(int i) { return string("item_") + BT_ITEMS[i].name; }
static const char* stat(int i) { return i == BT_CHARACTER_STAT_NONE ? "materials" : BT_STAT_KEYS[i]; }

static void profile(const BtCharacterDef& d, Lists& lists) {
    printf(",\"name\":\"%s\",\"complete\":%d", d.name, d.complete);
    printf(",\"restrictions\":%s", row(d.no_melee_weapons, d.no_ranged_weapons,
            d.min_weapon_tier, d.max_weapon_tier, d.hp_shop, d.next_level_xp_pct).c_str());
    for (int i = 0; i < d.start_count; ++i) {
        auto id = BT_CHARACTER_START_IDS[d.start_first + i];
        if (id >= BT_NWEAPONS || strcmp(BT_WEAPONS[id].my_id, bt_character_start_name(S.character, i)))
            exit(4);
        lists["starting_weapons"].push_back(row(BT_WEAPONS[id].my_id, bt_character_start_type(S.character, i)));
    }
    for (int i = 0; i < d.stat_count; ++i) {
        const auto& r = BT_CHARACTER_STATS[d.stat_first + i];
        lists["mods"].push_back(row(stat(r.stat), r.kind, r.value));
    }
    for (int i = 0; i < d.effect_count; ++i) {
        const auto& r = BT_ITEM_EFF_ROWS[BT_CHARACTER_EFFECT_ROWS[d.effect_first + i]];
        lists["rows"].push_back(row(key(r.key), key(r.custom_key), r.value));
    }
    for (int i = 0; i < d.ban_count; ++i)
        lists["banned_items"].push_back(quote(item(BT_CHARACTER_BAN_ITEMS[d.ban_first + i])));
    for (int i = 0; i < BT_NITEM_GROUPS; ++i)
        if (d.ban_group_mask & (1u << i)) lists["banned_item_groups"].push_back(quote(BT_ITEM_GROUP_NAME[i]));
    for (int i = 0; i < d.want_count; ++i)
        lists["wanted_tags"].push_back(quote(key(BT_CHARACTER_WANT_TAGS[d.want_first + i])));
    for (int i = 0; i < BT_NSTATS; ++i) {
        if (d.ban_meca_stats & (1u << i)) lists["banned_meca_stats"].push_back(quote(stat(i)));
        if (BT_CHARACTER_BANNED_UPGRADES[S.character] & (1u << i))
            lists["banned_upgrades"].push_back(quote(string("upgrade_") + (stat(i) + 5)));
    }
    const char* consumables[] = {"meca_consumable_fruit", "mutant_consumable_fruit",
                                 "mutation_consumable_fruit", "meca_parts_consumable"};
    for (int i = 0; i < 4; ++i)
        if (d.ban_consumables & (1u << i)) lists["banned_consumables"].push_back(quote(consumables[i]));
    for (int i = 0; i < d.start_item_count; ++i)
        lists["start_items"].push_back(quote(item(BT_CHARACTER_START_ITEMS[d.start_item_first + i])));
    for (int i = 0; i < d.start_item_cursed_count; ++i)
        lists["start_curses"].push_back(json(BT_CHARACTER_START_ITEM_CURSED[d.start_item_cursed_first + i]));
    for (int i = 0; i < d.start_effect_weapon_count; ++i)
        lists["effect_weapons"].push_back(quote(BT_WEAPONS[BT_CHARACTER_START_EFFECT_WEAPONS[d.start_effect_weapon_first + i]].my_id));
    if (d.link_target != BT_CHARACTER_STAT_NONE)
        lists["first_link"].push_back(row(stat(d.link_target), d.link_value, stat(d.link_source), d.link_nb, d.link_perm_only));
    if (d.convert_pct)
        lists["conversions"].push_back(row(stat(d.convert_from), stat(d.convert_to),
            d.convert_pct, d.convert_value, d.convert_to_value));
    if (d.half_convert_pct)
        lists["conversions"].push_back(row(stat(d.half_convert_from), stat(d.half_convert_to),
            d.half_convert_pct, d.half_convert_value, d.half_convert_to_value));
    if (d.explode_on_hit)
        lists["explode"].push_back(row(d.explode_scale_missing_hp, d.explode_damage, d.explode_range,
            d.explode_chance, d.explode_scale, d.explode_crit_chance, d.explode_crit_damage, d.explode_dmg_scale));
}

static void state(Lists& lists) {
    map<string, double> fx, links, temporary;
    for (int i = 0; i < BT_NSTATS; ++i)
        if (S.temp_stat[i]) temporary[stat(i)] = S.temp_stat[i];
    printf(",\"temporary\":"); object(temporary);
    printf(",\"counts\":%s", row(S.iwb_count[0], S.iwb_count[1], S.iwb_count[2], S.iwb_count[3]).c_str());
    map<string, double> derived = {
        {"stat_hp_regeneration", S.regen}, {"stat_speed", S.speed_pct},
        {"stat_percent_damage", S.dmg_pct}, {"stat_melee_damage", S.melee},
        {"stat_ranged_damage", S.ranged}, {"stat_elemental_damage", S.elemental},
        {"stat_luck", S.luck}, {"stat_harvesting", S.harvest}, {"stat_curse", S.curse},
        {"stat_attack_speed", S.attack_speed}, {"stat_engineering", S.engineering},
        {"stat_lifesteal", S.lifesteal}, {"stat_range", S.range_stat}
    };
    printf(",\"derived\":"); object(derived);
    printf(",\"cached\":%s", row(S.armor, S.dodge, S.accuracy, S.dmg_stat, S.crit, S.crit_dmg,
                                 S.p_speed_pct, S.structure_attack_speed).c_str());
    printf(",\"generation\":%s", row(S.generation.map_size, S.generation.trees_start_wave,
            S.generation.dig_sites, S.generation.poacher_count[0], S.generation.poacher_materials_modifier[0]).c_str());
    printf(",\"terrain\":%s", row(bt_generation_map_width(&S), bt_generation_map_height(&S),
                                  S.dig_site_n, S.poacher_zone_n).c_str());
    for (int i = 0; i < S.n_iwb_app; ++i)
        lists["applied"].push_back(row(key(S.iwb_app_key[i]), S.iwb_app_delta[i]));
    printf(",\"starting_weapon\":");
    json_str(S.starting_weapon == BT_WEAPON_NONE ? "-" : BT_WEAPONS[S.starting_weapon].my_id);
    printf(",\"live\":%s", row(S.hp, S.p_max_hp, S.p_armor, S.p_dodge, bt_player_move_speed(&S),
           S.hit_prot, S.regen_timer).c_str());
    vector<string> mapping;
    for (auto wave : S.time_shifter_wave_mapping) if (wave) mapping.push_back(json(wave));
    printf(",\"mapping\":%s", json_array(mapping).c_str());
    vector<string> upgrades;
    for (int tier = 0; tier < 4; ++tier) {
        vector<string> choices;
        for (int i = 0; i < BT_NUPGRADES; ++i)
            if (BT_UPGRADES[i].tier == tier + 1 && bt_upgrade_allowed(&S, i, 0))
                choices.push_back(quote(stat(BT_UPGRADES[i].stat)));
        sort(choices.begin(), choices.end());
        upgrades.push_back(json_array(choices));
    }
    printf(",\"upgrades\":%s", json_array(upgrades).c_str());
    for (int i = 0; i < BT_NITEM_STRS; ++i)
        if (S.scalar_effect[i] && i != BT_ISTR_BURN_CHANCE) fx[key(i)] = S.scalar_effect[i];
    for (int i = 0; i < BT_NSTATS; ++i) {
        const char* name = i == 14 ? "accuracy" : stat(i);
        fx[name] = S.stat_raw[i];
        fx[string("gain_") + name] = (S.stat_gain[i] - 1) * 100;
        if (S.link_stat[i]) links[name] = S.link_stat[i];
    }
    fx["gain_explosion_damage"] = (S.gain_explosion_damage - 1) * 100;
    fx["gain_bounce_damage"] = (S.gain_bounce_damage - 1) * 100;
    fx["gain_piercing_damage"] = (S.gain_piercing_damage - 1) * 100;
    fx["gain_damage_against_bosses"] = (S.gain_damage_against_bosses - 1) * 100;
    fx["bonus_non_elemental_damage_against_burning_targets"] = S.character_burning_target_bonus;
    fx["burn_weapon_give_primitive_bonus"] = S.character_burn_primitive_bonus;
    fx["structure_attack_speed"] = S.structure_attack_speed - S.character_structure_attack_speed_link;
    fx["xp_gain"] -= S.character_xp_gain_link;
    fx["explosion_size"] -= S.character_explosion_size_link;
    links["xp_gain"] = S.character_xp_gain_link;
    links["explosion_size"] = S.character_explosion_size_link;
    links["structure_attack_speed"] = S.character_structure_attack_speed_link;
    fx["harvesting_growth"] += 5;
    fx["hp_start_wave"] += 100;
    fx["hp_start_next_wave"] += 100;
    fx["max_melee_weapons"] = bt_weapon_kind_cap(&S, BT_WEAPON_KIND_MELEE);
    fx["max_ranged_weapons"] = bt_weapon_kind_cap(&S, BT_WEAPON_KIND_RANGED);
    fx["dodge_cap"] = S.stat_cap[4];
    fx["hp_cap"] = S.stat_cap[0];
    fx["speed_cap"] = S.stat_cap[3];
    fx["crit_chance_cap"] = S.stat_cap[9];
    printf(",\"curse_factor\":%.9g", double(S.curse_maxmod));
    printf(",\"hp\":%g,\"max_hp\":%g,\"xp_need\":%.9g,\"level\":%d,\"gold\":%g,\"free_slots\":%d",
           double(S.hp), double(S.max_hp), double(S.xp_need), int(S.level), double(S.materials),
           bt_weapon_slot_cap(&S) - int(S.wpn_count));
    printf(",\"fog\":%s,\"burn\":%s", row(S.wave_fog, S.scalar_effect[BT_ISTR_FOG_VISIBILITY]).c_str(),
           row(S.burn_chance, S.scalar_effect[BT_ISTR_BURN_CHANCE], S.burn_dur, S.burn_dmg).c_str());
    printf(",\"counters\":%s", row(S.gold_step_count, S.bonus_gold_total, S.meca_parts, S.pending_mutations,
           S.evo_mut_misses, S.evo_meca_misses, S.curse_locked_shop_items_pity).c_str());
    if (S.character_fire_puddle_chance)
        lists["puddle"].push_back(row(S.character_fire_puddle_chance, BT_ITEM_BURNING[S.character_fire_puddle_burning].damage));
    map<string, int> sets;
    for (int i = 0; i < BT_NWEAPON_SETS; ++i)
        if (S.wpn_set_tier[i] != 255) sets[key(BT_WEAPON_SETS[i].my_id)] = S.wpn_set_tier[i];
    printf(",\"sets\":"); object(sets);
    for (int i = 0; i < BT_NITEMS; ++i) {
        for (int j = 0; j < S.item_cursed_owned[i]; ++j) lists["cursed_items"].push_back(quote(item(i)));
        for (int j = 0; j < S.item_mutant_owned[i]; ++j) lists["mutant_items"].push_back(quote(item(i)));
    }
    for (int i = 0; i < S.n_summon_fx; ++i) {
        const auto& f = S.summon_fx[i];
        fx["has_lootworm"] += f.opcode == BT_ITEMEFF_LOOTWORM;
        lists[f.is_pet ? "pets" : "structures"].push_back(quote(key(BT_ITEM_EFF_ROWS[f.row].scene)));
    }
    for (int i = 0; i < S.n_sip; ++i) lists["specific_items_price"].push_back(row(key(S.sip_key[i]), S.sip_val[i]));
    for (int i = 0; i < S.n_wss; ++i) lists["weapon_scaling_stats"].push_back(row(key(S.wss_key[i]), S.wss_pct[i]));
    for (int i = 0; i < S.n_wcb; ++i) {
        if (S.wcb_key[i] == BT_ISTR_WEAPON_CLASS_NAVAL)
            lists["bonus_weapon_class_damage_against_cursed_enemies"].push_back(row(key(S.wcb_key[i]), S.wcb_val[i]));
        else lists["weapon_class_bonus"].push_back(row(key(S.wcb_set[i]), key(S.wcb_key[i]), S.wcb_val[i]));
    }
    for (int i = 0; i < S.n_wtb; ++i) lists["weapon_type_bonus"].push_back(row(S.wtb_type[i], key(S.wtb_key[i]), S.wtb_val[i]));
    for (int i = 0; i < S.remove_shop_tag_count; ++i) lists["remove_shop_items"].push_back(quote(key(S.remove_shop_tags[i])));
    if (S.guaranteed_bait_count) lists["guaranteed_shop_items"].push_back(row("item_bait", S.guaranteed_bait_count));
    const char* buckets[] = {"unique_weapon_effects", "additional_weapon_effects", "tier_i_weapon_effects", "tier_iv_weapon_effects"};
    for (int i = 0; i < S.n_iwb; ++i) lists[buckets[S.iwb_bucket[i]]].push_back(row(key(S.iwb_key[i]), S.iwb_val[i]));
    if (S.gold_step_interval) lists["gain_stat_for_every_step_after_equip"].push_back(row("gold", S.gold_step_value, S.gold_step_interval));
    for (int i = 0; i < S.n_gwb; ++i)
        lists["gain_stat_for_killed_enemies_in_zone"].push_back(row(stat(S.gwb_id[i]), S.gwb_every[i], S.gwb_gain[i], S.gwb_limit[i], S.gwb_kills[i], S.gwb_grants[i]));
    for (int i = 0; i < BT_NITEM_EFF_ROWS; ++i) {
        const auto& e = BT_ITEM_EFF_ROWS[i];
        for (int j = 0; j < S.lk_count[i]; ++j)
            lists["stat_links"].push_back(row(key(e.key), e.value, key(e.aux_key), e.nb_stat_scaled, e.perm_stats_only));
        for (int j = 0; j < S.bk_count[i]; ++j) {
            auto& bucket = lists[key(e.custom_key ? e.custom_key : e.key)];
            if (e.opcode == BT_ITEMEFF_EFFECT) bucket.push_back(row(key(e.key), e.value));
            else if (e.opcode == BT_ITEMEFF_DOUBLE_VALUE || e.opcode == BT_ITEMEFF_CHARM) bucket.push_back(row(key(e.key), e.value, e.value2));
            else if (e.opcode == BT_ITEMEFF_CHANCE_STAT_DAMAGE)
                bucket.push_back(row(key(e.key), e.value, e.chance_pct, key(e.tracking_key)));
            else if (e.opcode == BT_ITEMEFF_PERCENT_DAMAGE)
                bucket.push_back(row(key(e.aux_key), key(e.key), e.value, e.duration_secs, e.max_stacks, e.max_procs, key(e.color)));
            else bucket.push_back(json(e.value));
        }
    }
    if (S.bonus_gold_convert_row != BT_ITEM_EFF_NONE)
        lists["convert_bonus_gold"].push_back(json(BT_ITEM_EFF_ROWS[S.bonus_gold_convert_row].value));
    printf(",\"links\":"); object(links);
    printf(",\"effects\":"); object(fx);
    printf(",\"lists\":"); object(lists);
}

static void changed_fields() {
    static BtState reference;
    static bool ready = false;
    if (!ready) {
        reference = S;
        ready = true;
    }
    const auto* a = reinterpret_cast<const unsigned char*>(&reference);
    const auto* b = reinterpret_cast<const unsigned char*>(&S);
    vector<string> changed;
    for (const auto& field : BT_FIELDS)
        if (memcmp(a + field.off, b + field.off, field.size))
            changed.push_back(quote(field.name));
    printf(",\"changed\":%s", json_array(changed).c_str());
}

static void start(unsigned short ch, unsigned short wp, int seed) {
    bt_core_configure(&S, seed, 0, 1, ch, wp, 1);
    S.difficulty = 6;
    S.invulnerable = 1;
    bt_core_reset(&S);
}

static void shop() {
    vector<string> runtime;
    for (int i = 0; i < S.wpn_count; ++i) {
        int attack = bt_weapon_kind(S.wpn_id[i]) == BT_WEAPON_KIND_MELEE ? S.wpn_melee_atk[i] : -1;
        runtime.push_back(row(attack, S.wpn_cd[i]));
    }
    printf(",\"weapon_runtime\":%s", json_array(runtime).c_str());
    float obs[BT_OBS_SIZE], reward, terminal;
    for (int frame = 0; frame < 3000 && S.phase != 1; ++frame) {
        int action = S.phase == 2 && S.crate_kind ? BT_ACT_CRATE_RECYCLE : BT_ACT_HOLD;
        bt_core_step(&S, action, obs, &reward, &terminal);
        if (terminal) break;
    }
    if (S.phase != 1 || S.wave != 1) {
        fprintf(stderr, "%s: phase %d wave %d\n", BT_CHARACTERS[S.character].name, S.phase, S.wave);
        exit(3);
    }
    int slots = 0, locked = 0;
    vector<string> lockable, kinds;
    for (int i = 0; i < 4; ++i) {
        slots += (S.shop_available >> i) & 1;
        locked += S.shop_locked[i] != 0;
        kinds.push_back(quote(S.shop_kind[i] == BT_SHOP_WEAPON ? "weapon" : "item"));
        lockable.push_back(json(bt_action_legal(&S, BT_ACT_LOCK0 + i)));
    }
    printf(",\"shop\":{\"wave\":%d,\"slots\":%d,\"reroll\":%d,\"free\":%d,\"steals\":%d,"
           "\"tokens\":%d,\"locked\":%d,\"lockable\":%s", S.wave, slots, int(S.shop_reroll_price),
           S.free_rerolls_remaining, S.shop_item_steals, S.ban_tokens, locked, json_array(lockable).c_str());
    printf(",\"initial_kinds\":%s", json_array(kinds).c_str());
    map<string, int> rules, prices;
    for (int i : {BT_ISTR_ITEMS_PRICE, BT_ISTR_WEAPONS_PRICE, BT_ISTR_REROLL_PRICE, BT_ISTR_HP_SHOP,
                  BT_ISTR_MINIMUM_WEAPONS_IN_SHOP, BT_ISTR_EFFECT_NO_WEAPON_IN_SHOP,
                  BT_ISTR_NO_MELEE_WEAPONS, BT_ISTR_NO_RANGED_WEAPONS, BT_ISTR_MIN_WEAPON_TIER,
                  BT_ISTR_MAX_WEAPON_TIER, BT_ISTR_NO_DUPLICATE_WEAPONS, BT_ISTR_DISABLE_ITEM_LOCKING,
                  BT_ISTR_LOCK_CURRENT_WEAPONS, BT_ISTR_DESTROY_WEAPONS, BT_ISTR_BOOSTED_WANTED_ITEM_TAG})
        rules[key(i)] = int(S.scalar_effect[i]);
    rules["inflation_modifier"] = BT_DIFFICULTIES[S.difficulty].inflation_modifier;
    for (int i = 0; i < BT_NITEMS; ++i) prices[item(i)] = int(bt_wshop_price_units(&S, BT_SHOP_ITEM, i));
    for (int i = 0; i < BT_NWEAPONS; ++i) prices[BT_WEAPONS[i].my_id] = int(bt_wshop_price_units(&S, BT_SHOP_WEAPON, i));
    printf(",\"evolution\":%d", int(S.stat_raw[BT_STAT_EVOLUTION]));
    Lists pools;
    for (int tier = 0; tier < 4; ++tier) {
        int evolution = int(S.stat_raw[BT_STAT_EVOLUTION]);
        for (int sample : {0, -3, -2, 2, 3}) {
            string context = sample ? to_string(sample) : "actual";
            S.stat_raw[BT_STAT_EVOLUTION] = sample ? sample : evolution;
            for (int wanted = 0; wanted <= 1; ++wanted) {
                auto& ids = pools[context + ":item" + to_string(wanted) + to_string(tier)];
                for (int i = 0; i < BT_NITEMS; ++i)
                    if (bt_progress_item_candidate(&S, i, tier, wanted, 0, S.shop_kind, S.shop_id, 0, 0))
                        ids.push_back(quote(item(i)));
                sort(ids.begin(), ids.end());
            }
        }
        S.stat_raw[BT_STAT_EVOLUTION] = evolution;
        auto& ids = pools["weapon" + to_string(tier)];
        for (int i = 0; i < BT_NWEAPONS; ++i)
            if (bt_wshop_weapon_pool_ok(&S, i, bt_weapon_tier_clamp(&S, tier)) &&
                !bt_wshop_weapon_ban(&S, i, S.shop_kind, S.shop_id, 0, 0))
                ids.push_back(quote(BT_WEAPONS[i].my_id));
        sort(ids.begin(), ids.end());
    }
    printf(",\"pools\":"); object(pools);
    printf(",\"rules\":"); object(rules);
    printf(",\"prices\":"); object(prices);
    printf(",\"offers\":[");
    for (int sample = 0; sample < 96; ++sample) {
        bt_rng_seed(&S.rng, 1009 + sample * 7919);
        bt_rng_seed(&S.utils_rng, 1009 + sample * 7919);
        S.shop_available = 0;
        bt_progress_roll_shop(&S, 0);
        vector<string> offers;
        for (int i = 0; i < 4; ++i) {
            if (!(S.shop_available & (1 << i))) continue;
            auto id = S.shop_id[i];
            bool weapon = S.shop_kind[i] == BT_SHOP_WEAPON;
            offers.push_back(row(weapon ? string(BT_WEAPONS[id].my_id) : item(id),
                                 weapon ? bt_weapon_tier(id) : BT_ITEMS[id].tier,
                                 S.shop_cursed[i], S.shop_meca[i], 0));
        }
        printf("%s%s", sample ? "," : "", json_array(offers).c_str());
    }
    printf("]}");
}


int main(void) {
    char ch_name[128], wp_name[128], shop_name[128];
    while (scanf("%127s %127s %127s", ch_name, wp_name, shop_name) == 3) {
        unsigned short ch = bt_character_id_from_name(ch_name);
        if (strcmp(BT_CHARACTERS[ch].id, ch_name) != 0 ||
            !BT_CHARACTERS[ch].oracle_supported) {
            printf("{\"character\":");
            json_str(ch_name);
            printf(",\"supported\":0}\n");
            continue;
        }
        unsigned short wp = strcmp(wp_name, "-") == 0 ? (unsigned short)BT_WEAPON_NONE : bt_weapon_id_from_name(wp_name);
        memset(&S, 0, sizeof S);
        start(ch, wp, 1);
        printf("{\"character\":");
        json_str(ch_name);
        printf(",\"supported\":1,\"stats\":{");
        for (int i = 0; i < BT_NSTATS; i++) {
            if (i == 14) continue;
            printf("%s", i ? "," : "");
            json_str(BT_STAT_KEYS[i]);
            printf(":%.6g", (double)bt_core_stat_read(&S, i));
        }
        printf(",\"xp_gain\":%.6g,\"explosion_damage\":%.6g",
               (double)S.scalar_effect[BT_ISTR_XP_GAIN],
               (double)S.scalar_effect[BT_ISTR_EXPLOSION_DAMAGE]);
        printf("},\"capped\":{");
        for (int k = 0; k < (int)(sizeof(CAPPED) / sizeof(CAPPED[0])); k++) {
            printf("%s", k ? "," : "");
            json_str(BT_STAT_KEYS[CAPPED[k]]);
            printf(":%.6g", (double)bt_core_stat_capped(&S, CAPPED[k]));
        }
        printf("},\"weapons\":[");
        for (int w = 0; w < (int)S.wpn_count; w++) {
            printf("%s{\"id\":", w ? "," : "");
            json_str(BT_WEAPONS[S.wpn_id[w]].my_id);
            printf(",\"tier\":%d,\"cursed\":%d,\"meca\":%d}", S.wpn_tier[w], S.wpn_cursed[w], S.wpn_meca[w]);
        }
        printf("],\"items\":[");
        int first = 1;
        for (int it = 0; it < BT_NITEMS; it++) {
            for (int n = 0; n < (int)S.item_owned[it]; n++) {
                printf("%s\"item_%s\"", first ? "" : ",", BT_ITEMS[it].name);
                first = 0;
            }
        }
        printf("],\"weapon_slots\":%d,\"weapon_slot_limit\":%d,\"slot_trace\":[",
               (int)BT_CHARACTERS[ch].weapon_slots, (int)S.weapon_slot_limit);
        static BtState initial;
        initial = S;
        slot_trace(ch);
        S = initial;
        printf("]");
        Lists lists;
        changed_fields();
        profile(BT_CHARACTERS[ch], lists);
        state(lists);
        if (strcmp(wp_name, shop_name)) start(ch, bt_weapon_id_from_name(shop_name), 1);
        shop();
        vector<string> rolls;
        if (!lists["cursed_items"].empty()) {
            for (int i = 0; i < 64; ++i) {
                start(ch, wp, i + 101);
                rolls.push_back(json(S.scalar_effect[BT_ISTR_CURSE_LOCKED_ITEMS]));
            }
        }
        printf(",\"curse_rolls\":%s}\n", json_array(rolls).c_str());
    }
    return 0;
}
