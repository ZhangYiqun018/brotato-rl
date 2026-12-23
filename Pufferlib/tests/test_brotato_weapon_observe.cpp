/* tests/test_brotato_weapon_observe.cpp
 *
 * Source-backed tests for the appended weapon / shop / profile observation
 * block (ocean/brotato/brotato_weapon_observe.h bt_weapon_observe_append).
 *
 * The block extends bt_core_observe from 79 to 161 floats:
 *   [79 .. 126]  six weapon records x 8 fields
 *   [127.. 138]  four typed shop offers x 3 fields
 *   [139.. 140]  profile: character, weapon slot limit
 *   [141.. 160]  shop action: currency flag, 4 offers x (price/eligible/
 *                affordable/buyable), reroll (price/free/available)
 *
 * Sources:
 *   weapon.gd:28,232-248        Weapon.tier / is_cursed / _current_cooldown
 *   weapon_stats.gd:4           cooldown in ticks (60 ticks per second)
 *   item_parent_data.gd:6,11    ItemParentData.Tier 0 COMMON .. 5 DANGER_5
 *   weapon_data.gd:8-9          WeaponData.Type { MELEE, RANGED }
 *   category.gd:3               Category { ITEM, WEAPON }
 *   player_run_data.gd:434      weapon_slot default 6
 *   bull_effect_5.tres          Bull weapon_slot 0 (stays weaponless)
 *
 * These are observable-behaviour tests: they drive the real encoder on a real
 * BtState and check the emitted floats and the documented empty encodings. They
 * derive every weapon id and effective stat from the generated tables / the
 * canonical bt_weapon_stats, never from a hardcoded row index or source text.
 *
 * Build and run:
 *     c++ -O2 -o build/test_brotato_weapon_observe \
 *         tests/test_brotato_weapon_observe.cpp -lm
 *     ./build/test_brotato_weapon_observe
 *
 * Exit code 0 = all checks passed.
 */

#include "../ocean/brotato/brotato_core.h"
#include "../ocean/brotato/brotato_weapon_observe.h"

#include <stdio.h>

static int g_failures = 0;
static int g_checks = 0;

static void check(int cond, const char* msg) {
    g_checks++;
    if (!cond) { g_failures++; printf("  FAIL: %s\n", msg); }
}

static void check_near(float got, float want, float tol, const char* msg) {
    g_checks++;
    if (!(got - want <= tol && want - got <= tol)) {
        g_failures++;
        printf("  FAIL: %s (got %.7g want %.7g)\n", msg, (double)got, (double)want);
    }
}

/* BtState embeds two physics worlds; keep the big state static. */
static BtState S;

static const float SENT = -12345.0f;

static int any_nonzero(const float* o, int from, int to) {
    for (int i = from; i < to; i++) if (o[i] != 0.0f) return 1;
    return 0;
}

static int find_kind(int kind) {
    for (int i = 0; i < BT_NWEAPONS; i++) if ((int)BT_WEAPONS[i].kind == kind) return i;
    return -1;
}

