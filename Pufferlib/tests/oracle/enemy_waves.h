#pragma once

static void unit(const BtSpawnUnit& u, bool loot, const char* scene) {
    printf(R"({"scene":"%s","type":%d,"min_number":%d,"max_number":%d,"spawn_chance":%g,"distance":%g,"counts":[%g,%g]})",
           scene, u.type, u.min_n, u.max_n, u.chance, u.additional_min_distance_from_player,
           bt_neutral_group_number(&s, u.domain, loot, 0, u.min_n),
           bt_neutral_group_number(&s, u.domain, loot, 0, u.max_n));
}

static void group(const BtSpawnGroup& g) {
    printf(R"({"spawn_timing":%d,"spawn_chance":%g,"repeating":%d,"repeating_interval":%g,)"
           R"("reduce_repeating_interval":%g,"min_repeating_interval":%g,"area":%d,)"
           R"("spawn_edge_of_map":%d,"spawn_edge_of_map_together":%d,"spawn_at_player_vertically":%d,)"
           R"("spawn_dist_away_from_edges":%u,"is_neutral":%d,"is_boss":%d,"is_horde":%d,"is_loot":%d,)"
           R"("prevent_if_elite":%d,"prevent_if_horde":%d,"min_difficulty":%d,"max_difficulty":%d,)"
           R"("min_wave":%u,"max_wave":%u,"enabled":[%d,%d,%d],"units":[)",
           g.timing, g.chance, g.repeat, g.repeat_interval, g.reduce_interval, g.min_interval, g.area,
           g.spawn_edge_of_map, g.spawn_edge_of_map_together, g.spawn_at_player_vertically,
           g.spawn_dist_away_from_edges, g.is_neutral, g.is_boss, g.is_horde, g.is_loot,
           g.prevent_if_elite, g.prevent_if_horde, g.min_difficulty, g.max_difficulty, g.min_wave, g.max_wave,
           bt_group_enabled(&g, s.difficulty, 0, 0), bt_group_enabled(&g, s.difficulty, 1, 0),
           bt_group_enabled(&g, s.difficulty, 0, 1));
    for (int i = 0; i < g.unit_count; ++i) {
        if (i) putchar(',');
        const auto& u = *BT_ZONE_UNIT(g.zone, g.unit_first + i);
        unit(u, g.is_loot, u.domain ? BT_NEUTRAL_SCENE[u.index] : BT_KIND_SCENE[u.index]);
    }
    printf("]}");
}

static void groups(const char* name, const unsigned short* ids, int count) {
    printf("\"%s\":[", name);
    for (int i = 0; i < count; ++i) {
        if (i) putchar(',');
        group(BT_GROUPS[ids[i]]);
    }
    printf("],");
}

static void roster(const char* name, const unsigned short* ids, int count) {
    printf("\"%s\":[", name);
    for (int i = 0; i < count; ++i) printf("%s\"%s\"", i ? "," : "", BT_KIND_SCENE[ids[i]]);
    printf("],");
}

