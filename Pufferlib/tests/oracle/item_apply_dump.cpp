#include "weapon_fields.h"
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace std;
static BtState s;
using Scalars = map<string, double>;
using Lists = map<string, vector<string>>;

static Scalars scalars() {
    Scalars v;
    for (int i = 0; i < BT_NITEM_STRS; i++)
        if (s.scalar_effect[i]) v[key(i)] = s.scalar_effect[i];
    for (int i = 0; i < BT_NSTATS; i++) {
        if (i == 11) continue;
        v[i == 14 ? "accuracy" : BT_STAT_KEYS[i]] = s.stat_raw[i];
        if (s.stat_gain[i] != 1) v[string("gain_") + BT_STAT_KEYS[i]] = (s.stat_gain[i]-1)*100;
    }
    v["hp_start_wave"] += 100;
    v["hp_start_next_wave"] += 100;
    v["harvesting_growth"] += 5;
    v["structure_attack_speed"] = s.structure_attack_speed;
    for (int i : {0,3,4,9}) {
        const char* name = i==0 ? "hp_cap" : i==3 ? "speed_cap" : i==4 ? "dodge_cap" : "crit_chance_cap";
        v[name] = s.stat_cap[i] == BT_STAT_CAP_NONE ? 99999999.0 : s.stat_cap[i];
    }
    v["max_melee_weapons"] = bt_weapon_kind_cap(&s, BT_WEAPON_KIND_MELEE);
    v["max_ranged_weapons"] = bt_weapon_kind_cap(&s, BT_WEAPON_KIND_RANGED);
    if (!v["max_turret_count"]) v["max_turret_count"] = 99999999;
    v["max_weapon_tier"] = bt_weapon_max_tier(&s);
    // burn_chance_effect.gd:13 stores a BurningData object, outside numeric/list effects.
    v.erase("burn_chance");
    for (int i = 0; i < s.n_summon_fx; ++i)
        if (BT_ITEM_EFF_ROWS[s.summon_fx[i].row].opcode == BT_ITEMEFF_LOOTWORM) v["has_lootworm"] = 1;
    return v;
}

static string json(const char* value) { return string("\"") + value + "\""; }
static string json(double value) { return to_string(value); }

template<class... Args>
static string array_of(Args... args) {
    string result = "[";
    for (const auto& field : {json(args)...}) {
        if (result.size() > 1) result += ",";
        result += field;
    }
    return result + "]";
}

static string color_hex(const char* value) {
    float r, g, b, a;
    if (sscanf(value, "Color( %f, %f, %f, %f )", &r, &g, &b, &a) != 4) return value;
    char result[9];
    snprintf(result, sizeof(result), "%02x%02x%02x%02x", (int)round(a*255), (int)round(r*255),
             (int)round(g*255), (int)round(b*255));
    return result;
}

static string resource(int opcode, int value, int scene) {
    auto obj = "{\"class\":" + json(BT_ITEMEFF_CLASS_NAME[opcode]) + ",\"value\":" + to_string(value);
    if (scene && scene != BT_ITEM_EFF_NONE) obj += ",\"scene\":" + json(key(scene));
    return obj + "}";
}

