/* tests/test_brotato_characters.cpp
 *
 * Source-backed tests for the selectable character profiles and their runtime
 * (ocean/brotato/brotato_characters.h + brotato_character_runtime.h):
 *   items/characters/bull/bull_effect_1..5.tres     +20 max_hp / +15 regen /
 *       +10 armor, gain_stat_hp_regeneration +50%, explode_on_hit,
 *       weapon_slot REPLACE 0
 *   items/characters/knight/knight_effect_1..5,7    melee +2 per armor,
 *       +3 armor, no_ranged_weapons=1, min_weapon_tier=1, gain cuts
 *   items/characters/demon/demon_effect_1..2        hp_shop, 50% of gold ->
 *       max_hp in chunks of 13 at the end of a wave
 *   utils.gd:559-588 / run_data.gd:1428-1439        conversion + currency
 *   linked_stats.gd:12-78                           the Knight link
 *
 * Build and run:
 *     c++ -O2 -o build/test_brotato_characters tests/test_brotato_characters.cpp -lm
 *     ./build/test_brotato_characters
 *
 * Exit code 0 = all checks passed.
 */

#include "../ocean/brotato/brotato_core.h"
#include "../ocean/brotato/brotato_character_runtime.h"

#include <initializer_list>
#include <stdio.h>
#include <string.h>

#define BT_START_WEAPON_NONE ((unsigned short)0xFFFFu)   /* BT_WEAPON_NONE */

static int g_failures = 0;
static int g_checks = 0;

static void check(int cond, const char* msg) {
    g_checks++;
    if (!cond) { g_failures++; printf("  FAIL: %s\n", msg); }
}
static void check_near(float got, float want, float tol, const char* msg) {
    g_checks++;
    if (!(bt_fabsf(got - want) <= tol)) {
        g_failures++;
        printf("  FAIL: %s (got %.6f want %.6f tol %g)\n", msg, got, want, tol);
    }
}

/* BtState embeds two physics worlds; keep the big state static. */
static BtState A;

/* The BT_ITEMS index whose host-only name matches `name` (icon-name form, no
 * `item_` prefix), or -1. */
static int item_by_name(const char* name) {
    for (int i = 0; i < BT_NITEMS; i++) {
        const char* n = BT_ITEMS[i].name;
        int k = 0;
        while (n[k] != 0 && n[k] == name[k]) k++;
        if (n[k] == 0 && name[k] == 0) return i;
    }
    return -1;
}

/* The first item carrying interned tag `tag`. */
static int item_with_tag(unsigned short tag) {
    for (int i = 0; i < BT_NITEMS; i++) {
        BT_CONST_PTR(BtItem) it = &BT_ITEMS[i];
        for (int t = 0; t < (int)it->tag_count; t++)
            if (BT_ITEM_TAGS[it->tag_first + t] == tag) return i;
    }
    return -1;
}

static void init(unsigned short character) {
    bt_core_init(&A, 5000u + character, 0, 1, character, BT_START_WEAPON_NONE);
}

static void init_weapon(unsigned short character, unsigned short starting_weapon) {
    bt_core_init(&A, 5100u + character, 0, 1, character, starting_weapon);
}

static void movement_step_effects(void) {
    float obs[BT_OBS_SIZE], reward, terminal;
    init(BT_CHARACTER_HIKER);
    float gold_before = A.materials;
    for (int i = 0; i < 240 && !A.done; i++) {
        reward = 0.0f; terminal = 0;
        bt_core_step(&A, 3, obs, &reward, &terminal);
        for (int m = 0; m < A.mat_used; m++) A.matalive[m] = 0;
        A.matcount = 0;
    }
    // unit.gd:176–195、for_every_step_effect_behavior.gd:25–33，向右抵墙后位移不足十步。
    check_near(A.materials - gold_before, 0.0f, 0.0f, "撞墙后移动动画不会额外发放材料");
    check(A.movement_steps > 7 && A.movement_steps < 8, "从场地中心走到右墙的有效步数");

    // hiker_effect_0.tres、hiker_effect_1.tres:7–14，hiking_stick_effect_0.tres:16–24。
    init_weapon(BT_CHARACTER_HIKER, BT_WEAPON_IDX_WEAPON_HIKING_STICK_1);
    A.invulnerable = 1;
    A.wave_ovr = 30;
    bt_core_reset(&A);
    gold_before = A.materials;
    float stick_range = A.stat_raw[18], max_before = A.stat_raw[0];
    const int walk[] = {3, 5, 7, 1};
    for (int i = 0; i < 1441; ++i) {
        bt_core_step(&A, walk[(i / 90) % 4], obs, &reward, &terminal);
        for (int m = 0; m < A.mat_used; ++m) A.matalive[m] = 0;
        A.matcount = 0;
        if (i == 178) check(A.materials == gold_before, "十步之前不发放材料");
        if (i == 179) check(A.materials == gold_before + 6, "十步增加六份材料");
        if (i == 1258) check(A.stat_raw[18] == stick_range, "七十步之前射程保持不变");
        if (i == 1438) check(A.stat_raw[0] == max_before, "八十步之前最大生命保持不变");
    }
    check(A.stat_raw[18] == stick_range + 1 && A.wpn_tracked[0] == 1, "一级登山杖每七十步增加一点射程");
    check(A.stat_raw[0] == max_before + 1, "八十步增加一点最大生命");
    bt_progress_end_wave(&A);
    check(A.movement_steps == 0 && A.gold_step_count == 0, "波末丢弃未完成的步数");
    // hiking_stick_2_effect_0.tres:16–24，dlc_1_data.gd:195–196、432–448。
    check(bt_weapon_upgrade(&A, 0) >= 0 && A.step_weapon_count == 1, "升级后只保留一份步数效果");
    stick_range = A.stat_raw[18];
    bt_weapon_step_effects(&A, 60);
    check(A.stat_raw[18] == stick_range + 1, "二级登山杖每六十步增加一点射程");
    bt_weapon_remove_all(&A);
    check(A.step_weapon_count == 0, "移除登山杖后停止累计武器效果");
    init(BT_CHARACTER_WELL_ROUNDED);
    check(bt_weapon_add(&A, BT_WEAPON_IDX_WEAPON_HIKING_STICK_1, 1, 0.25f) == 0, "装备诅咒登山杖");
    stick_range = A.stat_raw[18];
    bt_weapon_step_effects(&A, 55);
    check(A.stat_raw[18] == stick_range, "诅咒登山杖未到阈值时不增加射程");
    bt_weapon_step_effects(&A, 56);
    check(A.stat_raw[18] == stick_range + 1, "加成 25% 时七十步缩短至五十六步");
    A.wave_ovr = 0;

    init(BT_CHARACTER_BULL);
    gold_before = A.materials;
    for (int i = 0; i < 240 && !A.done; i++) {
        reward = 0.0f; terminal = 0;
        bt_core_step(&A, 3, obs, &reward, &terminal);
        for (int m = 0; m < A.mat_used; m++) A.matalive[m] = 0;
        A.matcount = 0;
    }
    check_near(A.materials - gold_before, 0.0f, 0.0f,
               "gold control without the effect does not add step materials");
}

static void material_pickup_effects(void) {
    printf("[19] material and fruit character effects\n");
    float obs[BT_OBS_SIZE], reward, hp;
    float terminal;

    // farmer_effect_1.tres:7–9、farmer_effect_2b.tres:7–11、player.gd:1074–1092。
    init(BT_CHARACTER_FARMER);
    A.con_used = 1;
    A.conkind[0] = BT_CONS_FRUIT;
    A.hp = A.p_max_hp - 1;
    for (int i = 0; i < 3; ++i) {
        A.conalive[0] = 1;
        bt_loot_consumable_take(&A, 0);
        check_near(A.harvest, 20.0f + i, 0.0f, "Farmer gains harvesting only when already full");
    }

    init(BT_CHARACTER_DRUID);
    A.scalar_effect[BT_ISTR_POISONED_FRUIT] = 100.0f;
    check(bt_loot_consumable_for_tier(&A, BT_LOOT_TIER_COMMON) == BT_CONS_POISONED_FRUIT,
          "poisoned_fruit replaces a fruit at its 100 percent source chance (dlc_1_data.gd:27-36)");
    A.con_used = 1; A.conalive[0] = 1; A.conkind[0] = BT_CONS_POISONED_FRUIT;
    A.conx[0] = A.px; A.cony[0] = A.py; A.hp -= 10.0f;
    hp = A.hp;
    bt_loot_consumable_take(&A, 0);
    check_near(hp - A.hp, 3.0f, 0.0f,
               "poisoned_fruit pickup deals consumable_damage_effect value 3 (consumable_damage_effect.gd:7-10)");
    check(A.conalive[0] == 0, "poisoned_fruit pickup removes the consumable entity");

    init(BT_CHARACTER_BULL);
    A.con_used = 1; A.conalive[0] = 1; A.conkind[0] = BT_CONS_FRUIT;
    A.conx[0] = A.px; A.cony[0] = A.py; A.hp -= 10.0f;
    hp = A.hp;
    bt_loot_consumable_take(&A, 0);
    check_near(A.hp - hp, 3.0f, 0.0f,
               "fruit without poisoned_fruit keeps consumable_healing_effect value 3");

    init(BT_CHARACTER_STREAMER);
    A.materials = 30.0f;
    for (int i = 0; i < 60; i++) {
        reward = 0.0f; terminal = 0;
        bt_core_step(&A, 0, obs, &reward, &terminal);
    }
    check_near(A.materials, 31.0f, 0.0f,
               "percent_materials adds max(1, 3% * 30) = 1 after one second (player.gd:1229-1246)");

    init(BT_CHARACTER_BULL);
    A.materials = 30.0f;
    for (int i = 0; i < 60; i++) {
        reward = 0.0f; terminal = 0;
        bt_core_step(&A, 0, obs, &reward, &terminal);
    }
    check_near(A.materials, 30.0f, 0.0f,
               "percent_materials control without the effect does not change materials");

    init(BT_CHARACTER_BUILDER);
    A.mat_used = 1; A.matcount = 1; A.matalive[0] = 1; A.matval[0] = 5;
    A.matx[0] = 120.0f; A.maty[0] = 284.0f; A.mat_arc[0][BT_LOOT_ARC_MON] = 1.0f;
    float speed_before = A.structure_attack_speed;
    float range_before = A.scalar_effect[BT_ISTR_STRUCTURE_RANGE];
    bt_loot_wave_end_query(&A, 1);
    check_near(A.bonus_gold, 0.0f, 0.0f,
               "convert_bonus_gold consumes five bonus gold instead of banking it (run_data.gd:1337-1362)");
    check_near(A.structure_attack_speed - speed_before, 1.0f, 0.0f,
               "convert_bonus_gold applies structure_attack_speed sub-effect value 1");
    check_near(A.scalar_effect[BT_ISTR_STRUCTURE_RANGE] - range_before, 1.0f, 0.0f,
               "convert_bonus_gold applies structure_range sub-effect value 1");

    init(BT_CHARACTER_BUILDER);
    A.mat_used = 1; A.matcount = 1; A.matalive[0] = 1; A.matval[0] = 4;
    A.matx[0] = 120.0f; A.maty[0] = 284.0f; A.mat_arc[0][BT_LOOT_ARC_MON] = 1.0f;
    bt_loot_wave_end_query(&A, 1);
    check_near(A.bonus_gold, 0.0f, 0.0f,
               "convert_bonus_gold keeps sub-threshold bonus gold converted state unbanked");
    check_near(A.structure_attack_speed, 0.0f, 0.0f,
               "convert_bonus_gold adds no structure attack speed below five bonus gold");

    init(BT_CHARACTER_BULL);
    A.mat_used = 1; A.matcount = 1; A.matalive[0] = 1; A.matval[0] = 5;
    A.matx[0] = 120.0f; A.maty[0] = 284.0f; A.mat_arc[0][BT_LOOT_ARC_MON] = 1.0f;
    bt_loot_wave_end_query(&A, 1);
    check_near(A.bonus_gold, 5.0f, 0.0f,
               "convert_bonus_gold control banks five bonus gold without the effect");
}