static void waves(int z, int d) {
    bt_core_init(&s, 1, z, 1, bt_character_id_from_name("character_bull"), BT_WEAPON_NONE);
    s.difficulty = d;
    bt_apply_difficulty(&s);
    bt_schedule_bosses(&s);
    bool two = BT_DIFFICULTIES[d].double_boss;
    const char* forced = two || BT_ZONE_SINGLE_BOSS[z] < 0 ? "" : BT_KIND_SCENE[s.boss_kind[0]];
    printf(R"({"elite_count":%d,"boss_count":%d,"modifier":%g,"forced":"%s","elites":[)",
           BT_ELITE_NB_BY_DIFFICULTY[d], bt_boss_count(d), bt_neutral_enemy_count_modifier(&s), forced);
    for (int i = 0; i < BT_ZONE_NELITES[z]; ++i)
        printf("%s[\"%s\",%d]", i ? "," : "", BT_KIND_SCENE[BT_ZONE_ELITES[z][i]], BT_ZONE_ELITE_CAMP[z][i]);
    printf("],\"events\":[");
    for (int i = 0; i < 3; ++i)
        printf("%s[%d,%d,%g]", i ? "," : "", BT_ELITE_BASE_WAVE + BT_ELITE_WAVE_LO[i],
               BT_ELITE_BASE_WAVE + BT_ELITE_WAVE_HI[i], BT_ELITE_FORCED_ELITE[i] ? 0 : BT_ELITE_HORDE_CHANCE);
    printf(R"(],"random":[%g,%g,%g,%g,%g,%g],"elite":)", BT_ENDLESS_EDGE_THRESHOLD,
           BT_ENDLESS_AREA_THRESHOLD, BT_ENDLESS_AREA_MIN, BT_ENDLESS_AREA_MAX,
           BT_ENDLESS_INTERVAL_MIN, BT_ENDLESS_INTERVAL_MAX);
    group(BT_ELITE_GROUP_TMPL[0]);
    printf(",\"group_template\":[");
    group(BT_ENDLESS_GROUP_TMPL[0]);
    printf("],\"unit_template\":[");
    unit(BT_ENDLESS_UNIT_TMPL[0], false, "");
    printf("],");
    groups("all", BT_ZONE_ALLWAVE_GROUPS[z], BT_ZONE_ALLWAVE_GROUPS_N[z]);
    groups("dlc", BT_ZONE_ALLZONE_GROUPS[z], BT_ZONE_ALLZONE_GROUPS_N[z]);
    groups("horde", BT_ZONE_HORDE_GROUPS[z], BT_ZONE_HORDE_GROUPS_N[z]);
    groups("loot", BT_ZONE_LOOT_GROUPS[z], BT_ZONE_LOOT_GROUPS_N[z]);
    roster("bosses", BT_ZONE_BOSSES[z], BT_ZONE_NBOSSES[z]);
    roster("endless", BT_ZONE_ENDLESS_KINDS[d > 5][z], BT_ZONE_NENDLESS_KINDS[d > 5][z]);
    printf("\"waves\":[");
    for (int i = 0; i < BT_WAVES_MAX; ++i) {
        const auto& w = BT_ZONE_WAVES[z][i];
        printf(R"(%s{"duration":%d,"max_enemies":%d,"holes":%d,"conditional":%d,"groups":[)",
               i ? "," : "", w.duration, w.max_enemies, w.spawn_holes, w.n_cond);
        for (int j = 0; j < w.n_groups; ++j) {
            if (j) putchar(',');
            const auto& g = BT_GROUPS[w.group_first + j];
            group(g.is_boss ? *bt_boss_group(z) : g);
        }
        printf("]}");
    }
    printf("],\"generated\":[");
    s.endless = 1;
    for (int n = 21; n <= 60; ++n) {
        s.wave = n;
        bt_build_live_groups(&s);
        if (s.group_overflow) std::abort();
        printf("%s[%d,%g,%d,%d,[", n == 21 ? "" : ",", bt_wave_resource_index(&s),
               bt_wave_duration(z, n), s.wave_max_enemies, bt_endless_extra_elites(n));
        int count = 0;
        for (int i = 0; i < s.n_live_groups; ++i) {
            if (s.lg_dynamic[i] != 1) continue;
            int low = s.lg_minn[i];
            int bonus = bt_endless_group_bonus(n);
            printf("%s[%d,%d,%d,%d]", count++ ? "," : "", s.lg_timing[i], low,
                   bt_endless_count_bound(low, 0) + bonus, bt_endless_count_bound(low, 1) + bonus);
        }
        printf("]]");
    }
    printf("],\"fired\":[");
    s.wave = 101;
    bt_build_live_groups(&s);
    bt_fire_groups(&s, bt_wave_duration(z, s.wave));
    for (int i = 0; i < s.n_live_groups; ++i) printf("%s%d", i ? "," : "", s.group_fired[i]);
    puts("]}");
}