static void bucket(Lists& v, int row) {
    const auto& e = BT_ITEM_EFF_ROWS[row];
    const auto& a = bt_rvar(&s, row)[0];
    const char* name = key(e.key);
    const char* custom = key(e.custom_key);
    int n = s.bk_count[row], value = a.value, second = a.value2;
    switch (e.opcode) {
    case BT_ITEMEFF_EFFECT:
        if (e.storage == 1) v[custom].push_back(array_of(name, bt_row_sum_v(&s, row, &e)));
        else v[custom].insert(v[custom].end(), n, array_of(name, value));
        break;
    case BT_ITEMEFF_DOUBLE_VALUE:
        if (e.storage == 1) {
            v[custom].insert(v[custom].end(), n, array_of(name, value, second));
        } else if (e.storage == 0) {
            if (e.strategy != 2) value *= n;
            if (e.strategy != 1) second *= n;
            v[name].push_back(array_of(value, second));
        } else v[name].insert(v[name].end(), n, array_of(value, second));
        break;
    case BT_ITEMEFF_DOUBLE_KEY_VALUE:
        v[custom].insert(v[custom].end(), n, array_of(name, value, key(e.aux_key), second));
        break;
    case BT_ITEMEFF_CHANCE_STAT_DAMAGE:
        v[custom].insert(v[custom].end(), n, array_of(name, value, e.chance_pct, key(e.tracking_key)));
        break;
    case BT_ITEMEFF_SLOW_TIME_WHEN_BELOW_HP:
        v[name].insert(v[name].end(), n, array_of(value, second, e.hp_threshold));
        break;
    case BT_ITEMEFF_PROJECTILE:
        v[name] = {json(value * n), BT_ITEM_WSTATS[e.stats].kind == 2 ? "{\"class\":\"RangedWeaponStats\"}" : "{\"class\":\"WeaponStats\"}",
                   json(e.auto_target), json(e.projectile_cooldown)};
        break;
    case BT_ITEMEFF_PERCENT_DAMAGE: {
        auto entry = array_of(key(e.aux_key), name, value, e.duration_secs, e.max_stacks, e.max_procs, color_hex(key(e.color)).c_str());
        if (e.pct_chance != 100) entry.insert(entry.size()-1, "," + to_string(e.pct_chance*n));
        v[custom].insert(v[custom].end(), e.pct_chance == 100 ? n : 1, entry);
        break;
    }
    default:
        v[name].insert(v[name].end(), n, resource(e.opcode, value, e.scene));
    }
}

static Lists lists(const vector<int>& links) {
    Lists v;
    for (int i = 0; i < s.n_bk_active; ++i) bucket(v, s.bk_active[i]);
    for (int row : links) {
        const auto& e = BT_ITEM_EFF_ROWS[row];
        v["stat_links"].push_back(array_of(key(e.key), bt_rvar(&s,row)[0].value,
            key(e.aux_key), e.nb_stat_scaled, e.perm_stats_only));
    }
    for (int i = 0; i < s.n_exg_active; ++i) {
        auto row = s.exg_active[i];
        const auto& e = BT_ITEM_EFF_ROWS[row];
        v[key(e.key)].push_back(array_of(BT_ITEM_EXTRA_GROUP_PATH[e.extra_group], bt_row_sum_v(&s,row,&e)));
    }
    const auto& ch = BT_CHARACTERS[s.character];
    for (int i = 0; ch.explode_on_hit && i < ch.effect_count; ++i) {
        const auto& e = BT_ITEM_EFF_ROWS[BT_CHARACTER_EFFECT_ROWS[ch.effect_first + i]];
        if (e.opcode == BT_ITEMEFF_ITEM_EXPLODING && e.key == BT_ISTR_EXPLODE_ON_HIT)
            v["explode_on_hit"].insert(v["explode_on_hit"].begin(), resource(e.opcode, e.value, e.scene));
    }
    for (int i = 0; i < s.n_summon_fx; ++i) {
        const auto& fx = s.summon_fx[i];
        const auto& e = BT_ITEM_EFF_ROWS[fx.row];
        v[fx.is_pet ? "pets" : "structures"].push_back(resource(e.opcode, fx.copies, e.scene));
    }
    for (int i = 0; i < s.n_tsi; ++i)
        v["temp_stats_per_interval"].push_back(array_of(BT_STAT_KEYS[s.tsi_id[i]], s.tsi_val[i], s.tsi_interval[i], s.tsi_reset[i]));
    for (int i = 0; i < s.n_scdr; ++i)
        v["structures_cooldown_reduction"].push_back(array_of(key(s.scdr_key[i]), s.scdr_pct[i]));
    for (int i = 0; i < s.n_wss; ++i)
        v["weapon_scaling_stats"].push_back(array_of(key(s.wss_key[i]), s.wss_pct[i]));
    for (int i = 0; i < s.n_iwb; ++i)
        if (s.iwb_bucket[i] == BT_IWB_UNIQUE) v["unique_weapon_effects"].push_back(array_of(key(s.iwb_key[i]), s.iwb_val[i]));
    for (int i = 0; i < s.n_min_wcd; ++i) v["minimum_weapon_cooldowns"].push_back(json(s.min_wcd[i]));
    for (int i = 0; i < s.n_max_wcd; ++i) v["maximum_weapon_cooldowns"].push_back(json(s.max_wcd[i]));
    for (int i = 0; i < s.n_mxp; ++i) {
        auto effect = resource(BT_ITEMEFF_EFFECT_WITH_SUB_EFFECTS, s.mxp_x[i], 0);
        effect.insert(effect.size()-1, ",\"sub_effects\":[" + resource(BT_ITEMEFF_EFFECT, s.mxp_nb[i], 0) + "]");
        v["modify_every_x_projectile"].push_back(effect);
    }
    for (int i = 0; i < s.n_gwb; ++i)
        v["gain_stat_for_killed_enemies_while_burning"].insert(v["gain_stat_for_killed_enemies_while_burning"].end(),
            s.gwb_count[i], array_of(BT_STAT_KEYS[s.gwb_id[i]], s.gwb_every[i], s.gwb_gain[i], s.gwb_limit[i],
                                     s.gwb_kills[i], s.gwb_grants[i]));
    return v;
}

