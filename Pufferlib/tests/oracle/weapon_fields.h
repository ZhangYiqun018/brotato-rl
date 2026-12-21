#pragma once

#include "../../ocean/brotato/brotato_core.h"
#include <cstdio>
#include <cstring>

static const char* key(int id) {
    return id >= 0 && id < BT_NITEM_STRS ? BT_ITEM_STR_NAMES[id] : "";
}

template <class Stats>
static void weapon_fields(const Stats& s, bool ranged) {
    printf("{\"damage\":%d,\"cooldown\":%d", s.damage, s.cooldown);
#define FIELD(name) printf(",\"" #name "\":%.9g", (double)s.name)
    FIELD(min_range);
    FIELD(max_range);
    FIELD(accuracy);
    FIELD(crit_chance);
    FIELD(crit_damage);
    FIELD(knockback);
    FIELD(knockback_piercing);
    FIELD(lifesteal);
    FIELD(effect_scale);
    FIELD(recoil);
    FIELD(recoil_duration);
    FIELD(speed_percent_modifier);
    FIELD(is_healing);
    printf(",\"additional_cooldown_every_x_shots\":%d,\"additional_cooldown_multiplier\":%.9g",
           s.additional_cd_every, s.additional_cd_multiplier);
    if (ranged) {
        FIELD(nb_projectiles);
        FIELD(projectile_spread);
        FIELD(piercing);
        FIELD(piercing_dmg_reduction);
        FIELD(bounce);
        FIELD(bounce_dmg_reduction);
        FIELD(projectile_speed);
    } else {
        FIELD(alternate_attack_type);
    }
#undef FIELD
}

static void effective_fields(const BtPlayerWeaponStats& s) {
    weapon_fields(s, s.kind == BT_WEAPON_KIND_RANGED);
    printf(",\"can_have_positive_knockback\":%d,\"can_have_negative_knockback\":%d",
           s.can_pos_kb, s.can_neg_kb);
    printf(",\"scaling_stats\":[");
    for (int i = 0; i < s.n_scaling; ++i)
        printf("%s{\"stat\":\"%s\",\"ratio\":%.9g}", i ? "," : "", key(s.sc_key[i]), s.sc_ratio[i]);
    printf("]}");
}