int main(void) {
    float o[BT_OBS_SIZE];

    printf("[1] width and wiring\n");
    /* obs 165..173 (v4 shop block): lock flags, crate offer, level-up reroll
     * price, read back from the state the shop actions set. */
    {
        S.shop_locked[1] = 1;
        S.shop_locked[3] = 2;
        S.crate_kind = BT_SHOP_ITEM;
        S.crate_id = 5;
        S.crate_cursed = 1;
        S.lvl_reroll_price = 7;
        for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
        bt_core_observe(&S, o);
        check(o[165] == 0.0f && o[166] == 1.0f && o[167] == 0.0f && o[168] == 1.0f,
              "obs 165..168 = per-offer lock flag");
        check(o[169] == (float)BT_SHOP_ITEM, "obs 169 = crate offer kind");
        check_near(o[170], 6.0f, 1e-6f, "obs 170 = crate id lo ((5 & 127) + 1)");
        check_near(o[483], 0.0f, 1e-6f, "obs 483 = crate id hi (5 >> 7)");
        check(o[171] == 1.0f, "obs 171 = crate cursed");
        check(o[172] == 1.0f, "obs 172 = crate ready");
        check(o[173] == 7.0f, "obs 173 = level-up reroll price");
        S.crate_kind = BT_SHOP_NONE;
        S.crate_id = 0; S.crate_cursed = 0; S.lvl_reroll_price = 0;
        for (int i = 0; i < 4; i++) S.shop_locked[i] = 0;
        for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
        bt_core_observe(&S, o);
        check(o[169] == 0.0f && o[170] == 0.0f && o[171] == 0.0f && o[172] == 0.0f && o[483] == 0.0f,
              "no crate offer -> all crate slots and id_hi are zero");
    }

    check(BT_OBS_SIZE == 875,
          "observation width is 875 (737 v7 + 138 v8 extension)");
    check(BT_OBS_TARGET == 714 && BT_OBS_T_STATS == 4 && BT_OBS_T_LOCKS == 4 &&
          BT_OBS_T_CRATE == 4 && BT_OBS_T_LVLRR == 1 && BT_OBS_T_ITEMS == BT_NITEMS &&
          BT_OBS_T_BAN == 1 && BT_OBS_T_LVLOFF == 4 && BT_OBS_T_ID_HI == 11 &&
          BT_OBS_T_STEAL == 5 && BT_OBS_T_V7 == 248 && BT_OBS_T_V8 == 138,
          "the appended v8 target block is 4 + 4 + 4 + 1 + 294 + 1 + 4 + 11 + 5 + 248 + 138");
    check(BT_ACTIONS == 56, "action space is 56 (21 v3 + lock 21..24, ban 25..28, crate 29/30, DLC 2 meca 31..51, steal 52..55)");
    check(BT_OBS_SIZE_PINNED == 875 && BT_OBS_SIZE == BT_OBS_SIZE_PINNED,
          "the literal pin gen_obs_tables.py emits equals the composed BT_OBS_SIZE");
    check(BT_OBS_WEAPONS == 48 && BT_OBS_SHOP_EXT == 12 && BT_OBS_PROFILE == 2 &&
          BT_OBS_SHOP_ACTION == 20,
          "block component sizes are 48 / 12 / 2 / 20");
    check(BT_OBS_WEAPON_SIZE == 82, "block size is 82");
    check(BT_WEAPON_SLOTS == 6, "six weapon slots");

    bt_core_init(&S, 1234u, 0, 1, (unsigned short)BT_CHARACTER_BULL, (unsigned short)BT_WEAPON_NONE);
    check((int)S.character == BT_CHARACTER_BULL, "Bull profile seeds character_id 0");
    check(S.weapon_slot_limit == 0, "Bull's weapon_slot effect value 0 -> zero slots");
    int weaponless = 1;
    for (int i = 0; i < BT_WEAPON_SLOTS; i++)
        if (S.wpn_id[i] != BT_WEAPON_NONE) weaponless = 0;
    check(weaponless, "Bull starts with no weapon in any slot");

    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    bt_core_observe(&S, o);
    int tail_written = 1;
    for (int i = 79; i < BT_OBS_SIZE; i++) if (o[i] == SENT) tail_written = 0;
    check(tail_written, "bt_core_observe writes the appended 82-float block");

    printf("[2] Bull: empty slots and profile\n");
    check(!any_nonzero(o, 79, 127), "six empty weapon slots emit eight 0.0 each");
    check(!any_nonzero(o, 127, 139), "empty shop offers emit 0.0 / 0.0 / 0.0");
    check(!any_nonzero(o, 141, 161), "an empty shop-action block emits all 0.0");
    check_near(o[139], 1.0f, 1e-6f,
               "profile character: Bull (id 0) -> integer code 1");
    check_near(o[140], 0.0f, 1e-6f, "profile slot limit: Bull 0 / 6 = 0.0");

    printf("[3] occupied slot, typed offers, Knight profile\n");
    bt_core_init(&S, 4321u, 0, 1, (unsigned short)BT_CHARACTER_BULL, (unsigned short)BT_WEAPON_NONE);
    int wid = find_kind(BT_WEAPON_KIND_MELEE);
    check(wid >= 0, "BT_WEAPONS holds a melee weapon");
    if (wid < 0) wid = 0;

    S.wpn_id[0] = (unsigned short)wid;
    S.wpn_tier[0] = 2;
    S.wpn_cursed[0] = 1;
    S.wpn_count = 1;
    S.shop_kind[0] = BT_SHOP_ITEM;
    S.shop_id[0] = 5;
    S.shop_cursed[0] = 1;
    S.shop_kind[1] = BT_SHOP_WEAPON;
    S.shop_id[1] = 3;
    S.shop_cursed[1] = 0;
    S.character = (unsigned short)BT_CHARACTER_KNIGHT;
    S.scalar_effect[BT_ISTR_WEAPON_SLOT] = 6;
    float half_period = 0.0f;
    {
        BtPlayerWeaponStats st;
        bt_weapon_stats(&S, 0, &st);
        half_period = (float)st.cooldown * 0.5f;
        S.wpn_cd[0] = half_period;      /* halfway through the attack cooldown */
    }

    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    check(bt_weapon_observe_append(&S, o, 79) == 161,
          "bt_weapon_observe_append returns 161");

    check_near(o[79], (float)((wid & BT_OBS_ID_LO_MASK) + 1u), 1e-6f,
               "weapon id lo -> (index & 127) + 1");
    check_near(o[80], 0.5f, 1e-6f, "tier 2 -> 2/4");
    check_near(o[81], (float)BT_WEAPONS[wid].kind, 1e-6f, "kind comes from the table");
    {
        BtPlayerWeaponStats st;
        bt_weapon_stats(&S, 0, &st);
        float cd = st.cooldown > 0 ? (float)st.cooldown_left / (float)st.cooldown : 0.0f;
        if (cd < 0.0f) cd = 0.0f; else if (cd > 1.0f) cd = 1.0f;
        check_near(cd, 0.5f, 1e-5f, "half-period countdown is observable in combat");
        check_near(o[82], cd, 1e-6f, "cooldown = clamp(cooldown_left/cooldown)");
        check_near(o[83], (float)st.damage * 0.1f, 1e-6f, "damage * 0.1");
        check_near(o[84], (float)st.max_range / BT_ARENA_W, 1e-5f, "range / arena_w");
        check_near(o[85], st.crit_chance, 1e-6f, "crit_chance raw");
    }
    check_near(o[86], 1.0f, 1e-6f, "cursed flag 1.0");
    check(!any_nonzero(o, 87, 127), "the other five weapon slots emit 0.0");

    check_near(o[127], (float)BT_SHOP_ITEM, 1e-6f, "item offer type 1.0");
    check_near(o[128], 6.0f, 1e-6f, "item id lo -> (5 & 127) + 1 = 6");
    check_near(o[129], 1.0f, 1e-6f, "item offer cursed");
    check_near(o[130], (float)BT_SHOP_WEAPON, 1e-6f, "weapon offer type 2.0");
    check_near(o[131], 4.0f, 1e-6f,
               "weapon id lo -> (3 & 127) + 1 = 4");
    check_near(o[132], 0.0f, 1e-6f, "weapon offer not cursed");
    check(!any_nonzero(o, 133, 139), "empty offers 3 and 4 emit 0.0 / 0.0 / 0.0");

    check_near(o[139], (float)(BT_CHARACTER_KNIGHT + 1), 1e-6f,
               "profile character: Knight -> integer code 2");
    check_near(o[140], 1.0f, 1e-6f, "profile slot limit: 6 / 6 = 1.0");

    printf("[4] empty sentinel never collides with a real weapon\n");
    check(o[79] != 0.0f, "weapon index 0 emits a nonzero id (0.0 is the empty sentinel)");

    printf("[5] shop phase: no live weapon attack clock\n");
    /* The shop scene has no Weapon node and therefore no attack clock, so the
     * cooldown feature reads 0.0 (ready) while the stored countdown survives
     * into the next arena step - a shop row never invents a countdown. */
    float cd_saved = S.wpn_cd[0];
    BtPlayerWeaponStats st5;
    bt_weapon_stats(&S, 0, &st5);
    S.phase = 1;
    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    check(bt_weapon_observe_append(&S, o, 79) == 161, "shop row still writes 82 floats");
    check_near(o[82], 0.0f, 1e-6f, "phase 1 emits cooldown_frac 0.0");
    check(S.wpn_cd[0] == cd_saved, "the stored cooldown counter is not reset by the observer");
    check_near(o[80], 0.5f, 1e-6f, "tier is unchanged in the shop");
    check_near(o[83], (float)st5.damage * 0.1f, 1e-6f, "damage is unchanged in the shop");
    check_near(o[86], 1.0f, 1e-6f, "cursed is unchanged in the shop");
    check_near(o[139], (float)(BT_CHARACTER_KNIGHT + 1), 1e-6f,
               "profile is unchanged in the shop");

    S.phase = 0;
    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    bt_weapon_observe_append(&S, o, 79);
    check_near(o[82], 0.5f, 1e-5f, "phase 0 restores the live cooldown fraction");

    printf("[6] actionable shop block: exact price / eligibility / reroll\n");
    /* Fresh Knight shop row with two live offers (one item, one weapon). */
    bt_core_init(&S, 777u, 0, 1, (unsigned short)BT_CHARACTER_KNIGHT, (unsigned short)BT_WEAPON_NONE);
    S.character = (unsigned short)BT_CHARACTER_KNIGHT;
    S.wave = 5;
    S.materials = 1000.0f;
    S.phase = 1;
    S.paid_rerolls = 0;
    S.free_rerolls_remaining = 0;
    S.has_bonus_free_reroll = 0;
    for (int i = 0; i < 4; i++) { S.shop_kind[i] = BT_SHOP_NONE; S.shop_id[i] = 0; }
    S.shop_kind[0] = BT_SHOP_ITEM; S.shop_id[0] = 5;
    int woffer = find_kind(BT_WEAPON_KIND_RANGED);
    if (woffer < 0) { printf("FAIL: ranged weapon fixture missing\n"); return 1; }
    S.shop_kind[1] = BT_SHOP_WEAPON; S.shop_id[1] = (unsigned short)woffer;

    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    check(bt_weapon_observe_append(&S, o, 79) == 161, "shop-action row returns 161");

    check_near(o[141], 0.0f, 1e-6f, "Knight currency is gold (currency_is_hp 0.0)");
    check(o[142] > 0.0f && o[145] == 1.0f, "item offer is priced and buyable");
    check(o[146] > 0.0f && o[147] == 0.0f && o[149] == 0.0f,
          "Knight cannot buy a ranged weapon even when it is affordable");
    check(!any_nonzero(o, 150, 158), "absent offers have no price or buy action");
    float item_price = o[142];
    S.shop_available = 3;
    bt_progress_shop_action(&S, 1);
    check(S.shop_kind[1] == BT_SHOP_WEAPON && S.materials == 1000.0f,
          "ineligible ranged offer remains unsold and costs no gold");
    S.materials = item_price - 1.0f;
    bt_weapon_observe_append(&S, o, 79);
    check(o[144] == 0.0f && o[145] == 0.0f, "item becomes unaffordable below its price");
    bt_progress_shop_action(&S, 0);
    check(S.shop_kind[0] == BT_SHOP_ITEM, "unaffordable offer cannot be purchased");
    S.materials = item_price;
    S.shop_timer = 1;
    bt_weapon_observe_append(&S, o, 79);
    check(o[144] == 1.0f && o[145] == 0.0f, "purchase delay blocks an affordable offer");
    bt_progress_shop_action(&S, 0);
    check(S.shop_kind[0] == BT_SHOP_ITEM, "purchase delay leaves the offer intact");
    bt_weapon_observe_append(&S, o, 79);
    check(o[144] == 1.0f && o[145] == 1.0f, "item becomes buyable at its price");
    bt_progress_shop_action(&S, 0);
    check(S.shop_kind[0] == BT_SHOP_NONE && S.materials == 0.0f,
          "buyable item costs the observed price and clears the offer");
    S.materials = 1000.0f;

    /* Free reroll: source zeroes the price (base_shop.gd:479-483). */
    S.free_rerolls_remaining = 1;
    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    bt_weapon_observe_append(&S, o, 79);
    check_near(o[158], 0.0f, 1e-6f, "free reroll price is 0.0");
    check_near(o[159], 1.0f, 1e-6f, "free reroll flag is 1.0");
    check_near(o[160], 1.0f, 1e-6f, "free reroll is available");
    S.free_rerolls_remaining = 0;

    /* Unaffordable paid reroll -> unavailable. */
    S.materials = 0.5f;
    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    bt_weapon_observe_append(&S, o, 79);
    check_near(o[160], 0.0f, 1e-6f, "unaffordable paid reroll is unavailable");
    S.materials = 1000.0f;

    /* Shop actions are absent outside the shop, even with stale offer state. */
    S.phase = 0;
    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    bt_weapon_observe_append(&S, o, 79);
    check(!any_nonzero(o, 141, 161), "shop actions are absent outside the shop phase");

    /* Demon: hp_shop prices in max-HP units; reroll stays gold. */
    S.phase = 1;
    S.character = (unsigned short)BT_CHARACTER_DEMON;
    S.paid_rerolls = 0;
    S.free_rerolls_remaining = 0;
    S.has_bonus_free_reroll = 0;
    S.shop_kind[0] = BT_SHOP_ITEM; S.shop_id[0] = 5; S.shop_available = 3;
    S.materials = 0.0f;
    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    bt_weapon_observe_append(&S, o, 79);
    check_near(o[141], 1.0f, 1e-6f, "Demon currency_is_hp is 1.0");
    check(o[142] > 0.0f && o[144] == 1.0f,
          "Demon can afford an HP-priced item with no gold");
    check(o[158] > 0.0f && o[160] == 0.0f,
          "Demon cannot pay a gold reroll with HP");
    float reroll_price = o[158];
    S.materials = reroll_price;
    bt_weapon_observe_append(&S, o, 79);
    check(o[160] == 1.0f, "Demon can reroll when gold reaches the observed price");

    printf("[7] armor slot carries the ARMOR STAT, not the player's truncated armor\n");
    /* bt_core_observe o[3] = Utils.get_stat(stat_armor_hash, 0) / 20, the value
     * the bridge mod reads (rl_obs.gd:974).  The player's own armour used by the
     * damage path (player.gd:353 max_stats.armor = get_stat as int, stored in
     * s->armor) is truncated and must NOT feed the observation. */
    bt_core_init(&S, 606u, 0, 1, (unsigned short)BT_CHARACTER_BULL, (unsigned short)BT_WEAPON_NONE);
    S.stat_gain[2] = 1.0f;
    S.stat_raw[2] = 3.5f;       /* fractional armor stat */
    S.temp_stat[2] = 0.0f;
    S.link_stat[2] = 0.0f;
    S.armor = 3.0f;             /* what bt_core_stat_sync would store (int cast) */
    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    bt_core_observe(&S, o);
    check_near(o[3], 3.5f * 0.05f, 1e-6f, "o[3] = armor stat / 20 (3.5 -> 0.175)");
    check(o[3] != S.armor * 0.05f, "o[3] is not the truncated s->armor / 20 (0.15)");

    printf("[8] projectile slots: three nearest within BT_OBS_PROJ_MAX_D2, distinct\n");
    /* The bridge mod reports a projectile only while its squared distance is
     * below PROJ_MAX_D2 = 70000 (rl_obs.gd:70, state_contract.json obs[68..76]).
     * Under the old 512^2 = 262144 cutoff a projectile at 300 px (90000) would
     * have been reported; it must not be. */
    bt_core_init(&S, 909u, 0, 1, (unsigned short)BT_CHARACTER_BULL, (unsigned short)BT_WEAPON_NONE);
    S.pr_used = 5;   /* the raw projectile fixtures below populate slots 0..4 */
    check_near(BT_OBS_PROJ_MAX_D2, 70000.0f, 1e-3f, "cutoff constant is 70000 (the bridge value)");
    S.px = 0.0f; S.py = 0.0f;
    S.pralive[0] = 1; S.prx[0] = 100.0f; S.pry[0] = 0.0f; S.prdmg[0] = 7.0f;  /* d2 = 10000 */
    S.pralive[1] = 1; S.prx[1] = 300.0f; S.pry[1] = 0.0f; S.prdmg[1] = 9.0f;  /* d2 = 90000  */
    S.pralive[2] = 1; S.prx[2] = 50.0f;  S.pry[2] = 0.0f; S.prdmg[2] = 5.0f;  /* d2 = 2500   */
    /* An enemy-fired shot names its firing enemy slot (0xFFFF = not one). */
    S.prsrc[0] = 0; S.prsrc[1] = 0; S.prsrc[2] = 0;
    S.prfriendly[0] = 0; S.prfriendly[1] = 0; S.prfriendly[2] = 0;
    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    bt_core_observe(&S, o);
    check_near(o[68], 50.0f / BT_ARENA_W, 1e-6f, "slot 0 nearest projectile dx / arena_w");
    check_near(o[69], 0.0f, 1e-6f, "slot 0 dy");
    check_near(o[70], 0.5f, 1e-6f, "slot 0 damage * 0.1");
    check_near(o[71], 100.0f / BT_ARENA_W, 1e-6f, "slot 1 second-nearest projectile");
    check_near(o[73], 0.7f, 1e-6f, "slot 1 damage * 0.1");
    check(!any_nonzero(o, 74, 77), "slot 2 empty: the 90000 projectile is beyond the 70000 cutoff");
    check(S.pralive[0] == 1 && S.pralive[1] == 1 && S.pralive[2] == 1,
          "the observer restores the consumed markers");

    /* Decisive single-projectile check: inside 262144 but outside 70000. */
    S.pralive[0] = S.pralive[1] = S.pralive[2] = 0;
    S.pralive[4] = 1; S.prx[4] = 400.0f; S.pry[4] = 0.0f; S.prdmg[4] = 3.0f;  /* d2 = 160000 */
    S.prsrc[4] = 0; S.prfriendly[4] = 0;
    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    bt_core_observe(&S, o);
    check(!any_nonzero(o, 68, 77),
          "a lone projectile at d2 = 160000 (>70000, <262144) is not reported");

    /* Nearer-first ordering across distinct projectiles. */
    S.pralive[4] = 0;
    S.pralive[0] = 1; S.prx[0] = 100.0f; S.pry[0] = 0.0f; S.prdmg[0] = 1.0f; S.prsrc[0] = 0;
    S.pralive[1] = 1; S.prx[1] = -100.0f; S.pry[1] = 100.0f; S.prdmg[1] = 2.0f; S.prsrc[1] = 0;
    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    bt_core_observe(&S, o);
    check_near(o[68], 100.0f / BT_ARENA_W, 1e-6f, "the nearer projectile fills slot 0");
    check_near(o[71], -100.0f / BT_ARENA_W, 1e-6f, "the farther projectile fills slot 1");

    /* A charmed enemy's shot is friendly (hits enemies) but is still parented
     * under EnemyProjectiles, so it stays in the observation. */
    S.pralive[0] = 1; S.prx[0] = 100.0f; S.pry[0] = 0.0f; S.prdmg[0] = 4.0f;
    S.prsrc[0] = 7; S.prfriendly[0] = 1;
    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    bt_core_observe(&S, o);
    check_near(o[68], 100.0f / BT_ARENA_W, 1e-6f, "a charmed enemy shot is still reported");

    /* A pet/turret or item special projectile lives in the player container and
     * must NOT fill an enemy-projectile slot (friendly, no source enemy). */
    S.pralive[1] = 0;
    S.pralive[0] = 1; S.prx[0] = 10.0f; S.pry[0] = 0.0f; S.prdmg[0] = 4.0f;
    S.prsrc[0] = 0xFFFFu; S.prfriendly[0] = 1;
    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    bt_core_observe(&S, o);
    check(!any_nonzero(o, 68, 77), "a friendly pet/turret shot is not an enemy projectile");

    printf("[9] v6 target block: all-item counts, high ID buckets, action mask\n");
    bt_core_init(&S, 4242u, 0, 1, (unsigned short)BT_CHARACTER_DEMON, (unsigned short)BT_WEAPON_NONE);
    S.harvest = 7.5f;
    S.luck = 12.0f;
    for (int i = 0; i < BT_NITEMS; i++) S.item_owned[i] = 0;
    S.item_owned[BT_ITEM_IDX_BAG] = 2;
    S.item_owned[BT_ITEM_IDX_RECYCLING_MACHINE] = 9;
    S.item_owned[BT_NITEMS - 1] = 4;
    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    bt_core_observe(&S, o);
    check_near(o[161], 0.075f, 1e-6f, "harvesting / 100");
    check_near(o[162], 0.12f, 1e-6f, "luck / 100");
    check_near(o[163], 0.0f, 1e-6f, "endless factor is 0 through wave 20");
    check_near(o[164], (float)S.wave / 50.0f, 1e-6f, "wave / 50");
    check(!any_nonzero(o, 165, 174), "locks / crate offer / level-up reroll are absent (all 0.0) in a fresh state");
    check_near(o[174 + BT_ITEM_IDX_BAG], 2.0f / 6.0f, 1e-6f, "item bag owned x2 -> 2/(2+4)");
    check_near(o[174 + BT_ITEM_IDX_RECYCLING_MACHINE], 9.0f / 13.0f, 1e-6f, "item recycling_machine owned x9 -> 9/(9+4)");
    check_near(o[174 + BT_NITEMS - 1], 4.0f / 8.0f, 1e-6f, "last item owned x4 -> 4/(4+4)");
    check_near(o[174 + BT_ITEM_IDX_ACID], 0.0f, 1e-6f, "an unowned item -> 0.0");

    /* RunData.get_endless_factor() is 0 at wave 20 and grows past it; the slot
     * is the squashed factor, so a wave-30 run reports a nonzero value. */
    S.wave = 30;
    bt_core_observe(&S, o);
    check(o[163] > 0.0f && o[163] < 1.0f, "endless factor is squashed into (0,1) past wave 20");
    check_near(o[164], 0.6f, 1e-6f, "wave 30 / 50");
    S.wave = 1;

    /* The per-phase action mask. */
    {
        unsigned char mask[BT_ACTIONS];
        S.phase = 0;
        bt_action_mask(&S, mask);
        int legal = 0, bad = 0;
        for (int i = 0; i < BT_ACTIONS; i++) { legal += mask[i] != 0; if (i > 8 && mask[i]) bad++; }
        check(legal == 9 && bad == 0, "combat mask exposes only 0..8");
        S.phase = 1;
        for (int i = 0; i < 4; i++) { S.shop_kind[i] = (unsigned char)BT_SHOP_NONE; S.shop_id[i] = 0; }
        S.materials = 1000.0f; S.shop_timer = 0; S.free_rerolls_remaining = 1;
        S.wpn_count = 0;
        for (int i = 0; i < BT_WEAPON_SLOTS; i++) S.wpn_id[i] = BT_WEAPON_NONE;
        bt_action_mask(&S, mask);
        check(mask[BT_ACT_REROLL] && mask[BT_ACT_SKIP], "an empty shop still rerolls (free) and skips");
        check(!mask[0] && !mask[BT_ACT_LOCK0] && !mask[BT_ACT_BAN0] &&
              !mask[BT_ACT_RECYCLE0] && !mask[BT_ACT_COMBINE0],
              "nothing to buy/lock/ban/recycle/combine without a live offer or an owned weapon");

        S.character = (unsigned short)BT_CHARACTER_DEMON;
        S.scalar_effect[BT_ISTR_WEAPON_SLOT] = 6;
        S.shop_kind[0] = (unsigned char)BT_SHOP_ITEM; S.shop_id[0] = 5;
        S.shop_kind[1] = (unsigned char)BT_SHOP_WEAPON; S.shop_id[1] = 118;   /* ghost scepter tier 1 */
        bt_action_mask(&S, mask);
        check(mask[0] && mask[BT_ACT_LOCK0] && mask[BT_ACT_BAN0],
              "an affordable ITEM offer is buyable, lockable and bannable");
        check(mask[BT_ACT_LOCK0 + 1] && !mask[BT_ACT_BAN0 + 1],
              "a WEAPON offer is lockable but never bannable (shop_item.gd:106-109)");
        S.shop_timer = 3;
        bt_action_mask(&S, mask);
        check(!mask[0] && mask[BT_ACT_REROLL] && mask[BT_ACT_SKIP],
              "the purchase-delay timer masks BUYS only: it lives in the container's "
              "buy/steal handlers (shop_items_container.gd:57-73,80-94), so the reroll "
              "button and skip stay live");
        S.shop_timer = 0;
        /* Demon prices in max HP (hp_shop), so make slot 0 unaffordable with Bull's gold. */
        S.character = (unsigned short)BT_CHARACTER_BULL;
        S.materials = 0.0f;
        bt_action_mask(&S, mask);
        check(!mask[0] && mask[BT_ACT_LOCK0], "an unaffordable ITEM offer is not buyable but is lockable");
        S.character = (unsigned short)BT_CHARACTER_DEMON;

        S.wpn_id[0] = 118; S.wpn_count = 1;
        bt_action_mask(&S, mask);
        check(mask[BT_ACT_RECYCLE0] && !mask[BT_ACT_COMBINE0],
              "a lone weapon recycles but cannot combine (can_combine needs a second copy)");
        S.wpn_id[1] = 118; S.wpn_count = 2;
        bt_action_mask(&S, mask);
        check(mask[BT_ACT_COMBINE0] && mask[BT_ACT_COMBINE0 + 1],
              "two copies of the same variant can be combined");
        S.wpn_id[0] = S.wpn_id[1] = BT_WEAPON_NONE; S.wpn_count = 0;
        S.shop_kind[0] = S.shop_kind[1] = (unsigned char)BT_SHOP_NONE;
        S.shop_id[0] = S.shop_id[1] = 0; S.materials = 1000.0f;

        /* level-up: only present offers, reroll needs more than one offer and gold */
        S.phase = 2;
        S.crate_kind = (unsigned char)BT_SHOP_NONE;
        for (int i = 0; i < 4; i++) S.lvl_offers[i] = 0;
        /* row+1 encoding: these are BT_UPGRADES rows 3 and 7 */
        S.lvl_offers[0] = 4; S.lvl_offers[1] = 8; S.lvl_reroll_price = 5;
        bt_action_mask(&S, mask);
        check(mask[0] && mask[1] && !mask[2] && !mask[3] && mask[BT_ACT_REROLL],
              "level-up exposes only the present offers, reroll with an affordable price");
        S.materials = 1.0f;
        bt_action_mask(&S, mask);
        check(!mask[BT_ACT_REROLL], "an unaffordable level-up reroll is masked");
        S.materials = 1000.0f; S.lvl_offers[1] = 0;
        bt_action_mask(&S, mask);
        check(!mask[1] && !mask[BT_ACT_REROLL], "a single offer hides the reroll and masks the absent slot");
        /* The weapon-slot-upgrade level-up state: slot 0 holds the sentinel
         * offer, slots 1..3 hold 0 (absent).  An absent slot must NOT read as
         * present (bt_progress_choose_upgrade would index a bogus row). */
        S.lvl_offers[0] = (unsigned short)BT_UPGRADE_SLOT_OFFER;
        for (int i = 1; i < 4; i++) S.lvl_offers[i] = 0;
        bt_action_mask(&S, mask);
        check(mask[0] && !mask[1] && !mask[2] && !mask[3],
              "the weapon-slot sentinel offer is present; absent (0) slots are not");
        /* An out-of-range value (beyond BT_NUPGRADES) is also absent. */
        S.lvl_offers[1] = (unsigned short)(BT_NUPGRADES + 1);
        bt_action_mask(&S, mask);
        check(!mask[1], "an out-of-range level-up slot value reads as absent");
        for (int i = 0; i < 4; i++) S.lvl_offers[i] = 0;

        S.phase = 0;
    }

    printf("[10] shop-owned slots 165..173 + the crate-phase mask\n");
    bt_core_init(&S, 777u, 0, 1, (unsigned short)BT_CHARACTER_DEMON, (unsigned short)BT_WEAPON_NONE);
    S.shop_locked[0] = 1; S.shop_locked[1] = 0; S.shop_locked[2] = 2; S.shop_locked[3] = 0;
    S.crate_kind = (unsigned char)BT_SHOP_ITEM;
    S.crate_id = 42;
    S.crate_cursed = 1;
    S.lvl_reroll_price = 37;
    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    bt_core_observe(&S, o);
    check_near(o[165], 1.0f, 1e-6f, "locked slot 0 -> 1.0");
    check_near(o[166], 0.0f, 1e-6f, "unlocked slot 1 -> 0.0");
    check_near(o[167], 1.0f, 1e-6f, "locked slot 2 (rank 2) -> 1.0");
    check_near(o[168], 0.0f, 1e-6f, "unlocked slot 3 -> 0.0");
    check_near(o[169], (float)BT_SHOP_ITEM, 1e-6f, "crate kind");
    check_near(o[170], 43.0f, 1e-6f, "crate id lo ((42 & 127) + 1)");
    check_near(o[483], 0.0f, 1e-6f, "crate id hi (42 >> 7)");
    check_near(o[171], 1.0f, 1e-6f, "crate cursed");
    check_near(o[172], 1.0f, 1e-6f, "crate ready");
    check_near(o[173], 37.0f, 1e-6f, "level-up reroll price (raw gold units)");

    {
        unsigned char mask[BT_ACTIONS];
        S.phase = 2;
        bt_action_mask(&S, mask);
        int legal = 0;
        for (int i = 0; i < BT_ACTIONS; i++) legal += mask[i] != 0;
        check(legal == 2 && mask[BT_ACT_CRATE_TAKE] && mask[BT_ACT_CRATE_RECYCLE],
              "an open crate offer exposes only the take / recycle pair");
        S.crate_kind = (unsigned char)BT_SHOP_NONE;
        for (int i = 0; i < 4; i++) S.lvl_offers[i] = 0;
        S.lvl_offers[0] = 4; S.lvl_offers[1] = 8; S.lvl_reroll_price = 5; S.materials = 1000.0f;
        bt_action_mask(&S, mask);
        legal = 0;
        for (int i = 0; i < BT_ACTIONS; i++) legal += mask[i] != 0;
        check(legal == 3 && mask[0] && mask[1] && mask[BT_ACT_REROLL] && !mask[BT_ACT_CRATE_TAKE],
              "no crate offer -> the present level-up choices plus an affordable reroll");
        S.phase = 0;
    }

    printf("[11] v6 tail: ban budget + level-up offer presence + high ID buckets\n");
    bt_core_init(&S, 4242u, 0, 1, (unsigned short)BT_CHARACTER_DEMON, (unsigned short)BT_WEAPON_NONE);
    check(S.ban_mode == 1 && S.ban_tokens == BT_BAN_MAX_TOKEN,
          "a fresh run starts with ban_mode on and BT_BAN_MAX_TOKEN tokens");
    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    bt_core_observe(&S, o);
    check_near(o[468], 1.0f, 1e-6f, "obs[468] = ban_tokens / BT_BAN_MAX_TOKEN (8/8)");
    check(!any_nonzero(o, 469, 473), "no level-up offer -> all four presence flags are 0.0");
    S.ban_tokens = 3;
    bt_core_observe(&S, o);
    check_near(o[468], 3.0f / (float)BT_BAN_MAX_TOKEN, 1e-6f, "ban budget is normalised by BT_BAN_MAX_TOKEN");
    S.ban_mode = 0;
    bt_core_observe(&S, o);
    check_near(o[468], 0.0f, 1e-6f, "ban mode off -> the ban budget field is 0.0");
    S.ban_mode = 1;
    S.lvl_offers[0] = 1;
    S.lvl_offers[1] = (unsigned short)BT_UPGRADE_SLOT_OFFER;
    S.lvl_offers[2] = 0;
    S.lvl_offers[3] = (unsigned short)(BT_NUPGRADES + 5);
    bt_core_observe(&S, o);
    check(o[469] == 1.0f && o[470] == 1.0f && o[471] == 0.0f && o[472] == 0.0f,
          "presence is 1.0 for a row-0 offer and the sentinel, 0.0 for absent/out-of-range");
    check_near(o[27], 0.0f, 1e-6f, "slot 0 row 0 (max_hp) emits stat 0");
    check_near(o[28], 0.3f, 1e-6f, "slot 0 row 0 emits the raw value 3.0 -> 0.3");
    /* Verify ID >= 256 splits cleanly across lo (1..128) and hi (2). */
    S.wpn_id[0] = (unsigned short)(BT_NWEAPONS - 1);
    S.wpn_count = 1;
    S.shop_kind[0] = BT_SHOP_ITEM;
    S.shop_id[0] = (unsigned short)(BT_NITEMS - 1);
    S.crate_kind = BT_SHOP_WEAPON;
    S.crate_id = 257;
    bt_core_observe(&S, o);
    check_near(o[79], (float)(((BT_NWEAPONS - 1) & 127) + 1), 1e-6f, "weapon id 319 lo");
    check_near(o[473], (float)((BT_NWEAPONS - 1) >> 7), 1e-6f, "weapon id 319 hi");
    check_near(o[128], (float)(((BT_NITEMS - 1) & 127) + 1), 1e-6f, "shop item id 293 lo");
    check_near(o[479], (float)((BT_NITEMS - 1) >> 7), 1e-6f, "shop item id 293 hi");
    check_near(o[170], (float)((257 & 127) + 1), 1e-6f, "crate weapon id 257 lo");
    check_near(o[483], (float)(257 >> 7), 1e-6f, "crate weapon id 257 hi");

    printf("[12] v7 completeness block H1..H13 + P1 + DLC2 Meca (indices 489..736)\n");
    check(BT_OBS_SIZE == 875 && BT_OBS_T_V7 == 248 && BT_OBS_T_V8 == 138,
          "v8 total width is 875 (BT_OBS_T_V7 == 248, BT_OBS_T_V8 == 138)");
    check_near(BT_PUDDLE_RADIUS[0] * BT_PUDDLE_SMALL[0], 40.0f, 1e-6f, "acid small radius matches literal");
    check_near(BT_PUDDLE_RADIUS[0] * BT_PUDDLE_NORMAL[0], 80.0f, 1e-6f, "acid normal radius matches literal");
    check_near(BT_PUDDLE_RADIUS[1] * BT_PUDDLE_SMALL[1], 45.0f, 1e-6f, "petrol small radius matches literal");
    check_near(BT_PUDDLE_RADIUS[1] * BT_PUDDLE_NORMAL[1], 90.0f, 1e-6f, "petrol normal radius matches literal");
    bt_core_init(&S, 9001u, 0, 1, (unsigned short)BT_CHARACTER_DEMON, (unsigned short)BT_WEAPON_NONE);
    S.phase = 0;
    S.px = 500.0f; S.py = 400.0f;
    /* H1: primary stats + H2: caps */
    S.stat_raw[3] = 25.0f; S.stat_gain[3] = 1.0f;   /* speed */
    S.stat_raw[4] = 45.0f; S.stat_gain[4] = 1.0f;   /* dodge */
    S.stat_raw[5] = 80.0f; S.stat_gain[5] = 1.0f;   /* percent_damage */
    S.stat_raw[6] = 12.0f; S.stat_gain[6] = 1.0f;   /* melee */
    S.stat_raw[7] = 14.0f; S.stat_gain[7] = 1.0f;   /* ranged */
    S.stat_raw[8] = 6.0f;  S.stat_gain[8] = 1.0f;   /* elemental */
    S.stat_raw[9] = 35.0f; S.stat_gain[9] = 1.0f;   /* crit */
    S.stat_raw[13] = 22.0f; S.stat_gain[13] = 1.0f; /* curse */
    S.stat_raw[15] = 50.0f; S.stat_gain[15] = 1.0f; /* attack_speed */
    S.stat_raw[16] = 18.0f; S.stat_gain[16] = 1.0f; /* engineering */
    S.stat_raw[17] = 15.0f; S.stat_gain[17] = 1.0f; /* lifesteal */
    S.stat_raw[18] = 120.0f; S.stat_gain[18] = 1.0f;/* range */
    S.stat_raw[19] = -30.0f; S.stat_gain[19] = 1.0f;/* evolution */
    S.stat_cap[4] = 90.0f;
    S.stat_cap[0] = 64.0f;
    S.stat_cap[3] = 30.0f;
    /* H3: hit protection */
    S.hit_prot = 3;
    S.scalar_effect[BT_ISTR_HIT_PROTECTION] = 5.0f;
    /* H4: level-up tier and unclamped value (find a tier-4 range row with value 60) */
    int range4_row = -1;
    for (int r = 0; r < BT_NUPGRADES; r++) {
        if (BT_UPGRADES[r].stat == 18 && BT_UPGRADES[r].tier == 4) { range4_row = r; break; }
    }
    check(range4_row >= 0, "BT_UPGRADES contains tier-4 range row");
    S.lvl_offers[0] = (unsigned short)(range4_row + 1);
    S.lvl_offers[1] = (unsigned short)BT_UPGRADE_SLOT_OFFER;
    /* H5 + H6 + H12: enemies (0: cursed burning slowed mutant normal; 1: elite; 2: boss farther away) */
    S.e_used = 3;
    bt_enemy_set_alive(&S, 0, 1); S.ekind[0] = 34; S.eelite[0] = 0; S.ecurse[0] = 1; S.eburn[0] = 50.0f;
    S.eevo[0] = 2; S.edecay[0] = -20.0; S.e_cmdvx[0] = 150.0f; S.e_cmdvy[0] = -250.0f;
    S.ex[0] = 520.0f; S.ey[0] = 400.0f; S.ehp[0] = 40.0f; S.emax[0] = 100.0f; S.edmg[0] = 10.0f;
    bt_enemy_set_alive(&S, 1, 1); S.ekind[1] = 101; S.eelite[1] = 1; S.eevo[1] = 1;
    S.ex[1] = 600.0f; S.ey[1] = 400.0f; S.ehp[1] = 300.0f; S.emax[1] = 600.0f; S.edmg[1] = 20.0f;
    bt_enemy_set_alive(&S, 2, 1); S.ekind[2] = 127; S.eelite[2] = 2;
    S.ex[2] = 900.0f; S.ey[2] = 500.0f; S.ehp[2] = 1200.0f; S.emax[2] = 2000.0f; S.edmg[2] = 30.0f;
    /* H7: enemy projectile velocity */
    S.pr_used = 1; S.pralive[0] = 1; S.prfriendly[0] = 0; S.prsrc[0] = 0;
    S.prx[0] = 550.0f; S.pry[0] = 410.0f; S.prdmg[0] = 15.0f;
    S.prvx[0] = -250.0f; S.prvy[0] = 125.0f;
    /* H8: floor materials */
    S.mat_used = 2;
    S.matalive[0] = 1; S.matx[0] = 540.0f; S.maty[0] = 420.0f; S.matval[0] = 5;
    S.matalive[1] = 1; S.matx[1] = 700.0f; S.maty[1] = 600.0f; S.matval[1] = 15;
    /* H9: consumables (fruit nearer than legendary crate) */
    S.con_used = 2;
    S.conalive[0] = 1; S.conkind[0] = 0; S.conx[0] = 510.0f; S.cony[0] = 400.0f;
    S.conalive[1] = 1; S.conkind[1] = 2; S.conx[1] = 800.0f; S.cony[1] = 700.0f;
    /* H10: wave flags & next-wave forecast */
    S.wave = 19; S.is_horde_wave = 1; S.wave_fog = 1; S.pending_extra_elite = 1;
    /* H11: births (include neutral/charmed/structure/inactive distractors) */
    S.n_births = 6;
    S.births[0].active = 1; S.births[0].bclass = 0; S.births[0].neutral = 1; S.births[0].charmed_by = -1;
    S.births[0].x = 501.0f; S.births[0].y = 400.0f; S.births[0].timer = 30.0f;
    S.births[1].active = 1; S.births[1].bclass = 0; S.births[1].neutral = 0; S.births[1].charmed_by = 0;
    S.births[1].x = 502.0f; S.births[1].y = 400.0f; S.births[1].timer = 30.0f;
    S.births[2].active = 1; S.births[2].bclass = 1; S.births[2].neutral = 0; S.births[2].charmed_by = -1;
    S.births[2].x = 503.0f; S.births[2].y = 400.0f; S.births[2].timer = 30.0f;
    S.births[3].active = 0; S.births[3].bclass = 0; S.births[3].neutral = 0; S.births[3].charmed_by = -1;
    S.births[3].x = 504.0f; S.births[3].y = 400.0f; S.births[3].timer = 30.0f;
    S.births[4].active = 1; S.births[4].bclass = 0; S.births[4].neutral = 0; S.births[4].charmed_by = -1;
    S.births[4].x = 700.0f; S.births[4].y = 400.0f; S.births[4].timer = 45.0f;
    S.births[5].active = 1; S.births[5].bclass = 0; S.births[5].neutral = 0; S.births[5].charmed_by = -1;
    S.births[5].x = 560.0f; S.births[5].y = 430.0f; S.births[5].timer = -2.0f;
    /* H13: holes & puddles (despawning petrol at d=5 must be ignored) */
    S.hole_n = 1; S.hole_x[0] = 620.0f; S.hole_y[0] = 400.0f;
    S.pud_state[0][0] = 1; S.pud_small[0][0] = 1; S.pud_x[0][0] = 530.0f; S.pud_y[0][0] = 400.0f;
    S.pud_state[1][0] = 2; S.pud_small[1][0] = 0; S.pud_x[1][0] = 505.0f; S.pud_y[1][0] = 400.0f;
    S.pud_state[1][1] = 1; S.pud_small[1][1] = 0; S.pud_x[1][1] = 580.0f; S.pud_y[1][1] = 440.0f;
    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    bt_core_observe(&S, o);
    check_near(o[489], 0.25f, 1e-6f, "v7 H1 speed/100");
    check_near(o[490], 0.45f, 1e-6f, "v7 H1 dodge/100");
    check_near(o[491], 0.80f, 1e-6f, "v7 H1 dmg_pct/100");
    check_near(o[492], 0.60f, 1e-6f, "v7 H1 melee/20");
    check_near(o[500], 0.60f, 1e-6f, "v7 H1 range/200");
    check_near(o[501], -0.30f, 1e-6f, "v7 H1 evolution/100");
    check_near(o[502], 0.90f, 1e-6f, "v7 H2 dodge_cap/100");
    check_near(o[503], 1.00f, 1e-6f, "v7 H2 hp_cap/64");
    check_near(o[504], 1.00f, 1e-6f, "v7 H2 speed_cap_active");
    check_near(o[505], 0.30f, 1e-6f, "v7 H2 speed_cap/100");
    check_near(o[506], 0.30f, 1e-6f, "v7 H3 live hit_prot/10 in combat");
    check_near(o[507], 1.00f, 1e-6f, "v7 H4 lvl0 tier 4/4");
    check_near(o[508], BT_UPGRADES[range4_row].value / 60.0f, 1e-6f, "v7 H4 lvl0 unclamped value/60");
    check_near(o[509], 0.00f, 1e-6f, "v7 H4 slot offer tier 0");
    check_near(o[510], 1.0f / 60.0f, 1e-6f, "v7 H4 slot offer value 1/60");
    /* enemy slot 0 = e0, slot 1 = e1 (elite), slot 2 = e2 (boss) */
    check(o[515] == 0.0f && o[516] == 1.0f && o[517] == 1.0f && o[518] == -1.0f && o[519] == 1.0f,
          "v7 H5 enemy0 flags (normal, cursed, burning, mutant, slowed)");
    check_near(o[520], 0.30f, 1e-6f, "v7 H5 enemy0 vx/500");
    check_near(o[521], -0.50f, 1e-6f, "v7 H5 enemy0 vy/500");
    check(o[529] == 1.0f, "v7 H5 enemy2 is_boss == 1.0 (while obs[39+10] is_elite == 0.0)");
    /* H6: boss0 is e2 (boss beats nearer elite e1), boss1 is e1 */
    check(o[557] == 1.0f && o[558] == 1.0f, "v7 H6 boss0 present + is_boss");
    check_near(o[559], (900.0f - 500.0f) / BT_ARENA_W, 1e-6f, "v7 H6 boss0 dx");
    check_near(o[561], 0.60f, 1e-6f, "v7 H6 boss0 hp_frac");
    check(o[562] == 1.0f && o[563] == 0.0f, "v7 H6 boss1 present + is_elite");
    check_near(o[566], 0.50f, 1e-6f, "v7 H6 boss1 hp_frac");
    /* H7: proj0 velocity */
    check_near(o[567], -0.50f, 1e-6f, "v7 H7 proj0 vx/500");
    check_near(o[568], 0.25f, 1e-6f, "v7 H7 proj0 vy/500");
    /* H8: floor materials */
    check_near(o[573], 40.0f / BT_ARENA_W, 1e-6f, "v7 H8 nearest mat dx");
    check_near(o[574], 20.0f / BT_ARENA_H, 1e-6f, "v7 H8 nearest mat dy");
    check_near(o[575], 2.0f / 50.0f, 1e-6f, "v7 H8 floor mat count/50");
    check_near(o[576], 20.0f / 100.0f, 1e-6f, "v7 H8 floor mat total value/100");
    /* H9: consumable kind + nearest crate */
    check_near(o[577], 1.0f, 1e-6f, "v7 H9 nearest consumable is fruit (1.0)");
    check(o[578] == 1.0f && o[581] == 1.0f, "v7 H9 floor crate present + legendary");
    check_near(o[579], 300.0f / BT_ARENA_W, 1e-6f, "v7 H9 floor crate dx");
    check_near(o[580], 300.0f / BT_ARENA_H, 1e-6f, "v7 H9 floor crate dy");
    /* H10: wave flags & forecast */
    check(o[582] == 1.0f && o[583] == 1.0f && o[584] == 1.0f && o[586] == 1.0f,
          "v7 H10 horde, fog, next_elite (extra), next_boss (wave 20)");
    /* H11: births (slot 0 = birth[5] at dx=60 dy=30 rem=0; slot 1 = birth[4] at dx=200 rem=0.75; slots 2..3 empty) */
    check(o[587] == 1.0f, "v7 H11 birth0 present (nearest non-neutral/uncharmed enemy birth)");
    check_near(o[588], 60.0f / BT_ARENA_W, 1e-6f, "v7 H11 birth0 dx");
    check_near(o[589], 30.0f / BT_ARENA_H, 1e-6f, "v7 H11 birth0 dy");
    check_near(o[590], 0.0f, 1e-6f, "v7 H11 birth0 negative timer clamped to 0");
    check(o[591] == 1.0f, "v7 H11 birth1 present");
    check_near(o[592], 200.0f / BT_ARENA_W, 1e-6f, "v7 H11 birth1 dx");
    check_near(o[594], 45.0f / 60.0f, 1e-6f, "v7 H11 birth1 rem_s");
    check(!any_nonzero(o, 595, 603), "v7 H11 absent birth slots 2..3 are zero");
    /* H12: nearest 6 enemy kind IDs + 1 (slots 0..2 match e0/e1/e2, slots 3..5 zero) */
    check(o[603] == 35.0f && o[604] == 102.0f && o[605] == 128.0f,
          "v7 H12 enemy kind_id_plus1 matches nearest enemy order");
    check(!any_nonzero(o, 606, 609), "v7 H12 absent enemy kind slots 3..5 are zero");
    /* H13: hazards (slot 0 = acid small d=30; slot 1 = petrol normal d=89.4; slot 2 = hole d=120; slot 3 = empty) */
    check(o[609] == 2.0f, "v7 H13 hazard0 is nearest active acid puddle (type 2)");
    check_near(o[610], 30.0f / BT_ARENA_W, 1e-6f, "v7 H13 hazard0 dx");
    check_near(o[612], 40.0f / 200.0f, 1e-6f, "v7 H13 hazard0 small acid radius/200");
    check(o[613] == 3.0f, "v7 H13 hazard1 is active petrol puddle (type 3, despawning skipped)");
    check_near(o[614], 80.0f / BT_ARENA_W, 1e-6f, "v7 H13 hazard1 dx");
    check_near(o[615], 40.0f / BT_ARENA_H, 1e-6f, "v7 H13 hazard1 dy");
    check_near(o[616], 90.0f / 200.0f, 1e-6f, "v7 H13 hazard1 normal petrol radius/200");
    check(o[617] == 1.0f, "v7 H13 hazard2 is hole (type 1)");
    check_near(o[618], 120.0f / BT_ARENA_W, 1e-6f, "v7 H13 hazard2 dx");
    check_near(o[620], 70.0f / 200.0f, 1e-6f, "v7 H13 hazard2 hole radius/200");
    check(!any_nonzero(o, 621, 625), "v7 H13 absent hazard slot 3 is zero");
    S.phase = 1;
    bt_core_observe(&S, o);
    check_near(o[506], 0.50f, 1e-6f, "v7 H3 shop phase reads hit_protection effect/10");
    check(o[582] == 0.0f && o[583] == 0.0f, "v7 H10 shop phase zeroes current-wave horde/fog");

    /* P1 block (625..653): W12, E10, T01, U05, U06, S10 */
    bt_core_init(&S, 9002u, 0, 1, (unsigned short)BT_CHARACTER_KNIGHT, (unsigned short)BT_WEAPON_NONE);
    S.phase = 0; S.px = 500.0f; S.py = 400.0f;
    /* Find an upgradable weapon (upgrades_into != NONE) and a top-tier weapon (upgrades_into == NONE). */
    int up_wpn = -1, top_wpn = -1;
    for (int i = 0; i < BT_NWEAPONS; i++) {
        if (up_wpn < 0 && BT_WEAPONS[i].upgrades_into != BT_WEAPON_NONE) up_wpn = i;
        if (top_wpn < 0 && BT_WEAPONS[i].upgrades_into == BT_WEAPON_NONE) top_wpn = i;
    }
    check(up_wpn >= 0 && top_wpn >= 0, "found upgradable and top-tier weapons");
    S.wpn_count = 4;
    S.wpn_id[0] = (unsigned short)up_wpn; S.wpn_tier[0] = BT_WEAPONS[up_wpn].tier;
    S.wpn_id[1] = (unsigned short)up_wpn; S.wpn_tier[1] = BT_WEAPONS[up_wpn].tier;
    S.wpn_id[2] = (unsigned short)top_wpn; S.wpn_tier[2] = BT_WEAPONS[top_wpn].tier;
    S.wpn_id[3] = (unsigned short)top_wpn; S.wpn_tier[3] = BT_WEAPONS[top_wpn].tier;
    /* E10 + T01: 3 live enemies in sectors 0, 5, 7 + 2 live trees (nearest at dx=-60, dy=40) + 1 dying tree */
    S.e_used = 6;
    bt_enemy_set_alive(&S, 0, 1); S.eneutral[0] = 0; S.ex[0] = 550.0f; S.ey[0] = 410.0f; S.ehp[0] = 10.0f; S.emax[0] = 10.0f; /* sec 0 */
    bt_enemy_set_alive(&S, 1, 1); S.eneutral[1] = 0; S.ex[1] = 510.0f; S.ey[1] = 320.0f; S.ehp[1] = 10.0f; S.emax[1] = 10.0f; /* sec 5 */
    bt_enemy_set_alive(&S, 2, 1); S.eneutral[2] = 0; S.ex[2] = 480.0f; S.ey[2] = 300.0f; S.ehp[2] = 10.0f; S.emax[2] = 10.0f; /* sec 7 */
    bt_enemy_set_alive(&S, 3, 1); S.eneutral[3] = 1; S.ex[3] = 440.0f; S.ey[3] = 440.0f; S.ehp[3] = 10.0f; S.emax[3] = 10.0f;
    bt_enemy_set_alive(&S, 4, 1); S.eneutral[4] = 1; S.ex[4] = 800.0f; S.ey[4] = 400.0f; S.ehp[4] = 10.0f; S.emax[4] = 10.0f;
    bt_enemy_set_dying(&S, 5, 10); S.eneutral[5] = 1; S.ex[5] = 505.0f; S.ey[5] = 400.0f; S.ehp[5] = 0.0f; S.emax[5] = 10.0f;
    /* U05 + U06 */
    S.pending_upgrades = 3;
    S.pending_items = 2;
    S.crate_kind = BT_SHOP_ITEM;
    S.crate_id = 0;
    S.scalar_effect[BT_ISTR_ITEM_BOX_RECYCLING_GAINS] = 50.0f;
    int want_rec = bt_obs_v7_crate_recycle_value(&S);
    /* S10 secondary stats */
    S.scalar_effect[BT_ISTR_PICKUP_RANGE] = 60.0f;
    S.scalar_effect[BT_ISTR_EXPLOSION_DAMAGE] = 40.0f; S.gain_explosion_damage = 1.5f;
    S.scalar_effect[BT_ISTR_EXPLOSION_SIZE] = 30.0f;
    S.scalar_effect[BT_ISTR_BOUNCE] = 2.0f;
    S.scalar_effect[BT_ISTR_PIERCING] = 3.0f;
    S.scalar_effect[BT_ISTR_PIERCING_DAMAGE] = 20.0f; S.gain_piercing_damage = 2.0f;
    S.scalar_effect[BT_ISTR_DAMAGE_AGAINST_BOSSES] = 25.0f; S.gain_damage_against_bosses = 1.0f;
    S.scalar_effect[BT_ISTR_CONSUMABLE_HEAL] = 8.0f;
    S.scalar_effect[BT_ISTR_KNOCKBACK] = 12.0f;
    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    bt_core_observe(&S, o);
    check(o[625] == 1.0f && o[626] == 1.0f && o[627] == 0.0f && o[628] == 0.0f && o[629] == 0.0f && o[630] == 0.0f,
          "v7 P1 W12 can_combine true for upgradable duplicate, false for top-tier duplicate and empty");
    check_near(o[631], 1.0f / 20.0f, 1e-6f, "v7 P1 E10 sector 0 density");
    check_near(o[636], 1.0f / 20.0f, 1e-6f, "v7 P1 E10 sector 5 density");
    check_near(o[638], 1.0f / 20.0f, 1e-6f, "v7 P1 E10 sector 7 density");
    check(o[632] == 0.0f && o[633] == 0.0f && o[634] == 0.0f && o[635] == 0.0f && o[637] == 0.0f,
          "v7 P1 E10 empty sectors are 0 (trees excluded)");
    check_near(o[639], -60.0f / BT_ARENA_W, 1e-6f, "v7 P1 T01 nearest live tree dx (dying tree ignored)");
    check_near(o[640], 40.0f / BT_ARENA_H, 1e-6f, "v7 P1 T01 nearest live tree dy");
    check_near(o[641], 2.0f / 20.0f, 1e-6f, "v7 P1 T01 live tree count/20");
    check_near(o[642], 3.0f / 5.0f, 1e-6f, "v7 P1 U05 pending_upgrades/5");
    check_near(o[643], 2.0f / 5.0f, 1e-6f, "v7 P1 U05 pending_items/5");
    check_near(o[644], (float)want_rec / 100.0f, 1e-6f, "v7 P1 U06 crate recycling value/100");
    check_near(o[645], 60.0f / 200.0f, 1e-6f, "v7 P1 S10 pickup_range/200");
    check_near(o[646], 60.0f / 100.0f, 1e-6f, "v7 P1 S10 explosion_damage*gain/100");
    check_near(o[647], 30.0f / 100.0f, 1e-6f, "v7 P1 S10 explosion_size/100");
    check_near(o[648], 2.0f / 5.0f, 1e-6f, "v7 P1 S10 bounce/5");
    check_near(o[649], 3.0f / 5.0f, 1e-6f, "v7 P1 S10 piercing/5");
    check_near(o[650], 40.0f / 100.0f, 1e-6f, "v7 P1 S10 piercing_damage*gain/100");
    check_near(o[651], 25.0f / 100.0f, 1e-6f, "v7 P1 S10 damage_against_bosses/100");
    check_near(o[652], 8.0f / 20.0f, 1e-6f, "v7 P1 S10 consumable_heal/20");
    check_near(o[653], 12.0f / 20.0f, 1e-6f, "v7 P1 S10 knockback/20");

    /* DLC2 Meca block (654..736): P12, SH11, W13, U07 */
    bt_core_init(&S, 9003u, 0, 1, (unsigned short)BT_CHARACTER_KNIGHT, (unsigned short)BT_WEAPON_NONE);
    S.evo_active = 1;
    S.phase = 1;
    S.materials = 500.0f;
    S.meca_parts = 4;
    S.pending_mutations = 2;
    S.shop_available = 0x0Fu;
    S.shop_kind[1] = BT_SHOP_WEAPON; S.shop_id[1] = (unsigned short)up_wpn;
    S.shop_meca[1] = 1; S.shop_price_wave[1] = 5;
    S.shop_mopt_stat[1][0] = 0; S.shop_mopt_val[1][0] = 3;
    S.shop_mopt_stat[1][1] = 5; S.shop_mopt_val[1][1] = 8;
    float want_dprice = bt_meca_dismantle_units(&S, 1);
    S.wpn_count = 2;
    S.wpn_id[0] = (unsigned short)up_wpn; S.wpn_tier[0] = BT_WEAPONS[up_wpn].tier;
    S.wpn_meca[0] = 1; S.wpn_meca_rank[0] = 2; S.wpn_meca_power[0] = 5;
    S.wpn_mopt_ok[0] = 1;
    S.wpn_mopt_stat[0][0] = 2; S.wpn_mopt_val[0][0] = 4;
    S.wpn_mopt_stat[0][1] = 15; S.wpn_mopt_val[0][1] = 10;
    S.wpn_id[1] = (unsigned short)up_wpn; S.wpn_tier[1] = BT_WEAPONS[up_wpn].tier;
    S.wpn_cursed[1] = 1; S.wpn_mopt_ok[1] = 0;
    for (int i = 0; i < BT_OBS_SIZE; i++) o[i] = SENT;
    bt_core_observe(&S, o);
    check_near(o[654], 4.0f / 10.0f, 1e-6f, "v7 P12 meca_parts/10");
    check_near(o[655], 2.0f / 5.0f, 1e-6f, "v7 P12 pending_mutations/5");
    check(!any_nonzero(o, 656, 663), "v7 SH11 non-meca shop0 all zero");
    check(o[663] == 1.0f && o[665] == 1.0f, "v7 SH11 shop1 is_meca and can_dismantle");
    check_near(o[664], want_dprice / 100.0f, 1e-6f, "v7 SH11 shop1 dismantle_price/100");
    check_near(o[666], 1.0f / 20.0f, 1e-6f, "v7 SH11 shop1 mopt0_stat (0+1)/20");
    check_near(o[667], 3.0f / 20.0f, 1e-6f, "v7 SH11 shop1 mopt0_val/20");
    check_near(o[668], 6.0f / 20.0f, 1e-6f, "v7 SH11 shop1 mopt1_stat (5+1)/20");
    check_near(o[669], 8.0f / 20.0f, 1e-6f, "v7 SH11 shop1 mopt1_val/20");
    check(o[684] == 1.0f && o[687] == 1.0f, "v7 W13 weapon0 is_meca and can_mechanize");
    check_near(o[685], 2.0f / 8.0f, 1e-6f, "v7 W13 weapon0 meca_rank/8");
    check_near(o[686], 5.0f / 20.0f, 1e-6f, "v7 W13 weapon0 meca_power/20");
    check_near(o[688], 3.0f / 20.0f, 1e-6f, "v7 W13 weapon0 mopt0_stat/20");
    check_near(o[689], 4.0f / 20.0f, 1e-6f, "v7 W13 weapon0 mopt0_val/20");
    check_near(o[690], 16.0f / 20.0f, 1e-6f, "v7 W13 weapon0 mopt1_stat/20");
    check_near(o[691], 10.0f / 20.0f, 1e-6f, "v7 W13 weapon0 mopt1_val/20");
    check(o[695] == 0.0f, "v7 W13 cursed weapon1 cannot mechanize");
    check(!any_nonzero(o, 732, 737), "v7 U07 crate_meca all zero outside phase 2");
    S.phase = 2; S.crate_kind = BT_SHOP_WEAPON; S.crate_id = (unsigned short)up_wpn; S.crate_meca = 0;
    bt_core_observe(&S, o);
    check(!any_nonzero(o, 732, 737), "v7 U07 plain weapon crate has all U07 fields zero");
    S.crate_meca = 1;
    S.crate_mopt_stat[0] = 1; S.crate_mopt_val[0] = 4;
    S.crate_mopt_stat[1] = 15; S.crate_mopt_val[1] = 7;
    bt_core_observe(&S, o);
    check(o[732] == 1.0f, "v7 U07 crate.can_take_opt1 == 1 for available meca weapon crate in phase 2");
    check_near(o[733], 2.0f / 20.0f, 1e-6f, "v7 U07 crate mopt0_stat (1+1)/20");
    check_near(o[734], 4.0f / 20.0f, 1e-6f, "v7 U07 crate mopt0_val 4/20");
    check_near(o[735], 16.0f / 20.0f, 1e-6f, "v7 U07 crate mopt1_stat (15+1)/20");
    check_near(o[736], 7.0f / 20.0f, 1e-6f, "v7 U07 crate mopt1_val 7/20");
    check(!any_nonzero(o, 656, 684), "v7 SH11 shop meca fields zero outside shop phase");

    /* player.gd:481-492, debug_service.gd:8 */
    bt_core_init(&S, 9004u, 0, 1, BT_CHARACTER_DROID, BT_WEAPON_NONE);
    bt_core_observe(&S, o);
    check_near(o[0], 1.0f, 0.0f, "Droid starts with 30 materials");
    S.materials = 1.0f;
    bt_core_observe(&S, o);
    check_near(o[0], 1.0f / 30.0f, 0.0f, "Droid has one material left");
    S.phase = 1;
    S.materials = 60;
    bt_core_observe(&S, o);
    check_near(o[0], 2.0f, 0.0f, "Droid shop resources have no health cap");

    /* enemy.gd:157-162, unit.gd:259-274 */
    bt_core_init(&S, 9005u, 0, 1, BT_CHARACTER_ROMANTIC, BT_WEAPON_NONE);
    S.e_used = 7;
    for (int i = 0; i < 7; i++) {
        bt_enemy_set_alive(&S, i, 1);
        S.ex[i] = S.px + (float)(i + 1);
        S.ey[i] = S.py;
        S.ehp[i] = S.emax[i] = 10.0f;
        S.eneutral[i] = 0;
        S.e_charmed[i] = i == 0;
    }
    S.e_cmdvx[1] = 220;
    S.e_cmdvy[1] = -100;
    S.e_cmd_kbx[1] = 20;
    S.e_cmd_factor[1] = 1;
    bt_slow_enemy_time(&S, 75, 1);
    bt_core_observe(&S, o);
    check_near(o[35], 2.0f / BT_ARENA_W, 0, "nearest ally excluded");
    check_near(o[60], 7.0f / BT_ARENA_W, 0, "sixth hostile retained");
    check_near(o[67], 0.06f, 1e-6f, "six hostiles");
    check_near(o[631 + bt_obs_v7_sector(1, 0)], 0.3f, 0, "ally excluded from density");
    check_near(o[520], 70.0f / 500, 0, "slow movement without slowing knockback");
    check_near(o[521], -25.0f / 500, 0, "slow vertical speed");
    S.e_cmd_factor[1] = 0.25f;
    S.e_cmdvx[1] = 70;
    bt_core_observe(&S, o);
    check_near(o[520], 70.0f / 500, 0, "do not apply slow twice");

    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