int main() {
    map<string,int> index;
    for (int i = 0; i < BT_NITEMS; ++i) index[string("item_") + BT_ITEMS[i].name] = i;
    string line;
    while (getline(cin, line)) {
        istringstream input(line);
        string character, weapon, item;
        input >> character >> weapon;
        int wp = weapon == "-" ? BT_WEAPON_NONE : bt_weapon_id_from_name(weapon.c_str());
        bt_core_init(&s, 1, 0, 1, bt_character_id_from_name(character.c_str()), wp);
        vector<int> links;
        while (input >> item) {
            int it = index.at(item);
            bt_apply_item(&s, it);
            for (int row = 0; row < BT_NITEM_EFF_ROWS; ++row)
                if (s.lk_count[row] && BT_ITEM_EFF_ROWS[row].item == it) links.push_back(row);
        }
        auto effects = scalars();
        printf("{\"stats\":{");
        for (int i = 0; i < BT_NSTATS; ++i)
            if (i != 11 && i != 14) printf("\"%s\":%.9g,", BT_STAT_KEYS[i], bt_core_stat_read(&s, i));
        printf("\"xp_gain\":%g,\"explosion_damage\":%g,\"stat_enemy_projectile_speed\":%g},",
               s.scalar_effect[BT_ISTR_XP_GAIN], s.scalar_effect[BT_ISTR_EXPLOSION_DAMAGE],
               effects["stat_enemy_projectile_speed"]);
        printf("\"capped\":{");
        for (int i : {0,3,4,9,BT_STAT_CURSE})
            printf("%s\"%s\":%.9g", i ? "," : "", BT_STAT_KEYS[i], bt_core_stat_capped(&s,i));
        printf("},\"weapons\":{");
        for (int i = 0; i < s.wpn_count; i++) {
            BtPlayerWeaponStats stats;
            bt_weapon_stats_resolve_slot(&s, i, &stats);
            printf("%s\"%s\":", i ? "," : "", BT_WEAPONS[s.wpn_id[i]].my_id);
            effective_fields(stats);
        }
        printf("},\"effects\":{");
        bool comma = false;
        for (const auto& [name, value] : effects) {
            if (value == 0) continue;
            printf("%s\"%s\":%.9g", comma ? "," : "", name.c_str(), value);
            comma = true;
        }
        for (auto& [name,values] : lists(links)) {
            printf("%s\"%s\":[", comma ? "," : "", name.c_str());
            for (size_t i = 0; i < values.size(); i++) printf("%s%s", i ? "," : "", values[i].c_str());
            printf("]");
            comma = true;
        }
        puts("}}");
    }
}