static int spawn_test_enemy(float x, float y, float hp) {
    if (!bt_spawn_kind(&A, 0, x, y)) return -1;
    for (int i = 0; i < BT_MAX; i++) {
        if (!A.ealive[i] || A.eneutral[i] || A.ex[i] != x || A.ey[i] != y) continue;
        A.ehp[i] = A.emax[i] = hp;
        A.ehx[i] = x; A.ehy[i] = y;
        return i;
    }
    return -1;
}

static int character_link_row(unsigned short character, unsigned short source,
                              unsigned short target) {
    BT_CONST_PTR(BtCharacterDef) d = &BT_CHARACTERS[character];
    for (int i = 0; i < (int)d->effect_count; i++) {
        int row = BT_CHARACTER_EFFECT_ROWS[d->effect_first + i];
        BT_CONST_PTR(BtItemEff) e = &BT_ITEM_EFF_ROWS[row];
        if (e->opcode == BT_ITEMEFF_GAIN_STAT_FOR_EVERY_STAT &&
            e->aux_key == source && e->key == target) return row;
    }
    return -1;
}

/* ---------------------------------------------------------------------------
 * Scripted Demon episode (driver). Drives several real end-of-wave -> shop
 * cycles through the core paths: bt_progress_end_wave (materials -> Max HP
 * conversion + shop fill), bt_progress_shop_action (buy / reroll / leave).
 * Prints every step so the Demon mechanics are visible, and asserts the
 * invariants it exercises.
 * ------------------------------------------------------------------------- */
static void demon_episode(void) {
    printf("[14] scripted Demon episode: %d shops (driver output)\n", 6);
    BtState* s = &A;
    unsigned short gs = bt_weapon_id_from_name("weapon_ghost_scepter_1");
    bt_core_init(s, 0xD3E3u, 0, 1, BT_CHARACTER_DEMON, gs);
    check(s->character == BT_CHARACTER_DEMON && s->weapon_slot_limit == 6,
          "driver: demon selected with 6 weapon slots");
    check(s->wpn_count == 1 && s->wpn_id[0] == gs, "driver: ghost scepter starts equipped");
    printf("  start: demon, ghost scepter, slots=%u max_hp=%.0f hp=%.0f gold=%.0f currency=%.0f HP\n",
           s->weapon_slot_limit, s->max_hp, s->hp, s->materials, bt_wshop_currency(s));

    for (int w = 0; w < 6; w++) {
        s->materials += 30.0f * (float)s->wave;      /* the wave's gold income */
        /* run_data.gd:2262-2264: Demon can spend the stat down to zero. */
        float m0 = s->materials, hp0 = bt_wshop_currency(s);
        bt_progress_end_wave(s);
        /* the shop/level-up transition fires at the 2.0 s EndWaveTimer; each
         * window frame also runs the killed nodes' death animation, which
         * bt_core_step ticks in its enemy block (once per frame). */
        for (int t = 0; t < BT_END_WAVE_TICKS; t++) {
            bt_enemy_dying_step(s);
            bt_progress_wave_end_step(s);
        }
        /* The conversion is the driver's own output; the LEVEL-UP choices that
         * follow can add max_hp too (an offered stat_max_hp upgrade), and which
         * offers appear depends on the run's RNG.  So measure the conversion on
         * its own: `hp_conv` is taken right after the wave-end window and before
         * the end-of-wave UI drain. */
        float hp_conv = bt_wshop_currency(s);
        /* drain the end-of-wave UI: an open crate offer (upgrades_ui.gd:88-115)
         * is taken first, otherwise a level-up choice */
        while (s->phase == 2) {
            if (s->crate_kind != BT_SHOP_NONE) bt_progress_choose_upgrade(s, BT_ACT_CRATE_TAKE);
            else bt_progress_choose_upgrade(s, 0);
        }
        check(s->phase == 1, "driver: the wave end opened the shop");
        int removed = (int)(m0 - s->materials);
        int converted = (int)(hp_conv - hp0);
        int added = (int)(bt_wshop_currency(s) - hp0);
        int chunks = (int)bt_floorf((m0 * 0.5f) / 13.0f);
        printf("  wave %d end: gold %.0f -> %.0f (removed %d), max_hp %.0f -> %.0f (+%d conv, +%d with level-ups)\n",
               s->wave, m0, s->materials, removed, hp0, bt_wshop_currency(s), converted, added);
        check(removed >= 0, "driver: conversion never adds gold");
        /* Coarse invariant: the driver converts 50% of the gold in 13-gold
         * chunks.  Which gold the conversion sees is the wave-end balance, and
         * the end-of-wave sequence can move materials before it (an item's
         * gain_stat_end_of_wave, the spend of the shops that preceded) -- so a
         * balance 26 gold higher crosses the next chunk boundary and yields one
         * more chunk.  The exact arithmetic (floor over the conversion-time
         * source, the gain scaling) is pinned by section [13]. */
        check(converted == chunks || converted == chunks + 1,
              "driver: 50% of gold, in 13-chunks, as Max HP");
        /* The conversion itself removes exactly 13 per chunk; the delta measured
         * here can also carry another wave-end gold movement (an item's
         * gain_stat_end_of_wave on materials), so allow one chunk of slack -- the
         * exact conversion math is pinned by section [13]. */
        check(removed <= 13 * added + 13,
              "driver: conversion removes at most 13 gold per Max HP (+ wave-end item effects)");

        for (int i = 0; i < 4; i++) {
            if (s->phase != 1) break;
            if (!(s->shop_available & (1u << i))) continue;
            int kind = s->shop_kind[i];
            if (kind == BT_SHOP_NONE) continue;
            unsigned short id = s->shop_id[i];
            const char* name = (kind == BT_SHOP_WEAPON) ? BT_WEAPONS[id].my_id
                                                        : BT_ITEMS[id].name;
            float price = bt_wshop_price_units(s, kind, id);
            float cur = bt_wshop_currency(s);
            unsigned char avail0 = s->shop_available;
            float r = bt_progress_shop_action(s, i);
            int bought = (avail0 & (1u << i)) && !(s->shop_available & (1u << i));
            printf("    offer[%d] %-6s %-26s price=%4.0f HP  currency=%4.0f HP  %s -> max_hp %.0f\n",
                   i, (kind == BT_SHOP_WEAPON) ? "weapon" : "item", name, price, cur,
                   bought ? "bought" : "skipped", s->max_hp);
            if (bought) check(r > 0.0f, "driver: a purchase awards the positive shop reward");
        }
        if (s->free_rerolls_remaining == 0 && !s->has_bonus_free_reroll) {
            float gm = s->materials, gh = s->max_hp;
            bt_progress_shop_action(s, 4);
            printf("    reroll: gold %.0f -> %.0f, max_hp stays %.0f (rerolls cost gold)\n",
                   gm, s->materials, s->max_hp);
            check(s->materials < gm && s->max_hp == gh, "driver: a reroll is paid in gold");
        }
        bt_progress_shop_action(s, 8);               /* leave the shop -> next wave */
        /* base_shop.gd:339-349 ends in change_scene(), applied at the frame's end:
         * the driver (which never runs a step here) must drive the deferred
         * arena half explicitly, exactly as the core's next tick does. */
        bt_progress_shop_go(s);
        printf("  -> wave %d: max_hp=%.0f hp=%.0f (hp_start_wave) gold=%.0f currency=%.0f HP\n",
               s->wave, s->max_hp, s->hp, s->materials, bt_wshop_currency(s));
    }
}

static void burning_character_effects(void) {
    printf("[18] burning character effects\n");

    /* unit.gd:563-575: Chef adds +200 only for non-elemental hits on a burning target. */
    init(BT_CHARACTER_CHEF);
    check_near(A.character_burning_target_bonus, 200.0f, 0.0f,
               "Chef registers the burning-target non-elemental bonus");
    A.e_used = 1; A.ealive[0] = 1; A.eneutral[0] = 0;
    A.ekind[0] = 0; A.ehp[0] = A.emax[0] = 1000.0f; A.eburn[0] = 30.0f;
    int killed = 0;
    BtEnemyHitContext ctx = {};
    ctx.rows = 0; ctx.count = 0; ctx.is_elemental = 0;
    float before = A.ehp[0];
    bt_enemy_take_hit(&A, 0, 10.0f, 0, 1.0f, 0.0f, 0.0f, 0.0f,
                      0.0f, 0.0f, 0, 1, &killed, &ctx, 1);
    check_near(before - A.ehp[0], 30.0f, 0.0f,
               "Chef applies round(10*(1+200/100)) to a burning target");
    A.ehp[0] = 1000.0f; A.eburn[0] = 30.0f;
    ctx.is_elemental = 1;
    bt_enemy_take_hit(&A, 0, 10.0f, 0, 1.0f, 0.0f, 0.0f, 0.0f,
                      0.0f, 0.0f, 0, 1, &killed, &ctx, 1);
    check_near(1000.0f - A.ehp[0], 10.0f, 0.0f,
               "Chef bonus excludes elemental scaling hits");

    /* run_data.gd:2063-2065 and :2078-2088: tier I burns without refund and
     * adds +1 Primitive damage. */
    init_weapon(BT_CHARACTER_CAVEMAN, bt_weapon_id_from_name("weapon_hatchet_1"));
    int ncb = A.n_wcb;
    float materials_before = A.materials;
    A.phase = 1;
    bt_wshop_recycle(&A, 0);
    check(A.character_burn_primitive_bonus == 1,
          "Caveman registers burn_weapon_give_primitive_bonus");
    check(A.n_wcb == ncb + 1 && A.wcb_set[A.n_wcb - 1] == BT_ISTR_SET_PRIMITIVE &&
          A.wcb_key[A.n_wcb - 1] == BT_ISTR_DAMAGE && A.wcb_val[A.n_wcb - 1] == 1,
          "recycling tier I adds +1 damage to the Primitive class");
    check_near(A.materials, materials_before, 0.0f,
               "burning a tier I weapon gives no recycling materials");

    init_weapon(BT_CHARACTER_CAVEMAN, bt_weapon_id_from_name("weapon_hatchet_3"));
    ncb = A.n_wcb;
    materials_before = A.materials;
    A.phase = 1;
    bt_wshop_recycle(&A, 0);
    check(A.n_wcb == ncb + 1 && A.wcb_set[A.n_wcb - 1] == BT_ISTR_SET_PRIMITIVE &&
          A.wcb_key[A.n_wcb - 1] == BT_ISTR_DAMAGE && A.wcb_val[A.n_wcb - 1] == 4,
          "recycling tier III adds +4 damage to the Primitive class");
    check_near(A.materials, materials_before, 0.0f,
               "burning a tier III weapon gives no recycling materials");

    /* main.gd:603-616 and :801-816: burning death rolls 50%, creates a fire
     * puddle, and the fire puddle applies its BurningData on area entry. */
    init(BT_CHARACTER_ARSONIST);
    A.e_used = 2;
    A.ealive[0] = 1; A.eneutral[0] = 0; A.ekind[0] = 0;
    A.ehp[0] = A.emax[0] = 1.0f; A.eburn[0] = 20.0f;
    A.ehx[0] = A.ex[0] = 500.0f; A.ehy[0] = A.ey[0] = 500.0f;
    unsigned char fire_chance = A.character_fire_puddle_chance;
    A.character_fire_puddle_chance = 100;
    bt_mark_enemy_dead(&A, 0, 1, 0);
    check(fire_chance == 50 && A.fire_pud_count == 1,
          "burning death creates one fire puddle at the death position");
    bt_enemy_set_alive(&A, 1, 1);
    A.ealive[1] = 1; A.eneutral[1] = 0; A.ekind[1] = 0;
    A.ehp[1] = A.emax[1] = 100.0f; A.ex[1] = 500.0f; A.ey[1] = 500.0f;
    bt_item_fire_puddle_step(&A);
    check(A.eburn[1] > 0.0f && A.eburndmg[1] >= 4.0f,
          "fire puddle burns an enemy inside its area");
}

