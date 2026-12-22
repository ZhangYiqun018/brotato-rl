#include "../oracle/weapon_fields.h"

static BtState state;

static void base_fields(const BtItemWeaponStats& s, bool ranged, const BtItemScaling* scaling) {
    weapon_fields(s, ranged);
    if (ranged)
        printf(",\"can_bounce\":%d,\"increase_projectile_speed_with_range\":%d",
               s.can_bounce, s.increase_proj_speed);
    else
        printf(",\"attack_type\":%d,\"deal_dmg_on_return\":%d", s.attack_type, s.deal_dmg_on_return);
    printf(",\"can_have_positive_knockback\":%d,\"can_have_negative_knockback\":%d",
           s.can_have_positive_knockback, s.can_have_negative_knockback);
    printf(",\"scaling_stats\":[");
    for (int i = 0; i < s.scaling_count; ++i) {
        const auto& pair = scaling[s.scaling_first + i];
        printf("%s{\"stat\":\"%s\",\"ratio\":%.9g}", i ? "," : "", key(pair.stat), pair.ratio);
    }
    printf("]}");
}

static void geometry(const BtWeaponGeom& g) {
    printf(",\"geom\":{\"center\":[%g,%g]", g.hit_x, g.hit_y);
    if (g.shape == BT_WEAPON_SHAPE_RECT)
        printf(",\"kind\":\"rect\",\"half\":[%g,%g]", g.hit_rect_hx, g.hit_rect_hy);
    else if (g.shape == BT_WEAPON_SHAPE_CIRCLE)
        printf(",\"kind\":\"circle\",\"radius\":%g", g.hit_circle_r);
    else printf(",\"kind\":\"none\"");
    printf(",\"sprite_x\":%g,\"sprite_y\":%g,\"sprite_off_x\":%g,\"sprite_off_y\":%g",
           g.sprite_x, g.sprite_y, g.sprite_off_x, g.sprite_off_y);
    printf(",\"muzzle_x\":%g,\"muzzle_y\":%g,\"attach_x\":%g,\"attach_y\":%g,\"range_radius\":%.9g}",
           g.muzzle_x, g.muzzle_y, g.attach_x, g.attach_y, g.range_radius);
}

static void effects(const unsigned short* rows, int count) {
    printf(",\"effects\":[");
    for (int i = 0; i < count; i++) {
        const auto& e = BT_ITEM_EFF_ROWS[rows[i]];
        printf("%s{\"class\":\"%s\",\"key\":\"%s\",\"value\":%d",
               i ? "," : "", BT_ITEMEFF_CLASS_NAME[e.opcode], key(e.key), e.value);
        if (e.stats < BT_NITEM_WSTATS) {
            const auto& stats = BT_ITEM_WSTATS[e.stats];
            printf(",\"%s\":", e.opcode == BT_ITEMEFF_PROJECTILES_ON_HIT ? "weapon_stats" : "stats");
            base_fields(stats, stats.kind == 2, BT_ITEM_SCALING);
        }
        if (e.explosion_scene && e.explosion_scene != BT_ITEM_EFF_NONE)
            printf(",\"explosion_scene\":\"%s\",\"chance\":%g,\"scale\":%g",
                   key(e.explosion_scene), e.explode_chance, e.explode_scale);
        if (e.nb_stat_scaled)
            printf(",\"stat_scaled\":\"%s\",\"nb_stat_scaled\":%d", key(e.aux_key), e.nb_stat_scaled);
        printf("}");
    }
    printf("]}");
}

static void profile(int id, const char* name, const char* character) {
    bt_core_init(&state, 1, 0, 1, bt_character_id_from_name(character), BT_WEAPON_NONE);
    if (!strcmp(name, "zero") || !strcmp(name, "mid")) {
        bt_core_stat_add(&state, 0, -5);
        bt_core_stat_add(&state, 3, -5);
        bt_core_stat_add(&state, 12, -8);
    }
    if (!strcmp(name, "mid")) {
        const int bonus[] = {40, 4, 8, 10, 12, 30, 10, 12, 14, 25, 20, 0, 0, 0, 0, 35, 10, 10, 60};
        for (int i = 0; i < 19; i++) if (bonus[i]) bt_core_stat_add(&state, i, bonus[i]);
    }
    BtPlayerWeaponStats st;
    bt_weapon_stats_resolve(&state, id, 0, 0, &st);
    printf(",\"eff_%s\":", name);
    effective_fields(st);
}

int main() {
    for (int id = 0; id < BT_NWEAPONS; id++) {
        const auto& w = BT_WEAPONS[id];
        const auto& base = BT_WEAPON_STATS[w.stats];
        printf("{\"case\":\"weapon\",\"my_id\":\"%s\",\"tier\":%d,\"kind\":%d,\"value\":%d,\"base\":",
               w.my_id, w.tier, w.kind, w.value);
        base_fields(base, w.kind == BT_WEAPON_KIND_RANGED, BT_WEAPON_SCALING);
        geometry(BT_WEAPON_GEOM[w.geom]);
        if (w.kind == BT_WEAPON_KIND_RANGED) {
            auto p = bt_weapon_proj_spec(base.projectile_scene);
            printf(",\"proj\":{\"hit_radius\":%g,\"hit_x\":%g,\"hit_y\":%g,\"rot_speed\":%g,"
                   "\"stop_delay\":%g,\"delay\":%g", p->hit_radius, p->hit_x, p->hit_y,
                   p->rot_speed, p->stop_delay, p->delay);
            if (p->hit_hx > 0)
                printf(",\"hit_half\":[%g,%g],\"beam_width\":%g", p->hit_hx, p->hit_hy, p->beam_width);
            printf("}");
        }
        profile(id, "zero", "character_well_rounded");
        profile(id, "mid", "character_well_rounded");
        profile(id, "demon", "character_demon");
        profile(id, "ranger", "character_ranger");
        profile(id, "brawler", "character_brawler");
        profile(id, "doctor", "character_doctor");
        profile(id, "romantic", "character_romantic");
        effects(BT_WEAPON_EFF_INDEX + w.fx_first, w.fx_count);
        puts("");
    }
    for (const auto& it : BT_ITEMS) {
        if (strcmp(it.name, "alien_eyes") && strcmp(it.name, "spicy_sauce")) continue;
        printf("{\"case\":\"item\",\"my_id\":\"%s\",\"tier\":%d,\"value\":%d",
               it.name, it.tier, it.price);
        effects(BT_ITEM_EFF_INDEX + it.eff_first, it.eff_count);
        puts("");
    }
}