static void arsonist_death_triggers() {
    // main.gd:543,603–616,801–816，arsonist_effect_burning_death_puddle.tres:17。
    init(BT_CHARACTER_ARSONIST);
    bt_apply_item(&A, BT_ITEM_IDX_WILL_O_THE_WISP);
    A.character_fire_puddle_chance = 100;
    int cold = spawn_test_enemy(400, 500, 1);
    bt_credit_kill(&A, cold, 1);
    int clear = spawn_test_enemy(500, 500, 1);
    bt_apply_enemy_burn(&A, clear, 4, 4);
    bt_mark_enemy_dead(&A, clear, 0, 1);
    check(A.fire_pud_count == 0 && A.gwb_kills[0] == 0, "no puddle for cold kill or room cleanup");
    int hot = spawn_test_enemy(600, 500, 1);
    bt_apply_enemy_burn(&A, hot, 4, 4);
    bt_credit_kill(&A, hot, 1);
    check(A.fire_pud_count == 1 && A.gwb_kills[0] == 1, "direct hit on burning enemy counts once");
    int last = spawn_test_enemy(700, 500, 1);
    bt_queue_burn_kill(&A, last);
    bt_drain_kill_q(&A);
    check(A.fire_pud_count == 2 && A.gwb_kills[0] == 2, "last burn tick still counts after timer expiry");

    // arsonist_explosion_burning_data.tres:8–11，weapon_service.gd:307–313,355–361,529–531。
    init(BT_CHARACTER_ARSONIST);
    bt_core_stat_add(&A, 8, 2);
    bt_core_stat_add(&A, 5, 50);
    bt_item_fire_puddle_spawn(&A, 500, 500, A.character_fire_puddle_burning, 1.6f, 1.6f);
    check(A.fire_pud_dmg[0] == 9, "fire damage applies percent bonus after elemental scaling");
}

static void explosive_character_effects(void) {
    printf("[19] explosion character effects\n");
    static float obs[BT_OBS_SIZE];
    float reward = 0.0f, terminal = 0.0f;

    init(BT_CHARACTER_GLUTTON);
    int enemy = spawn_test_enemy(500.0f, 500.0f, 500.0f);
    check(enemy >= 0, "Glutton pickup fixture enemy exists");
    A.con_used = 1; A.conalive[0] = 1; A.conkind[0] = BT_CONS_FRUIT;
    A.conx[0] = 500.0f; A.cony[0] = 500.0f;
    /* main.gd:968 and run_data.gd:2458-2467 use the pickup position plus two
     * Utils.get_random_offset_position draws in [-10,10], while
     * weapon_service.gd:281-286 settles the explosion damage in its area. */
    bt_loot_consumable_take(&A, 0);
    check(A.expl.n_spawned == 1, "Glutton pickup enters on_consumable and spawns one explosion");
    check(A.expl.e[0].x >= 490.0f && A.expl.e[0].x <= 510.0f &&
          A.expl.e[0].y >= 490.0f && A.expl.e[0].y <= 510.0f,
          "explode_on_consumable stays within the source random offset around the pickup");
    float hp0 = A.ehp[enemy];
    float explosion_reward = 0.0f;
    bt_item_expl_tick(&A, &explosion_reward);
    bt_item_expl_tick(&A, &explosion_reward);
    check(A.ehp[enemy] < hp0, "explode_on_consumable damages an enemy in range after frame advancement");

    init(BT_CHARACTER_BULL);
    A.con_used = 1; A.conalive[0] = 1; A.conkind[0] = BT_CONS_FRUIT;
    A.conx[0] = 500.0f; A.cony[0] = 500.0f;
    bt_loot_consumable_take(&A, 0);
    check(A.expl.n_spawned == 0, "the pickup control has no consumable explosion without the effect");

    init(BT_CHARACTER_OGRE);
    enemy = spawn_test_enemy(500.0f, 500.0f, 100.0f);
    int gold_added = 0;
    // enemy.gd:320–331，ogre_effect_0.tres:11，过量伤害阈值包含最大生命的两倍。
    bt_wfx_on_player_kill(&A, enemy, 0, 199.0f, 0, 0, &gold_added);
    check(A.expl.n_spawned == 0, "Ogre stays below the overkill threshold");
    bt_wfx_on_player_kill(&A, enemy, 0, 200.0f, 0, 0, &gold_added);
    check(A.expl.n_spawned == 1,
          "Ogre lethal overkill kill callback spawns one explosion");
    check(A.expl.e[0].x >= 490.0f && A.expl.e[0].x <= 510.0f &&
          A.expl.e[0].y >= 490.0f && A.expl.e[0].y <= 510.0f,
          "explode_on_overkill uses the dying enemy position with the source offset");
    spawn_test_enemy(510.0f, 500.0f, 5.0f);
    bt_item_expl_tick(&A, &explosion_reward);
    bt_item_expl_tick(&A, &explosion_reward);
    check(A.expl.n_spawned == 2, "Ogre overkill from an explosion triggers another explosion");
    // Godot 3.7-dev1，种子 806，同一帧在 (700,500)、(1200,500) 调用两次，均在 (1194,492) 爆炸。
    init(BT_CHARACTER_OGRE);
    int first = spawn_test_enemy(700, 500, 100);
    int second = spawn_test_enemy(1200, 500, 100);
    bt_explode_on_overkill(&A, first, 200);
    bt_explode_on_overkill(&A, second, 200);
    check(A.expl.n_spawned == 2 && A.expl.e[0].x == A.expl.e[1].x && A.expl.e[0].y == A.expl.e[1].y &&
          A.expl.e[0].x >= 1190 && A.expl.e[0].x <= 1210, "deferred overkills share the last position");
    bt_item_expl_tick(&A, &explosion_reward);
    bt_explode_on_overkill(&A, first, 200);
    check(A.expl.e[0].x >= 1190, "a later flush preserves the earlier explosions");

    init(BT_CHARACTER_CHEF);
    enemy = spawn_test_enemy(500.0f, 500.0f, 500.0f);
    A.con_used = 1; A.conalive[0] = 1; A.conkind[0] = BT_CONS_FRUIT;
    A.conx[0] = 500.0f; A.cony[0] = 500.0f;
    /* main.gd:969 and run_data.gd:2453-2467 attach the first burning data to
     * the explosion. weapon_service.gd:316-351 adds global burn damage,
     * applies scaling stats, and then applies percent damage. */
    bt_loot_consumable_take(&A, 0);
    check(A.expl.n_spawned == 1 && A.expl.e[0].burn_dmg > 0.0f,
          "Chef pickup enters explode_on_consumable_burning with burning data");
    hp0 = A.ehp[enemy];
    bt_item_expl_tick(&A, &explosion_reward);
    bt_item_expl_tick(&A, &explosion_reward);
    check(A.ehp[enemy] < hp0 && A.eburn[enemy] > 0.0f,
          "burning consumable explosion damages and applies burning to an enemy in range");

    init(BT_CHARACTER_ARSONIST);
    A.px = 500.0f; A.py = 500.0f;
    enemy = spawn_test_enemy(500.0f, 500.0f, 500.0f);
    int explosion_row = -1;
    for (int i = 0; i < BT_NITEM_EFF_ROWS; i++) {
        if (BT_ITEM_EFF_ROWS[i].opcode == BT_ITEMEFF_EXPLODING &&
            BT_ITEM_EFF_ROWS[i].explosion_scene != BT_ITEM_EFF_NONE) {
            explosion_row = i;
            break;
        }
    }
    check(explosion_row >= 0, "fire_explosion fixture has a position explosion row");
    /* player_explosion.gd:42-50 starts one puddle at the explosion position,
     * with size scale * 2 and WeaponService.get_fire_puddle_burning_data. */
    bt_item_expl_spawn(&A, (unsigned short)explosion_row, 500.0f, 500.0f, 1.0f,
                       0.0f, 2.0f, 0.0f, 0.0f, 0.0f);
    bt_item_expl_tick(&A, &explosion_reward);
    check(A.fire_pud_count == 1, "fire_explosion creates a fire puddle when the explosion starts");
    bt_item_fire_puddle_step(&A);
    for (int i = 0; i < 35; i++) bt_burn_tick(&A, &explosion_reward);
    check(A.eburn[enemy] > 0.0f && A.ehp[enemy] < 500.0f,
          "fire_explosion puddle burns and damages an enemy at the trail position");

    init(BT_CHARACTER_BULL);
    bt_item_expl_spawn(&A, (unsigned short)explosion_row, 500.0f, 500.0f, 1.0f,
                       0.0f, 2.0f, 0.0f, 0.0f, 0.0f);
    bt_item_expl_tick(&A, &explosion_reward);
    check(A.fire_pud_count == 0, "an explosion has no fire puddle without fire_explosion");
}

int main(void) {
    printf("[1] default Bull: zero slots, source base stats, regen gain\n");
    {
        init(BT_CHARACTER_BULL);
        check(A.character == BT_CHARACTER_BULL, "default character is Bull (0)");
        check(A.weapon_slot_limit == 0, "Bull weapon_slot_limit = 0 (bull_effect_5)");
        check(bt_character_weapon_slots(BT_CHARACTER_BULL) == 0, "Bull accessor slots = 0");
        check_near(A.stat_raw[0], 30.0f, 0.0f, "raw max_hp = 10 base + Bull 20");
        check_near(A.max_hp, 30.0f, 0.0f, "observed max_hp 30");
        check_near(A.stat_raw[1], 15.0f, 0.0f, "raw regen = Bull 15");
        check_near(A.stat_gain[1], 1.5f, 1e-6f, "regen gain = 1 + 50/100");
        check_near(bt_core_stat_read(&A, 1), 22.5f, 0.0f, "regen effective 15 * 1.5");
        check_near(A.armor, 10.0f, 0.0f, "armor = Bull 10");
        check(bt_character_no_ranged(BT_CHARACTER_BULL) == 0, "Bull has no ranged ban");
        check(bt_character_min_weapon_tier(BT_CHARACTER_BULL) == 0, "Bull min tier 0");
        check(bt_character_max_weapon_tier(BT_CHARACTER_BULL) == 99, "max tier 99");
        check(bt_character_hp_shop(BT_CHARACTER_BULL) == 0, "Bull pays gold");
        check_near(bt_character_currency(&A), A.materials, 0.0f, "Bull currency is gold");
        check(bt_character_explode_on_hit(BT_CHARACTER_BULL) == 1, "Bull explodes on hit");
        check_near(bt_character_explode_chance(BT_CHARACTER_BULL), 1.0f, 0.0f,
                   "Bull explosion chance 100%");
        check(bt_character_explode_on_hit(BT_CHARACTER_KNIGHT) == 0,
              "Knight has no explode_on_hit");
        check(BT_CHARACTERS[BT_CHARACTER_BULL].explode_damage == 30,
              "Bull explosion damage 30");
        check(BT_CHARACTERS[BT_CHARACTER_BULL].explode_range == 150,
              "Bull explosion range 150");
        check(BT_CHARACTERS[BT_CHARACTER_BULL].explode_crit_chance > 0.0299f &&
              BT_CHARACTERS[BT_CHARACTER_BULL].explode_crit_chance < 0.0301f,
              "Bull explosion crit 3%");
    }

    printf("[2] Knight: armor, melee-per-armor link, restrictions\n");
    {
        init(BT_CHARACTER_KNIGHT);
        check(A.character == BT_CHARACTER_KNIGHT, "character stored");
        check(A.weapon_slot_limit == 6, "Knight slots = default 6");
        check_near(A.armor, 3.0f, 0.0f, "Knight armor = 3");
        check(bt_character_no_ranged(BT_CHARACTER_KNIGHT) == 1, "no_ranged_weapons = 1");
        check(bt_character_no_melee(BT_CHARACTER_KNIGHT) == 0, "melee weapons allowed");
        check(bt_character_min_weapon_tier(BT_CHARACTER_KNIGHT) == 1, "min_weapon_tier = 1");
        check_near(A.stat_gain[15], 0.5f, 1e-6f, "attack_speed gain cut to -50%");
        check_near(A.stat_gain[12], 0.2f, 1e-6f, "harvesting gain cut to -80%");
        check_near(bt_core_stat_read(&A, 12), 0.0f, 0.0f, "no harvesting source yet");

        /* linked_stats.gd:12-78: melee += int(2 * armor / 1), non-perm-only. */
        bt_recompute_links(&A);
        check_near(bt_core_stat_read(&A, 6), 6.0f, 0.0f, "melee = 2 * armor(3)");
        bt_core_stat_add(&A, 2, 7.0f);        /* armor 10 */
        bt_recompute_links(&A);
        check_near(A.armor, 10.0f, 0.0f, "armor 3 + 7");
        check_near(bt_core_stat_read(&A, 6), 20.0f, 0.0f, "melee follows armor (10 -> 20)");

        /* temp armor counts: knight_effect_1 perm_stats_only = false */
        bt_core_stat_add_temp(&A, 2, 5.0f);   /* TempStats armor +5 */
        bt_recompute_links(&A);
        check_near(bt_core_stat_read(&A, 6), 30.0f, 0.0f,
                   "non-perm-only link includes temp armor (15 -> 30)");
    }

    printf("[2b] Saver: materials-scaled damage link\n");
    {
        // main.gd:1767–1780，Godot 种子 809 首帧余额 36，saver_effect_2.tres:14–16。
        init(BT_CHARACTER_SAVER);
        check_near(A.materials, 36.0f, 0.0f, "Saver earns interest on entering the first wave");
        check_near(bt_core_stat_read(&A, 5), 1.0f, 0.0f,
                   "Saver damage link is int(36 / 25)");
        A.materials = 24.0f;
        bt_recompute_links(&A);
        check_near(bt_core_stat_read(&A, 5), 0.0f, 0.0f,
                   "Saver damage link stays zero below 25 gold");
        A.materials = 25.0f;
        bt_recompute_links(&A);
        check_near(bt_core_stat_read(&A, 5), 1.0f, 0.0f,
                   "Saver damage link reaches one at 25 gold");
    }

    printf("[3] Demon: hp_shop currency and end-of-wave conversion\n");
    {
        init(BT_CHARACTER_DEMON);
        check(A.character == BT_CHARACTER_DEMON, "character stored");
        check(A.weapon_slot_limit == 6, "Demon slots = 6");
        check(bt_character_hp_shop(BT_CHARACTER_DEMON) == 1, "hp_shop = 1");
        check_near(A.max_hp, 10.0f, 0.0f, "Demon has no base stat bonus (10 hp)");
        check_near(bt_character_currency(&A), 10.0f, 0.0f,
                   "Demon currency is stat_max_hp, not gold");

        bt_character_currency_remove(&A, 4.0f);
        check_near(A.max_hp, 6.0f, 0.0f, "paying under hp_shop lowers max_hp");
        bt_core_stat_add(&A, 0, 2.0f);
        check_near(A.max_hp, 8.0f, 0.0f, "earning max_hp (level-up/item) raises the currency");
        check(A.materials == BT_START_MATERIALS, "hp_shop currency never touched gold");

        /* utils.gd:559-588: 50% of gold in chunks of 13, each +1 max_hp. */
        A.materials = 100.0f;
        bt_character_convert_end_of_wave(&A);
        check_near(A.materials, 61.0f, 0.0f, "removed floor(100*0.5/13)*13 = 39 gold");
        check_near(A.max_hp, 11.0f, 0.0f, "added 3 max_hp (8 -> 11)");

        A.materials = 20.0f;                  /* floor(10/13) = 0 chunks */
        bt_character_convert_end_of_wave(&A);
        check_near(A.materials, 20.0f, 0.0f, "below one chunk: no gold removed");
        check_near(A.max_hp, 11.0f, 0.0f, "below one chunk: no max_hp added");

        A.materials = 52.0f;                  /* floor(26/13) = exactly two chunks */
        bt_character_convert_end_of_wave(&A);
        check_near(A.materials, 26.0f, 0.0f, "two chunks: 26 gold consumed");
        check_near(A.max_hp, 13.0f, 0.0f, "two chunks: +2 max_hp");
    }

    printf("[4] Bull conversion/currency stay off the Demon path\n");
    {
        init(BT_CHARACTER_BULL);
        A.materials = 100.0f;
        bt_character_convert_end_of_wave(&A);
        check_near(A.materials, 100.0f, 0.0f, "Bull never converts gold");
        check_near(A.max_hp, 30.0f, 0.0f, "Bull max_hp untouched by conversion");
        bt_character_currency_remove(&A, 10.0f);
        check_near(A.materials, 90.0f, 0.0f, "Bull spends gold");
        check_near(A.max_hp, 30.0f, 0.0f, "Bull max_hp unaffected by spending");
    }

    printf("[5] shop eligibility: bans, wanted tags, groups\n");
    {
        int seashell = item_by_name("seashell");
        check(seashell >= 0, "item_seashell is in the pool");
        check(bt_character_item_banned(BT_CHARACTER_KNIGHT, (unsigned short)seashell) == 1,
              "Knight bans item_seashell");
        check(bt_character_item_banned(BT_CHARACTER_BULL, (unsigned short)seashell) == 1,
              "Bull also bans item_seashell");
        int coffee = item_by_name("coffee");
        check(coffee >= 0, "item_coffee is in the pool");
        check(bt_character_item_banned(BT_CHARACTER_BULL, (unsigned short)coffee) == 1,
              "Bull bans item_coffee");
        check(bt_character_item_banned(BT_CHARACTER_DEMON, (unsigned short)coffee) == 0,
              "Demon bans nothing");
        check(bt_character_item_banned(BT_CHARACTER_KNIGHT, (unsigned short)coffee) == 0,
              "Knight only bans item_seashell");

        check((bt_character_ban_group_mask(BT_CHARACTER_BULL) & BT_ITEM_GROUP_LIFESTEAL) != 0,
              "Bull bans the lifesteal group");
        check((bt_character_ban_group_mask(BT_CHARACTER_KNIGHT) & BT_ITEM_GROUP_HARVESTING) != 0 &&
              (bt_character_ban_group_mask(BT_CHARACTER_KNIGHT) & BT_ITEM_GROUP_RANGED_DAMAGE) != 0,
              "Knight bans harvesting + ranged_damage groups");
        check(bt_character_ban_group_mask(BT_CHARACTER_DEMON) == 0, "Demon bans no groups");

        int armor_item = item_with_tag(BT_ISTR_STAT_ARMOR);
        check(armor_item >= 0, "an item carries the stat_armor tag");
        check(bt_character_wants_item(BT_CHARACTER_BULL, (unsigned short)armor_item) == 1,
              "Bull wants stat_armor items");
        check(bt_character_wants_item(BT_CHARACTER_KNIGHT, (unsigned short)armor_item) == 1,
              "Knight wants stat_armor items");
        check(bt_character_wants_item(BT_CHARACTER_DEMON, (unsigned short)armor_item) == 0,
              "Demon wants no tags");
    }

    printf("[6] starting-weapon pools (host-only resolution)\n");
    {
        check(bt_character_start_count(BT_CHARACTER_BULL) == 0, "Bull has no starting weapons");
        bt_core_init(&A, 5200, 0, 1, BT_CHARACTER_BRAWLER, BT_START_WEAPON_NONE);
        check(bt_character_start_required_count(&A) ==
              bt_character_start_count(BT_CHARACTER_BRAWLER) + 1,
              "Brawler adds one starting weapon choice (weapon_selection.gd:184-185)");
        bt_core_init(&A, 5201, 0, 1, BT_CHARACTER_BULL, BT_START_WEAPON_NONE);
        check(bt_character_start_required_count(&A) == bt_character_start_count(BT_CHARACTER_BULL),
              "Bull has no extra starting weapon choice control");
        /* items/characters/knight/knight_data.tres:64 and demon_data.tres:61
         * list 21 and 20 starting_weapons in v1.2. */
        check(bt_character_start_count(BT_CHARACTER_KNIGHT) == 21,
              "Knight offers 21 starting weapons");
        check(bt_character_start_count(BT_CHARACTER_DEMON) == 20,
              "Demon offers 20 starting weapons");
        int knight_ok = 1;
        for (int i = 0; i < bt_character_start_count(BT_CHARACTER_KNIGHT); i++) {
            const char* name = bt_character_start_name(BT_CHARACTER_KNIGHT, i);
            size_t len = name ? strlen(name) : 0;
            if (len < 2 || strcmp(name + len - 2, "_2") != 0 ||
                bt_character_start_type(BT_CHARACTER_KNIGHT, i) != 0)
                knight_ok = 0;
        }
        check(knight_ok, "every Knight starting weapon is a tier-2 melee weapon");
        int demon_tier1 = 1, demon_melee = 0, demon_ranged = 0;
        for (int i = 0; i < bt_character_start_count(BT_CHARACTER_DEMON); i++) {
            const char* name = bt_character_start_name(BT_CHARACTER_DEMON, i);
            size_t len = name ? strlen(name) : 0;
            if (len < 2 || strcmp(name + len - 2, "_1") != 0) demon_tier1 = 0;
            if (bt_character_start_type(BT_CHARACTER_DEMON, i) == 0) demon_melee++;
            else demon_ranged++;
        }
        check(demon_tier1 && demon_melee > 0 && demon_ranged > 0,
              "Demon offers tier-1 melee and ranged starting weapons");
        int sword = bt_character_start_index(BT_CHARACTER_KNIGHT, "weapon_sword_2");
        check(sword >= 0, "Knight pool contains weapon_sword_2");
        check(bt_character_start_type(BT_CHARACTER_KNIGHT, sword) == 0,
              "weapon_sword_2 is melee");
        check(bt_character_start_index(BT_CHARACTER_KNIGHT, "weapon_wand_1") == -1,
              "Knight pool excludes the ranged wand");
        int wand = bt_character_start_index(BT_CHARACTER_DEMON, "weapon_wand_1");
        check(wand >= 0, "Demon pool contains weapon_wand_1");
        check(bt_character_start_type(BT_CHARACTER_DEMON, wand) == 1,
              "weapon_wand_1 is ranged");
        check(bt_character_start_index(BT_CHARACTER_BULL, "weapon_sword_2") == -1,
              "Bull has no pool to resolve against");
        check(bt_character_start_name(BT_CHARACTER_KNIGHT, 99) == 0, "out-of-range index is null");
        check(bt_character_start_type(BT_CHARACTER_BULL, 0) == -1, "empty pool yields no type");
    }

    printf("[7] config-token resolution and defaults\n");
    {
        check(BT_NCHARACTERS == 74, "all 74 selectable profiles");
        check(BT_CHARACTER_BULL == 0 && BT_CHARACTER_KNIGHT == 1 && BT_CHARACTER_DEMON == 2,
              "canonical ids Bull 0 / Knight 1 / Demon 2");
        check(bt_character_id_from_name("bull") == BT_CHARACTER_BULL, "token bull");
        check(bt_character_id_from_name("character_bull") == BT_CHARACTER_BULL, "my_id bull");
        check(bt_character_id_from_name("knight") == BT_CHARACTER_KNIGHT, "token knight");
        check(bt_character_id_from_name("character_demon") == BT_CHARACTER_DEMON, "my_id demon");
        check(bt_character_id_from_name(0) == BT_CHARACTER_BULL, "NULL resolves to Bull");
        check(bt_character_id_from_name("not_a_character") == BT_CHARACTER_BULL,
              "an unknown character falls back to the default Bull");
        /* A wrong/out-of-range id must behave as Bull, never read past the table. */
        check(bt_character_weapon_slots((unsigned short)99) == 0,
              "out-of-range character clamps to Bull");
        /* run_data.gd:767-768: the next-level XP threshold multiplier is
         * (1 + next_level_xp_needed/100); its only producers are the Baby
         * (+130), Mutant (-66) and Technomage (+75) character effects, so every
         * profile here scales it by exactly 1.0. */
        check(bt_character_next_level_xp_pct(BT_CHARACTER_BULL) == 0 &&
              bt_character_next_level_xp_pct(BT_CHARACTER_KNIGHT) == 0 &&
              bt_character_next_level_xp_pct(BT_CHARACTER_DEMON) == 0,
              "no profile scales the next-level XP threshold");
        check(bt_character_next_level_xp_pct((unsigned short)99) == 0,
              "out-of-range character clamps to Bull's zero pct");
    }

    printf("[8] starting-loadout bootstrap (bt_character_starting_apply)\n");
    {
        /* No selection: Bull/Knight/Demon start weaponless (source default). */
        init(BT_CHARACTER_KNIGHT);
        check(A.wpn_count == 0, "unselected Knight starts with no weapons");
        init(BT_CHARACTER_BULL);
        check(A.wpn_count == 0, "Bull starts with no weapons");

        /* The host resolves a pool weapon name to its canonical BT_WEAPONS id. */
        unsigned short sword = bt_weapon_id_from_name("weapon_sword_2");
        check(sword != BT_START_WEAPON_NONE, "weapon_sword_2 resolves to a weapon id");
        check(bt_character_start_index(BT_CHARACTER_KNIGHT, "weapon_sword_2") >= 0,
              "weapon_sword_2 is in the Knight pool");
        init_weapon(BT_CHARACTER_KNIGHT, sword);
        check(A.wpn_count == 1, "the Knight's selected weapon is applied");
        check(A.wpn_count == 1 && A.wpn_id[0] == sword,
              "the applied slot holds the selected weapon id");
    }

    printf("[9] Demon HP-shop currency semantics (run_data.gd:1429-1437)\n");
    {
        init(BT_CHARACTER_DEMON);
        /* get_player_currency = get_stat(stat_max_hp) as int. RunData.get_stat is
         * the PERMANENT effects layer * its gain -- neither TempStats nor
         * LinkedStats -- truncated toward zero. */
        bt_core_stat_add(&A, 0, -3.0f);                    /* raw max_hp 7 */
        check_near(bt_character_currency(&A), 7.0f, 0.0f, "currency = int(stat_max_hp)");
        A.stat_gain[0] = 0.95f; bt_core_stat_sync(&A);     /* raw 7 * 0.95 = 6.65 */
        check_near(A.max_hp, 6.0f, 0.0f, "health = int(6.65) = 6");
        check_near(bt_character_currency(&A), 6.0f, 0.0f, "currency truncates to 6, not 7");
        A.stat_gain[0] = 1.0f; bt_core_stat_sync(&A);

        /* A temp layer (pet boost zone, TempStatsPerInterval, ...) raises the live
         * max HP but must NOT become spendable currency: get_player_currency reads
         * RunData.get_stat, which excludes TempStats/LinkedStats (utils.gd:461-466
         * only adds them in Utils.get_stat). */
        bt_core_stat_add_temp(&A, 0, 5.0f);
        check_near(A.max_hp, 12.0f, 0.0f, "temp max_hp raises the live max health");
        check_near(bt_character_currency(&A), 7.0f, 0.0f, "temp max_hp is NOT shop currency");
        bt_core_stat_add_temp(&A, 0, -5.0f);

        /* No death-by-shop and no currency floor: an affordable purchase may spend
         * the last point (currency 0); health keeps the separate max(1, ...) floor
         * (run_data.gd:301-302) so the player survives at 1 HP. */
        bt_character_currency_remove(&A, 7.0f);
        check_near(bt_character_currency(&A), 0.0f, 0.0f, "spending every point -> currency 0");
        check_near(A.max_hp, 1.0f, 0.0f, "max health floors at 1, no death-by-shop");

        /* Gold is untouched under hp_shop, and Bull still pays gold. */
        check(A.materials == BT_START_MATERIALS, "hp_shop never touched gold");
        init(BT_CHARACTER_BULL);
        bt_character_currency_remove(&A, 7.0f);
        check_near(A.materials, BT_START_MATERIALS - 7.0f, 0.0f, "Bull spends gold");
        check_near(A.max_hp, 30.0f, 0.0f, "Bull max_hp is not a currency");
    }

    printf("[10] Demon HP price = ceil(gold / 20) (shop_item.gd:132-140)\n");
    {
        int coffee = item_by_name("coffee");
        check(coffee >= 0, "an item exists for the price probe");
        unsigned short gs = bt_weapon_id_from_name("weapon_ghost_scepter_1");
        check(gs != BT_START_WEAPON_NONE, "the ghost scepter resolves to a weapon id");

        init(BT_CHARACTER_DEMON);
        float gold_i = bt_shop_price(&A, (unsigned short)coffee);
        float hp_i = bt_wshop_price_units(&A, BT_SHOP_ITEM, (unsigned short)coffee);
        check_near(hp_i, bt_ceilf(gold_i / 20.0f), 0.0f, "Demon item price = ceil(gold/20)");
        check(hp_i >= 1.0f, "the minimum HP price is 1");
        float gold_w = (float)bt_weapon_price(&A, gs);
        float hp_w = bt_wshop_price_units(&A, BT_SHOP_WEAPON, gs);
        check_near(hp_w, bt_ceilf(gold_w / 20.0f), 0.0f, "Demon weapon price = ceil(gold/20)");
        check(bt_wshop_hp_shop(&A) == 1 && bt_wshop_currency(&A) == bt_character_currency(&A),
              "the shop currency is stat_max_hp");

        /* Affordability gate uses the HP price (shop_items_container.gd:58-68). */
        float price = hp_i;
        A.stat_raw[0] = price; bt_core_stat_sync(&A);
        check(bt_wshop_currency(&A) >= price, "exactly affordable at the price");
        bt_wshop_pay(&A, price);
        check_near(bt_wshop_currency(&A), 0.0f, 0.0f, "paying the price leaves currency 0");

        /* Bull pays the raw gold price, no /20. */
        init(BT_CHARACTER_BULL);
        float bull_gold = bt_shop_price(&A, (unsigned short)coffee);
        check_near(bt_wshop_price_units(&A, BT_SHOP_ITEM, (unsigned short)coffee), bull_gold, 0.0f,
                   "Bull pays the un-divided gold price");
    }

    printf("[11] Demon has no bans/wants; guide interaction items stay eligible\n");
    {
        BT_CONST_PTR(BtCharacterDef) d = &BT_CHARACTERS[BT_CHARACTER_DEMON];
        check(d->ban_group_mask == 0 && d->ban_count == 0, "demon_data banned_* are empty");
        check(d->want_count == 0, "demon_data wanted_tags is empty");
        /* The ArosRising end-of-wave build's HP items must all be in the pool and
         * unbanned (the Demon bans nothing). */
        const char* names[] = { "padding", "sad_tomato", "torture", "handcuffs",
                                "spicy_sauce", "garden" };
        for (int i = 0; i < 6; i++) {
            int it = item_by_name(names[i]);
            check(it >= 0, "interaction item is in the pool");
            if (it < 0) continue;
            check(bt_character_item_banned(BT_CHARACTER_DEMON, (unsigned short)it) == 0,
                  "Demon does not ban a guide item");
            check(bt_character_wants_item(BT_CHARACTER_DEMON, (unsigned short)it) == 0,
                  "Demon wants no tags, so no offer is filtered");
        }
        /* Handcuffs caps HEALTH (hp_cap) at its pickup value; the shop currency
         * (uncapped stat_max_hp) keeps working past the cap
         * (utils.gd:469-485 get_capped_stat vs run_data.gd:1429). */
        init(BT_CHARACTER_DEMON);
        bt_core_stat_add(&A, 0, 40.0f);              /* raw 50 */
        A.stat_cap[0] = 20.0f; bt_core_stat_sync(&A);
        check_near(A.max_hp, 20.0f, 0.0f, "hp_cap limits max health (Handcuffs)");
        check_near(bt_character_currency(&A), 50.0f, 0.0f,
                   "hp_cap does NOT limit the shop currency");
    }

    printf("[12] Ghost Scepter on-kill Max HP gain (weapon.gd:203-230)\n");
    {
        unsigned short gs = bt_weapon_id_from_name("weapon_ghost_scepter_1");
        check(gs != BT_START_WEAPON_NONE, "ghost scepter resolves");
        check(bt_character_start_index(BT_CHARACTER_DEMON, "weapon_ghost_scepter_1") >= 0,
              "ghost scepter is a Demon starting weapon");
        init_weapon(BT_CHARACTER_DEMON, gs);
        check(A.wpn_count == 1 && A.wpn_id[0] == gs, "ghost scepter equipped");

        unsigned short rows[8];
        int n = bt_wfx_fx_rows(gs, rows, 8);
        check(n == 1, "one top-level weapon effect row");
        if (n == 1) {
            BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[rows[0]];
            check(E->opcode == BT_ITEMEFF_GAIN_STAT_EVERY_KILLED_ENEMIES,
                  "it is GainStatEveryKilledEnemiesEffect");
            check(E->value == 20, "every 20 kills grants the stat");
            check(bt_core_id_from_istr(E->aux_key) == 0, "the stat is stat_max_hp");
            check(E->nb_stat_scaled == 1, "+1 stat per threshold");
        }
        /* 19 kills: nothing; the 20th kill: +1 Max HP. */
        float before = A.max_hp;
        for (int k = 0; k < 19; k++) bt_wfx_on_weapon_kill(&A, &A.wfx, 0, 7u, -1, rows, n, 0);
        check_near(A.max_hp, before, 0.0f, "19 kills grant nothing");
        bt_wfx_on_weapon_kill(&A, &A.wfx, 0, 7u, -1, rows, n, 0);
        check_near(A.max_hp, before + 1.0f, 0.0f, "the 20th kill grants +1 Max HP");
        for (int k = 0; k < 20; k++) bt_wfx_on_weapon_kill(&A, &A.wfx, 0, 7u, -1, rows, n, 0);
        check_near(A.max_hp, before + 2.0f, 0.0f, "kills 21..40 grant one more");
    }

    printf("[13] end-of-wave conversion is wired (main.gd:1225 / utils.gd:559-588)\n");
    {
        /* A Demon with no items must still convert through the real wave-end path
         * (regression: the call site, not just the helper). */
        bt_core_init(&A, 4242u, 0, 1, BT_CHARACTER_DEMON, BT_START_WEAPON_NONE);
        check(A.phase == 0, "starts in combat");
        A.materials = 130.0f;                       /* 50% -> 65 -> 5 chunks of 13 */
        bt_progress_end_wave(&A);
        /* the shop opens at the EndWaveTimer timeout (2.0 s = 120 ticks); a
         * window frame also ticks the killed nodes' death animation. */
        for (int t = 0; t < BT_END_WAVE_TICKS; t++) {
            bt_enemy_dying_step(&A);
            bt_progress_wave_end_step(&A);
        }
        check(A.phase == 1, "wave end opens the shop");
        check_near(A.materials, 65.0f, 0.0f, "removes 5*13 = 65 gold");
        check_near(A.max_hp, 15.0f, 0.0f, "granted 5 Max HP (10 base + 5)");

        /* Below one chunk (25 gold -> 12.5 -> 0 chunks) nothing happens. */
        bt_core_init(&A, 4243u, 0, 1, BT_CHARACTER_DEMON, BT_START_WEAPON_NONE);
        A.materials = 25.0f;
        bt_progress_end_wave(&A);
        check_near(A.materials, 25.0f, 0.0f, "no chunk -> gold untouched");
        check_near(A.max_hp, 10.0f, 0.0f, "no chunk -> no Max HP");

        /* Exactly one chunk (26 gold -> 13 -> 1 chunk). */
        bt_core_init(&A, 4245u, 0, 1, BT_CHARACTER_DEMON, BT_START_WEAPON_NONE);
        A.materials = 26.0f;
        bt_progress_end_wave(&A);
        check_near(A.materials, 13.0f, 0.0f, "one chunk consumes 13 gold");
        check_near(A.max_hp, 11.0f, 0.0f, "one chunk grants 1 Max HP");

        /* Bull never converts. */
        bt_core_init(&A, 4244u, 0, 1, BT_CHARACTER_BULL, BT_START_WEAPON_NONE);
        A.materials = 130.0f;
        bt_progress_end_wave(&A);
        check_near(A.materials, 130.0f, 0.0f, "Bull keeps all gold");
    }

    printf("[14] Survivor weapon crate and option actions\n");
    {
        /* survivor_effect_crate_give_weapon.tres:7-11 sets value=1 and
         * storage_method=2. item_service.gd:349-364 first runs the item-box
         * selector and then replaces its result with the weapon selector.
         * upgrades_ui.gd:366-369 selects the weapon pool for this effect. */
        bt_core_init(&A, 901u, 0, 1, BT_CHARACTER_SURVIVOR, BT_START_WEAPON_NONE);
        check(A.scalar_effect[BT_ISTR_EFFECT_CRATE_GIVE_WEAPON] == 1.0f,
              "Survivor enables weapon crates from source value 1");
        A.phase = 2;
        A.pending_items = 1;
        A.pending_item_kind[0] = BT_CONS_ITEM_BOX;
        bt_progress_next_crate_offer(&A);
        check(A.crate_kind == BT_SHOP_WEAPON, "crate offer is a weapon");
        check(!A.crate_meca, "zero evolution yields a plain weapon crate");
        check(bt_action_legal(&A, BT_ACT_CRATE_TAKE), "weapon crate take action 29 is legal");
        check(!bt_action_legal(&A, BT_ACT_CRATE_TAKE_OPT1), "plain weapon crate masks option action 51");
        unsigned short crate_weapon = A.crate_id;
        check(bt_weapon_valid(crate_weapon), "weapon crate id is in the weapon pool");
        bt_progress_choose_upgrade(&A, BT_ACT_CRATE_TAKE);
        check(A.wpn_count == 1 && A.wpn_id[0] == crate_weapon,
              "weapon crate take (29) adds the selected weapon");
        check(A.crate_kind == BT_SHOP_NONE, "crate offer clears after take");

        /* With evolution > 0 a weapon crate can roll mechanized and expose option 1 (51). */
        bt_core_init(&A, 902u, 0, 1, BT_CHARACTER_SURVIVOR, BT_START_WEAPON_NONE);
        A.evo_active = 1;
        A.stat_raw[BT_STAT_EVOLUTION] = 500.0f;
        A.phase = 2;
        for (int tries = 0; tries < 20 && !A.crate_meca; tries++) {
            A.pending_items = 1;
            A.pending_item_kind[0] = BT_CONS_ITEM_BOX;
            bt_progress_next_crate_offer(&A);
        }
        check(A.crate_kind == BT_SHOP_WEAPON && A.crate_meca, "evolution rolls a mechanized weapon crate");
        check(bt_action_legal(&A, BT_ACT_CRATE_TAKE_OPT1), "meca weapon crate option action 51 is legal");
        unsigned short meca_weapon = A.crate_id;
        unsigned char opt1_stat = A.crate_mopt_stat[1];
        int opt1_val = A.crate_mopt_val[1];
        bt_progress_choose_upgrade(&A, BT_ACT_CRATE_TAKE_OPT1);
        check(A.wpn_count == 1 && A.wpn_id[0] == meca_weapon && A.wpn_meca[0] == 1 &&
              A.wpn_mod_stat[0][0] == opt1_stat && A.wpn_mod_val[0][0] == opt1_val,
              "weapon crate option 1 adds the mechanized weapon with option 1");
        check(A.crate_kind == BT_SHOP_NONE, "meca crate offer clears after take");
    }

    printf("[15] character starting items and weapons\n");
    {
        /* mage_data.tres lists mage_effect_3 / mage_effect_3b as starting_item
         * effects. The test drives bt_core_init and checks the owned-item state
         * after the real reset path applies those effects. */
        init(BT_CHARACTER_MAGE);
        int snake = item_by_name("snake");
        int sausage = item_by_name("scared_sausage");
        check(snake >= 0 && A.item_owned[snake] == 1, "Mage starts with Snake");
        check(sausage >= 0 && A.item_owned[sausage] == 1,
              "Mage starts with Scared Sausage");

        /* cyborg_effect_0b.tres has custom_key=starting_weapon and key
         * weapon_minigun_3. The real starting-loadout path must add it to the
         * weapon inventory. */
        init(BT_CHARACTER_CYBORG);
        unsigned short minigun = bt_weapon_id_from_name("weapon_minigun_3");
        check(minigun != BT_WEAPON_NONE && A.wpn_count == 1 && A.wpn_id[0] == minigun,
              "Cyborg starts with Minigun 3");
    }

    printf("[16] registered scalar effects and character terrain\n");
    {
        /* archaeologist_effect_pickup_range.tres:7-9 sets pickup_range=25. */
        init(BT_CHARACTER_ARCHAEOLOGIST);
        check_near(A.scalar_effect[BT_ISTR_PICKUP_RANGE], 25.0f, 0.0f,
                   "Archaeologist applies pickup_range +25");
        check_near(bt_scalar_attract_radius(&A), 187.5f, 0.0f,
                   "pickup_range +25 gives a 187.5 pickup radius");
        check(A.generation.dig_sites == 4,
              "Archaeologist applies dig_sites=4 from archaeologist_effect_dig_sites.tres:7-9");

        /* explorer_effect_6.tres:7-9 and explorer_effect_11.tres:7-9. */
        init(BT_CHARACTER_EXPLORER);
        check(A.generation.map_size == 33, "Explorer applies map_size=33");
        check(A.generation.trees_start_wave == 1, "Explorer applies trees_start_wave=1");
        check_near(bt_generation_map_width(&A), 2688.0f, 0.0f,
                   "Explorer map_size=33 gives a 2688 map width");

        /* poacher_effect_materials_in_zone.tres:7-9 sets -50 percent. */
        init(BT_CHARACTER_POACHER);
        check(A.scalar_effect[BT_ISTR_POACHER_ZONE_MATERIALS] == -50.0f,
              "Poacher applies poacher_zone_materials=-50");
        A.wave = 1;
        bt_generation_wave_start(&A);
        check(A.poacher_zone_n == 1, "Poacher creates one zone for its zone stat effect");
        check_near(bt_generation_poacher_material_factor(&A, A.poacher_zones[0].x,
                                                         A.poacher_zones[0].y),
                   0.5f, 0.0f, "Poacher zone applies a 50 percent material reduction");

        /* baby_effect_0b.tres:7-9 sets items_price=-20. */
        init(BT_CHARACTER_BABY);
        check(A.scalar_effect[BT_ISTR_ITEMS_PRICE] == -20.0f,
              "Baby applies items_price=-20");
        int coffee = item_by_name("coffee");
        float baby_price = coffee >= 0 ? bt_shop_price(&A, (unsigned short)coffee) : 0.0f;
        A.scalar_effect[BT_ISTR_ITEMS_PRICE] = 0.0f;
        float base_price = coffee >= 0 ? bt_shop_price(&A, (unsigned short)coffee) : 0.0f;
        check(coffee >= 0 && baby_price < base_price, "Baby items_price lowers the shop price");

        /* renegade_effect_3.tres:7-9 sets accuracy=-50. */
        init(BT_CHARACTER_RENEGADE);
        check_near(A.accuracy, -50.0f, 0.0f,
                   "Renegade applies accuracy=-50 through the stat dispatcher");

        /* cyborg_effect_1b.tres:7-16 and utils.gd:647-680.  The half-wave
         * conversion uses temporary layers, so the permanent ranged stat stays
         * intact while the effective engineering stat gains 2 per chunk. */
        init(BT_CHARACTER_CYBORG);
        bt_core_stat_add(&A, 7, 5.0f);
        float converted = bt_core_stat_read(&A, 7);
        float engineering_temp_before = A.temp_stat[16];
        bt_character_convert_half_wave(&A);
        check_near(A.stat_raw[7], 5.0f, 0.0f,
                   "Cyborg half-wave conversion preserves permanent ranged damage");
        /* cyborg_effect_1a.tres:9, effect_increase_stat_gains=200 -> gain=3. */
        float ranged_removed = bt_roundf(converted / 3.0f);
        check_near(A.temp_stat[7], -ranged_removed, 0.0f,
                   "Cyborg removes the gain-adjusted ranged damage in temporary stats");
        /* cyborg_effect_2.tres:9, effect_reduce_stat_gains=-75 -> gain=0.25. */
        float engineering_added = bt_roundf(converted * 2.0f / 0.25f);
        check_near(A.temp_stat[16], engineering_temp_before + engineering_added, 0.0f,
                   "Cyborg adds the source gain-adjusted engineering chunk");
    }

    printf("[17] dynamic character links and stat-gain modifiers\n");
    {
        /* gain_stat_for_every_stat_effect.gd:21-25 and linked_stats.gd:29-68. */
        unsigned short pistol = bt_weapon_id_from_name("weapon_pistol_1");
        init_weapon(BT_CHARACTER_CAPTAIN, pistol);
        check_near(A.scalar_effect[BT_ISTR_XP_GAIN], 300.0f, 0.0f,
                   "Captain uses 5 free slots after its starting weapon is added");

        unsigned short screwdriver = bt_weapon_id_from_name("weapon_screwdriver_1");
        init_weapon(BT_CHARACTER_TECHNOMAGE, screwdriver);
        check_near(A.elemental, 6.0f, 0.0f,
                   "Technomage refreshes its link after the screwdriver structure is added");

        init(BT_CHARACTER_CHUNKY);
        A.hp = 1.0f;
        check_near(bt_scalar_consumable_heal(&A, 3.0f), 6.0f, 0.0f,
                   "Chunky adds 3 healing to a base 3 consumable");
        init(BT_CHARACTER_TIME_SHIFTER);
        A.hp = 1.0f;
        check_near(bt_scalar_consumable_heal(&A, 3.0f), 1.0f, 0.0f,
                   "Time Shifter halves a base 3 consumable with -50 percent");
        init(BT_CHARACTER_SICK);
        A.hp = A.max_hp;
        A.tick_in_wave = 58;
        check_near(bt_scalar_lose_hp_tick(&A), 1.0f, 0.0f,
                   "Sick loses one HP at the one-second timer tick");
        init(BT_CHARACTER_GOLEM);
        A.hp = 1.0f;
        check_near(bt_scalar_heal(&A, 5.0f), 0.0f, 0.0f,
                   "Golem no_heal blocks direct recovery");
        init(BT_CHARACTER_WOUNDED);
        A.hp = A.max_hp;
        float wounded_reward = 0.0f;
        bt_player_damage(&A, 1.0f, 0, -1, &wounded_reward);
        // wounded_effect_2.tres:7–11，player.gd:132,329–332,583–584。
        check(A.hit_prot == 0 && A.hp == A.max_hp, "受伤者首次命中消耗水熊虫护盾");
        bt_player_damage(&A, 1.0f, 0, -1, &wounded_reward);
        check(A.hp == 0, "失去护盾后下一次命中致死");
        bt_core_reset(&A);
        check(A.hit_prot == 1, "重开后恢复一层水熊虫护盾");
        check_near(bt_player_move_speed(&A), 472, 0, "live_stats.gd:4，速度 450 × 1.05 截断为整数");
        // upgrades_ui_player_container.gd:71–82，重建界面时旧选项为空。
        bt_progress_roll_upgrade(&A);
        check(A.lvl_prev[0] != 0, "升级后记录上一轮选项");
        bt_core_reset(&A);
        for (int slot = 0; slot < 4; ++slot)
            check(A.lvl_prev[slot] == 0, "新局清除已选属性的排除记录");

        init(BT_CHARACTER_BUCCANEER);
        check_near(A.scalar_effect[BT_ISTR_INCREASE_MATERIAL_VALUE], 100.0f, 0.0f,
                   "Buccaneer registers increase_material_value=100");
        check_near((float)bt_scalar_gold_pickup(&A, 10), 20.0f, 0.0f,
                   "Buccaneer gold pickup doubles value by main.gd:1083-1088");
        init(BT_CHARACTER_DROID);
        check_near(A.scalar_effect[BT_ISTR_MATERIALS_AS_HEALTH], 1.0f, 0.0f,
                   "Droid registers materials_as_health=1");
        bt_apply_item(&A, BT_ITEM_IDX_TRIANGLE_OF_POWER);
        A.materials = 5.0f; A.hp = A.max_hp;
        float droid_hp = A.hp;
        float droid_reward = 0.0f;
        bt_player_damage(&A, 3.0f, 0, -1, &droid_reward);
        check_near(A.materials, 2.0f, 0.0f,
                   "Droid spends materials before health on player.gd:531-535");
        check_near(A.hp, droid_hp, 0.0f,
                   "Droid materials absorb damage before health changes");
        check_near(A.temp_stat[5], -2.0f, 0.0f,
                   "Droid receives triangle_of_power temp_stats_on_hit (player.gd:487-490)");
        A.materials = 2.0f; A.hp = droid_hp; A.done = 0; A.iframe = 0.0f;
        float droid_reward_lethal = 0.0f;
        check_near(bt_player_damage(&A, 3.0f, 1, -1, &droid_reward_lethal), 2.0f, 0.0f,
                   "Droid dmg_taken is clamped to remaining materials (player.gd:531-535)");
        check_near(A.materials, 0.0f, 0.0f,
                   "Droid removes all remaining materials on lethal overflow");
        check_near(A.hp, droid_hp, 0.0f,
                   "Droid lethal materials damage still leaves health unchanged");
        A.time_left = 1000.0;
        A.tick_in_wave = 1;
        float dead_materials = A.materials, dead_hp = A.hp, dead_iframe = A.iframe;
        float death_obs[BT_OBS_SIZE] = {0.0f};
        float death_reward = 0.0f, death_terminal = 0.0f;
        bt_core_step(&A, 0, death_obs, &death_reward, &death_terminal);
        check(death_terminal == 1.0f, "Droid materials depletion follows player death flow");
        check_near(dead_materials, 0.0f, 0.0f,
                   "Droid lethal state reaches zero materials before reset");
        check_near(dead_hp, droid_hp, 0.0f,
                   "Droid lethal state leaves health unchanged before reset");
        check_near(dead_iframe, 0.0f, 0.0f,
                   "Droid death stops the invincibility timer (player.gd:744-766,970-986)");
        init(BT_CHARACTER_DROID);
        A.materials = 0.0f; A.time_left = 1000.0;
        float zero_obs[BT_OBS_SIZE] = {0.0f};
        float zero_reward = 0.0f, zero_terminal = 0.0f;
        bt_core_step(&A, 0, zero_obs, &zero_reward, &zero_terminal);
        check(zero_terminal == 0.0f, "zero materials without a hit does not end the episode");
        init(BT_CHARACTER_ARCHAEOLOGIST);
        A.crates_collected = 2;
        bt_recompute_links(&A);
        check_near(A.scalar_effect[BT_ISTR_XP_GAIN], 6.0f, 0.0f,
                   "Archaeologist gains 3 XP per collected crate");
        A.crates_collected = 0;
        bt_recompute_links(&A);
        check_near(A.scalar_effect[BT_ISTR_XP_GAIN], 0.0f, 0.0f,
                   "crate link refresh removes the stale XP bonus");

        init(BT_CHARACTER_CAPTAIN);
        A.wpn_count = 2;
        bt_recompute_links(&A);
        check_near(A.scalar_effect[BT_ISTR_XP_GAIN], 240.0f, 0.0f,
                   "Captain gains 60 XP per free weapon slot");
        A.wpn_count = 6;
        bt_recompute_links(&A);
        check_near(A.scalar_effect[BT_ISTR_XP_GAIN], 0.0f, 0.0f,
                   "free weapon slot link reaches zero at full capacity");
        /* run_data.gd:1953-1955, captain_effect_1.tres:9,15 */
        A.scalar_effect[BT_ISTR_WEAPON_SLOT] = 8;
        bt_recompute_links(&A);
        check_near(A.scalar_effect[BT_ISTR_XP_GAIN], 120.0f, 0.0f,
                   "Captain reads live slot capacity for XP");

        init(BT_CHARACTER_CURIOUS);
        float curious_xp = A.scalar_effect[BT_ISTR_XP_GAIN];
        A.item_owned[BT_ITEM_IDX_COFFEE] = 1;
        A.item_owned[BT_ITEM_IDX_SNAKE] = 1;
        bt_recompute_links(&A);
        check_near(A.scalar_effect[BT_ISTR_XP_GAIN] - curious_xp, 4.0f, 0.0f,
                   "Curious gains 2 XP per different item");
        A.item_owned[BT_ITEM_IDX_COFFEE] = 3;
        bt_recompute_links(&A);
        check_near(A.dmg_pct, -20.0f, 0.0f,
                   "Curious duplicate-item link applies -10 per duplicate");

        init(BT_CHARACTER_FISHERMAN);
        float fisherman_harvest = A.harvest;
        A.item_owned[BT_ITEM_IDX_BAIT] = 3;
        bt_recompute_links(&A);
        check_near(A.harvest - fisherman_harvest, 6.0f, 0.0f,
                   "Fisherman gains 2 harvesting per bait");

        check(A.guaranteed_bait_count == 1,
              "Fisherman starts with one guaranteed bait shop entry (fisherman_effect_1.tres:7-19; item_service.gd:371,408-410)");
        check_near(bt_shop_price_at(&A, 5, BT_ITEM_IDX_BAIT), 1.0f, 0.0f,
                   "Fisherman bait price applies -100 percent specific item price (fisherman_effect_2.tres:7-10; item_service.gd:1083-1089)");
        // item_service.gd:371–410，每次填充都保留一次保证，前两波优先生成武器。
        for (int wave : {1, 5}) {
            A.wave = wave;
            for (int roll = 0; roll < 3; ++roll) {
                bt_progress_roll_shop(&A, 0);
                int slot = wave == 1 ? 2 : 0;
                check(A.shop_kind[slot] == BT_SHOP_ITEM && A.shop_id[slot] == BT_ITEM_IDX_BAIT &&
                      A.guaranteed_bait_count == 1, "渔夫每次刷新首个道具槽均为鱼饵");
            }
        }

        init(BT_CHARACTER_BULL);
        A.item_owned[BT_ITEM_IDX_BAIT] = 10;
        A.wave = 5;
        bt_build_live_groups(&A);
        int bull_dynamic_groups = 0;
        for (int i = 0; i < A.n_live_groups; i++) if (A.lg_dynamic[i]) bull_dynamic_groups++;
        check(bull_dynamic_groups == 0,
              "Bait without upgraded_baits adds no generated wave group");

        init(BT_CHARACTER_FISHERMAN);
        A.item_owned[BT_ITEM_IDX_BAIT] = 10;
        A.wave = 5;
        bt_build_live_groups(&A);
        int fisherman_dynamic_groups = 0;
        for (int i = 0; i < A.n_live_groups; i++) if (A.lg_dynamic[i]) fisherman_dynamic_groups++;
        check(fisherman_dynamic_groups == 1,
              "Upgraded baits add max(1, bait_count/10) generated wave group with min timing 15 (zone_service.gd:161-170)");
        int upgraded_timing = 0;
        for (int i = 0; i < A.n_live_groups; i++) if (A.lg_dynamic[i]) upgraded_timing = A.lg_timing[i];
        check(upgraded_timing >= 15,
              "Upgraded bait group timing applies min_spawn_timing=15 (zone_service.gd:168-169)");

        init(BT_CHARACTER_CREATURE);
        check(A.item_owned[BT_ITEM_IDX_FISH_HOOK] == 1 &&
                  A.item_cursed_owned[BT_ITEM_IDX_FISH_HOOK] == 1,
              "Creature receives one cursed fish hook at run start (creature_effect_2a.tres:7-12; run_data.gd:2397-2405)");

        // run_data.gd:2404，dlc_1_data.gd:416–420，开局诅咒关闭随机修正。
        check(A.scalar_effect[BT_ISTR_CURSE_LOCKED_ITEMS] == 28, "开局鱼钩锁定诅咒概率为 28%");
        init(BT_CHARACTER_CHEF);
        bt_core_reset(&A);
        check(A.character_burning_target_bonus == 200, "厨师重开后燃烧伤害加成仅应用一次");
        init(BT_CHARACTER_CAVEMAN);
        init(BT_CHARACTER_ARSONIST);
        check(!A.character_burn_primitive_bonus && !A.character_burning_target_bonus,
              "更换角色时清除原始武器和燃烧目标加成");
        init(BT_CHARACTER_ROMANTIC);
        check(!A.character_fire_puddle_chance && !A.character_fire_puddle_burning,
              "更换角色时清除火池效果");
        // charm_enemy_effect_behavior.gd:47–56，romantic_effect_0.tres:7–14，生命比例须严格小于阈值。
        A.emax[0] = 100;
        A.ehp[0] = 25;
        bt_core_stat_add(&A, 0, 200);
        check(!bt_wfx_charm_roll(&A, 0, 0, 5, nullptr, 0, 1), "生命正好 25% 时不触发魅惑");
        A.ehp[0] = 24;
        check(bt_wfx_charm_roll(&A, 0, 0, 5, nullptr, 0, 1), "生命低于 25% 时按最大生命值计算魅惑");
        check(!bt_wfx_charm_roll(&A, 0, 5, 5, nullptr, 0, 1), "达到魅惑数量上限后停止触发");
        // hammer_2_effect_0.tres:7–11，run_data.gd:1605。
        bt_core_init(&A, 1, 0, 1, BT_CHARACTER_DWARF, BT_WEAPON_IDX_WEAPON_HAMMER_2);
        check(A.scalar_effect[BT_ISTR_KNOCKBACK] == 2, "二级锤子增加 2 点击退");
        bt_weapon_remove_all(&A);
        check(A.scalar_effect[BT_ISTR_KNOCKBACK] == 0, "移除锤子时撤销击退加成");
        // renegade_effect_5.tres:7–15，one_arm_effect_2.tres:7–15。
        init(BT_CHARACTER_RENEGADE);
        check_near(A.gain_explosion_damage, 0.2f, 1e-6f, "叛徒爆炸伤害增益降低 80%");
        check(A.gain_piercing_damage == 1, "叛徒穿透伤害增益保持原值");
        init(BT_CHARACTER_ONE_ARM);
        check(A.gain_bounce_damage == 2 && A.gain_damage_against_bosses == 2,
              "独臂的弹射伤害与首领伤害增益翻倍");

        BtPlayerWeaponStats bull_weapon, romantic_weapon;
        init_weapon(BT_CHARACTER_BULL, 0);
        check(bt_weapon_stats(&A, 0, &bull_weapon) == 1,
              "Bull starting melee weapon resolves through the real weapon entry");
        init_weapon(BT_CHARACTER_ROMANTIC, 0);
        check(bt_weapon_stats(&A, 0, &romantic_weapon) == 1,
              "Romantic starting melee weapon resolves through the real weapon entry");
        check_near(romantic_weapon.max_range - bull_weapon.max_range, 50.0f, 0.0f,
                   "Romantic melee weapon type bonus adds 50 max range (romantic_effect_0a.tres:7-14; weapon_service.gd:160-169)");

        init(BT_CHARACTER_RENEGADE);
        float renegade_damage = A.dmg_pct;
        A.item_owned[BT_ITEM_IDX_COFFEE] = 2;
        A.item_owned[BT_ITEM_IDX_SNAKE] = 1;
        bt_recompute_links(&A);
        check_near(A.link_stat[5], 20.0f, 0.0f,
                   "Renegade gains 10 percent damage per common item");

        init(BT_CHARACTER_KING);
        float king_hp = A.max_hp;
        A.item_owned[BT_ITEM_IDX_COFFEE] = 1;
        A.item_owned[BT_ITEM_IDX_SNAKE] = 1;
        A.item_owned[BT_ITEM_IDX_TUMOR] = 1;
        bt_recompute_links(&A);
        check_near(A.link_stat[0], -4.0f, 0.0f,
                   "King counts common items and excludes tumor from the item link");
        int legendary_item = -1;
        for (int i = 0; i < BT_NITEMS; i++)
            if (i != BT_ITEM_IDX_TUMOR && BT_ITEMS[i].tier == 3) { legendary_item = i; break; }
        A.item_owned[BT_ITEM_IDX_COFFEE] = 0;
        A.item_owned[BT_ITEM_IDX_SNAKE] = 0;
        A.item_owned[BT_ITEM_IDX_TUMOR] = 0;
        if (legendary_item >= 0) A.item_owned[legendary_item] = 1;
        bt_recompute_links(&A);
        check_near(A.link_stat[0], 5.0f, 0.0f,
                   "King gains 5 max HP per legendary item");

        init(BT_CHARACTER_BEAST_MASTER);
        int pet_row = -1;
        for (int i = 0; i < BT_NITEM_EFF_ROWS; i++)
            if (BT_ITEM_EFF_ROWS[i].opcode == BT_ITEMEFF_PET &&
                BT_ITEM_EFF_ROWS[i].scene != BT_ISTR_NONE) { pet_row = i; break; }
        A.n_summon_fx = 1;
        A.summon_fx[0].row = (unsigned short)pet_row;
        A.summon_fx[0].is_pet = 1;
        A.summon_fx[0].copies = 2;
        float beast_speed = A.speed_pct;
        bt_recompute_links(&A);
        check_near(A.link_stat[3], 2.0f, 0.0f,
                   "Beast Master gains 2 speed per owned pet effect");

        init(BT_CHARACTER_CRYPTID);
        A.e_used = 2;
        A.ealive[0] = 1; A.eneutral[0] = 1;
        A.ealive[1] = 1; A.eneutral[1] = 1;
        bt_recompute_links(&A);
        check_near(A.regen, 6.0f, 0.0f,
                   "Cryptid gains 3 regeneration per living tree");

        init(BT_CHARACTER_STREAMER);
        int structure_row = -1;
        for (int i = 0; i < BT_NITEM_EFF_ROWS; i++)
            if (BT_ITEM_EFF_ROWS[i].opcode == BT_ITEMEFF_STRUCTURE &&
                BT_ITEM_EFF_ROWS[i].scene != BT_ISTR_NONE) { structure_row = i; break; }
        A.n_summon_fx = 1;
        A.summon_fx[0].row = (unsigned short)structure_row;
        A.summon_fx[0].is_pet = 0;
        A.summon_fx[0].copies = 1;
        float streamer_armor = A.armor;
        bt_recompute_links(&A);
        check_near(A.armor - streamer_armor, 2.0f, 0.0f,
                   "Streamer gains 2 armor per owned structure effect");

        init(BT_CHARACTER_TECHNOMAGE);
        float techno_elem = A.elemental;
        A.stat_raw[8] = 3.0f;
        bt_recompute_links(&A);
        check_near(A.structure_attack_speed, 15.0f, 0.0f,
                   "Technomage gains 5 structure attack speed per elemental damage");
        check_near(A.elemental - techno_elem, 3.0f, 0.0f,
                   "Technomage structure link leaves its source stat unchanged");

        init(BT_CHARACTER_VAMPIRE);
        float vampire_damage = A.dmg_pct;
        float vampire_armor = A.armor;
        A.hp = A.max_hp * 0.5f;
        bt_recompute_links(&A);
        check_near(A.dmg_pct - vampire_damage, 100.0f, 0.0f,
                   "Vampire damage link uses rounded missing-health percent");
        check_near(A.armor - vampire_armor, 10.0f, 0.0f,
                   "Vampire armor link uses five-percent chunks");
        check_near(A.lifesteal, 16.0f, 0.0f,
                   "Vampire lifesteal link truncates three-percent chunks");
        A.hp = A.max_hp;
        bt_recompute_links(&A);
        check_near(A.link_stat[5], 0.0f, 0.0f,
                   "Vampire missing-health links are zero at full health");

        init(BT_CHARACTER_ARMS_DEALER);
        check_near(A.gain_explosion_damage, 1.33f, 1e-6f,
                   "Arms Dealer increases explosion damage gains by 33 percent");
        check_near(A.gain_piercing_damage, 1.33f, 1e-6f,
                   "Arms Dealer increases piercing damage gains by 33 percent");
        check_near(A.gain_bounce_damage, 1.33f, 1e-6f,
                   "Arms Dealer increases bounce damage gains by 33 percent");
        check_near(A.gain_damage_against_bosses, 1.33f, 1e-6f,
                   "Arms Dealer increases boss damage gains by 33 percent");
        A.scalar_effect[BT_ISTR_EXPLOSION_DAMAGE] = 10.0f;
        A.scalar_effect[BT_ISTR_DAMAGE_AGAINST_BOSSES] = 10.0f;
        check_near(bt_explosion_damage(&A), 13.3f, 1e-5f,
                   "explosion damage uses the modified gain");
        check_near(bt_temporal_target_damage_mult(&A, BT_ISTR_DAMAGE_AGAINST_BOSSES), 1.133f, 1e-5f,
                   "boss damage uses the modified gain");
        check_near(A.scalar_effect[BT_ISTR_PIERCING_DAMAGE] * A.gain_piercing_damage,
                   0.0f, 0.0f, "piercing damage gain bucket is available to weapon stats");
        check_near(A.scalar_effect[BT_ISTR_BOUNCE_DAMAGE] * A.gain_bounce_damage,
                   0.0f, 0.0f, "bounce damage gain bucket is available to weapon stats");
    }

    demon_episode();
    burning_character_effects();
    explosive_character_effects();
    arsonist_death_triggers();
    movement_step_effects();
    material_pickup_effects();

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
