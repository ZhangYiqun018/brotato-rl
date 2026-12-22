/* tests/test_brotato_steal.cpp
 *
 * Integration tests for Gangster shop stealing (item_steals,
 * item_steals_spawns_random_elite) and BT_ACT_STEAL0..+3 (actions 52..55).
 *
 * Independent ground truth (recovered Godot v1.2.0.7):
 *   dlcs/dlc_1/characters/gangster/effects/gangster_effect_0.tres:9   item_steals = 1
 *   dlcs/dlc_1/characters/gangster/effects/gangster_effect_0b.tres:9  item_steals_spawns_random_elite = 0
 *   dlcs/dlc_1/characters/gangster/effects/gangster_effect_5.tres:9   disable_item_locking = 1
 *   ui/menus/shop/base_shop.gd:57-58,697-730                          on_shop_item_stolen
 *   ui/menus/shop/shop_items_container.gd:101-118                     on_shop_item_steal_button_pressed
 *   singletons/item_service.gd:1354-1359                              get_chance_getting_caught
 *   zones/wave_manager.gd:114-128                                     extra_enemies_next_wave -> init_elite_group
 */

#include "../ocean/brotato/brotato_gpu_observe.cuh"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int g_checks = 0;
static int g_failures = 0;

static void check(int cond, const char* msg) {
    g_checks++;
    if (!cond) {
        g_failures++;
        printf("  FAIL: %s\n", msg);
    }
}

static void check_near(float got, float want, float tol, const char* msg) {
    g_checks++;
    if (!(got - want <= tol && want - got <= tol)) {
        g_failures++;
        printf("  FAIL: %s (got %.7g want %.7g)\n", msg, (double)got, (double)want);
    }
}

static BtState S;
static float O_cpu[BT_OBS_SIZE];
static float O_gpu[BT_OBS_SIZE];
static unsigned char M_cpu[BT_ACTIONS];
static unsigned char M_gpu[BT_ACTIONS];

/* Expected caught chance directly from item_service.gd:1354-1359 literals. */
static float expected_caught_chance(int wave, float value, int tier, float base_chance) {
    float wave_factor = (float)wave * 10.0f / 100.0f;
    float value_factor = value / 300.0f;
    float tier_factor = ((float)tier + 1.0f) * 25.0f / 100.0f;
    float c = base_chance + wave_factor * value_factor * tier_factor;
    if (c > 0.95f) c = 0.95f;
    if (c < 0.0f) c = 0.0f;
    return c;
}

static int find_item_of_tier(int tier) {
    for (int i = 0; i < BT_NITEMS; i++) {
        if ((int)BT_ITEMS[i].tier == tier && BT_ITEMS[i].max_nb < 0) return i;
    }
    return -1;
}

static int find_weapon_of_tier(int tier) {
    for (int i = 0; i < BT_NWEAPONS; i++) {
        if ((int)BT_WEAPONS[i].tier == tier && BT_WEAPONS[i].upgrades_into != BT_WEAPON_NONE)
            return i;
    }
    return -1;
}

static int count_live_or_queued_elites(const BtState* s) {
    int n = (int)s->n_pend_boss;
    for (int i = 0; i < BT_MAX; i++) {
        if (s->ealive[i] && s->eelite[i] == 1) n++;
    }
    for (int i = 0; i < s->n_births; i++) {
        if (s->births[i].active && s->births[i].is_boss) n++;
    }
    return n;
}

int main(void) {
    printf("[1] Gangster steal item: free acquisition, inventory, steal counter, mask, obs\n");
    {
        bt_core_init(&S, 1001u, 0, 4, (unsigned short)BT_CHARACTER_GANGSTER, (unsigned short)BT_WEAPON_NONE);
        check_near(S.scalar_effect[BT_ISTR_ITEM_STEALS], 1.0f, 1e-6f,
                   "Gangster starts with item_steals = 1 (gangster_effect_0.tres:9)");
        check_near(S.scalar_effect[BT_ISTR_ITEM_STEALS_SPAWNS_RANDOM_ELITE], 0.0f, 1e-6f,
                   "Gangster starts with item_steals_spawns_random_elite = 0 (gangster_effect_0b.tres:9)");
        check_near(S.scalar_effect[BT_ISTR_DISABLE_ITEM_LOCKING], 1.0f, 1e-6f,
                   "Gangster starts with disable_item_locking = 1 (gangster_effect_5.tres:9)");

        S.wave = 5;
        bt_progress_open_shop(&S);
        check(S.phase == 1, "shop opened");
        check(S.shop_item_steals == 1, "shop_item_steals initialized to 1 on shop entry (base_shop.gd:57)");

        int item0 = find_item_of_tier(1);
        int item1 = find_item_of_tier(2);
        check(item0 >= 0 && item1 >= 0, "found tier-1 and tier-2 items");
        for (int i = 0; i < 4; i++) {
            bt_wshop_clear_offer(&S, i);
            S.shop_cursed[i] = 0;
        }
        S.shop_kind[0] = BT_SHOP_ITEM; S.shop_id[0] = (unsigned short)item0; S.shop_price_wave[0] = 5;
        S.shop_kind[1] = BT_SHOP_ITEM; S.shop_id[1] = (unsigned short)item1; S.shop_price_wave[1] = 5;
        S.shop_available = 3;
        S.materials = 0.0f;
        S.shop_timer = 0;

        bt_action_mask(&S, M_cpu);
        check(!M_cpu[BT_ACT_BUY0 + 0], "unaffordable item cannot be bought at 0 materials");
        check(M_cpu[BT_ACT_STEAL0 + 0] == 1 && M_cpu[BT_ACT_STEAL0 + 1] == 1,
              "live slots 0..1 are stealable at 0 materials");
        check(M_cpu[BT_ACT_STEAL0 + 2] == 0 && M_cpu[BT_ACT_STEAL0 + 3] == 0,
              "empty slots 2..3 are not stealable");
        check(M_cpu[BT_ACT_LOCK0 + 0] == 0 && M_cpu[BT_ACT_LOCK0 + 1] == 0,
              "Gangster disable_item_locking masks lock actions (shop_item.gd:130-133)");

        /* Verify obs[484..488] and GPU observe/mask parity. */
        bt_core_observe(&S, O_cpu);
        BtgoScratch scr;
        memset(&scr, 0, sizeof(scr));
        btgo_observe_warp(&S, O_gpu, &scr, 0, 0, 1);
        btgo_action_mask_warp(&S, M_gpu, 0, 1);
        check(memcmp(O_cpu, O_gpu, sizeof(O_cpu)) == 0, "CPU and GPU observe match bit-for-bit on Gangster shop");
        check(memcmp(M_cpu, M_gpu, sizeof(M_cpu)) == 0, "CPU and GPU mask match bit-for-bit on Gangster shop");

        float price0 = bt_shop_slot_price(&S, 0);
        float want_p0 = expected_caught_chance(5, price0, (int)BT_ITEMS[item0].tier, 0.0f);
        check_near(O_cpu[484], 1.0f, 1e-6f, "obs[484] reports 1 remaining steal");
        check_near(O_cpu[485], want_p0, 1e-6f, "obs[485] reports exact caught chance for slot 0");
        check(O_cpu[486] > 0.0f && O_cpu[487] == 0.0f && O_cpu[488] == 0.0f,
              "obs[486..488] match slot liveness");

        /* Purchase delay blocks steal mask and execution (shop_items_container.gd:105). */
        S.shop_timer = 2;
        bt_action_mask(&S, M_cpu);
        check(M_cpu[BT_ACT_STEAL0 + 0] == 0, "buy delay masks steal action");
        int owned_before = (int)S.item_owned[item0];
        bt_progress_shop_action(&S, BT_ACT_STEAL0 + 0);
        check((int)S.item_owned[item0] == owned_before && S.shop_item_steals == 1,
              "steal during buy delay is a no-op");
        S.shop_timer = 0;

        /* Execute steal on slot 0. */
        unsigned char ban_tokens_before = S.ban_tokens;
        float rew = bt_progress_shop_action(&S, BT_ACT_STEAL0 + 0);
        check(rew > 0.0f, "successful steal returns positive shop reward");
        check((int)S.item_owned[item0] == owned_before + 1, "stolen item enters inventory");
        check_near(S.materials, 0.0f, 1e-6f, "stealing deducts 0 materials (base_shop.gd:728)");
        check(S.shop_item_steals == 0, "shop_item_steals decremented to 0 (base_shop.gd:699)");
        check(S.shop_kind[0] == BT_SHOP_NONE && !(S.shop_available & 1u),
              "stolen slot deactivated and cleared");
        check(S.ban_tokens == ban_tokens_before, "stealing does not spend ban tokens");
        check(S.shop_timer == S.shop_steps - 1, "steal arms buy delay timer (shop_items_container.gd:117-118)");

        /* After steals exhausted, mask is 0 even once buy delay expires. */
        S.shop_timer = 0;
        bt_action_mask(&S, M_cpu);
        int any_steal = M_cpu[BT_ACT_STEAL0 + 0] | M_cpu[BT_ACT_STEAL0 + 1] |
                        M_cpu[BT_ACT_STEAL0 + 2] | M_cpu[BT_ACT_STEAL0 + 3];
        check(any_steal == 0, "all steal actions masked once shop_item_steals == 0");
        bt_core_observe(&S, O_cpu);
        check(O_cpu[484] == 0.0f && O_cpu[485] == 0.0f && O_cpu[486] == 0.0f &&
              O_cpu[487] == 0.0f && O_cpu[488] == 0.0f,
              "obs[484..488] all zero once steals exhausted");

        int owned1_before = (int)S.item_owned[item1];
        bt_progress_shop_action(&S, BT_ACT_STEAL0 + 1);
        check((int)S.item_owned[item1] == owned1_before && S.shop_kind[1] == BT_SHOP_ITEM,
              "attempting steal with 0 remaining steals is a no-op");

        /* Ban interaction: banning slot 1 works and does not affect steals; new shop restores steals. */
        bt_progress_shop_action(&S, BT_ACT_BAN0 + 1);
        check(S.shop_kind[1] == BT_SHOP_NONE && S.ban_tokens == ban_tokens_before - 1,
              "banning slot works independently of steal");
        bt_progress_open_shop(&S);
        check(S.shop_item_steals == 1, "opening a new shop restores shop_item_steals to 1");
    }

    printf("[2] Gangster steal weapon: slot limit, auto-combine, emptied-shop bonus reroll\n");
    {
        bt_core_init(&S, 2002u, 0, 1, (unsigned short)BT_CHARACTER_GANGSTER, (unsigned short)BT_WEAPON_NONE);
        S.wave = 3;
        bt_progress_open_shop(&S);
        int w0 = find_weapon_of_tier(0);
        int w1 = -1;
        for (int i = 0; i < BT_NWEAPONS; i++) {
            if (i != w0 && (int)BT_WEAPONS[i].tier == 0 &&
                BT_WEAPONS[i].family != BT_WEAPONS[w0].family &&
                BT_WEAPONS[i].upgrades_into != BT_WEAPON_NONE) {
                w1 = i;
                break;
            }
        }
        check(w0 >= 0 && w1 >= 0, "found two distinct tier-0 upgradeable weapons");
        /* Fill all 6 slots with w0 so w1 cannot be bought/stolen, while w0 can auto-combine. */
        for (int k = 0; k < 6; k++) (void)bt_weapon_add(&S, (unsigned short)w0, 0, 0.0f);
        for (int i = 0; i < 4; i++) bt_wshop_clear_offer(&S, i);
        S.shop_kind[0] = BT_SHOP_WEAPON; S.shop_id[0] = (unsigned short)w1; S.shop_price_wave[0] = 3;
        S.shop_kind[1] = BT_SHOP_WEAPON; S.shop_id[1] = (unsigned short)w0; S.shop_price_wave[1] = 3;
        S.shop_available = 3;
        S.materials = 0.0f;
        S.shop_timer = 0;

        bt_action_mask(&S, M_cpu);
        check(M_cpu[BT_ACT_STEAL0 + 0] == 0,
              "ineligible weapon (full slots, no combine partner) cannot be stolen (shop_items_container.gd:108-110)");
        check(M_cpu[BT_ACT_STEAL0 + 1] == 1,
              "weapon with combine partner in full slots IS stealable");

        /* Steal w0 -> auto-combines one w0 into upgrades_into(w0) for free. */
        unsigned short upgraded = BT_WEAPONS[w0].upgrades_into;
        bt_progress_shop_action(&S, BT_ACT_STEAL0 + 1);
        int has_upgraded = 0;
        for (int k = 0; k < (int)S.wpn_count; k++)
            if (S.wpn_id[k] == upgraded) has_upgraded = 1;
        check(has_upgraded == 1 && S.materials == 0.0f && S.shop_item_steals == 0,
              "stealing weapon in full slots auto-combines for free");

        /* Emptied-shop bonus free reroll when stealing the sole remaining offer. */
        bt_progress_open_shop(&S);
        for (int i = 0; i < 4; i++) bt_wshop_clear_offer(&S, i);
        int item0 = find_item_of_tier(0);
        S.shop_kind[0] = BT_SHOP_ITEM; S.shop_id[0] = (unsigned short)item0; S.shop_price_wave[0] = 3;
        S.shop_available = 1;
        S.has_bonus_free_reroll = 0;
        bt_progress_shop_action(&S, BT_ACT_STEAL0 + 0);
        check(S.has_bonus_free_reroll == 1, "stealing last shop offer arms bonus free reroll (base_shop.gd:695)");
    }

    printf("[3] Caught chance formula, 0.95 clamp, fixed-seed frequency interval, next-wave elite spawn\n");
    {
        /* Exact formula & 0.95 clamp verification. */
        bt_core_init(&S, 3003u, 0, 1, (unsigned short)BT_CHARACTER_GANGSTER, (unsigned short)BT_WEAPON_NONE);
        S.wave = 10;
        bt_progress_open_shop(&S);
        int item_t2 = find_item_of_tier(2);
        int item_t3 = find_item_of_tier(3);
        check(item_t2 >= 0 && item_t3 >= 0, "found tier-2 and tier-3 items");
        S.shop_kind[0] = BT_SHOP_ITEM; S.shop_id[0] = (unsigned short)item_t2; S.shop_price_wave[0] = 10;
        S.shop_kind[1] = BT_SHOP_ITEM; S.shop_id[1] = (unsigned short)item_t3; S.shop_price_wave[1] = 20;
        float p_t2 = bt_shop_steal_caught_chance(&S, 0);
        float want_t2 = expected_caught_chance(10, bt_shop_slot_price(&S, 0), 2, 0.0f);
        check_near(p_t2, want_t2, 1e-6f, "tier-2 wave-10 caught chance matches item_service.gd:1354-1359");

        S.wave = 20;
        float p_clamp = bt_shop_steal_caught_chance(&S, 1);
        float want_clamp = expected_caught_chance(20, bt_shop_slot_price(&S, 1), 3, 0.0f);
        check_near(want_clamp, 0.95f, 1e-6f, "tier-3 wave-20 fixture reaches 0.95 cap");
        check_near(p_clamp, 0.95f, 1e-6f, "caught chance clamps at 0.95 (item_service.gd:1358)");

        /* Large-sample frequency test (fixed seed, 20,000 steals) for mid-range probability. */
        bt_core_init(&S, 424242u, 0, 1, (unsigned short)BT_CHARACTER_GANGSTER, (unsigned short)BT_WEAPON_NONE);
        S.wave = 8;
        bt_progress_open_shop(&S);
        S.shop_kind[0] = BT_SHOP_ITEM; S.shop_id[0] = (unsigned short)item_t2; S.shop_price_wave[0] = 8;
        float target_p = expected_caught_chance(8, bt_shop_slot_price(&S, 0), 2, 0.0f);
        check(target_p > 0.15f && target_p < 0.90f, "mid-range test probability lies strictly in (0.15, 0.90)");

        const int N = 20000;
        int caught = 0;
        for (int trial = 0; trial < N; trial++) {
            S.shop_kind[0] = BT_SHOP_ITEM;
            S.shop_id[0] = (unsigned short)item_t2;
            S.shop_cursed[0] = 0;
            S.shop_price_wave[0] = 8;
            S.shop_available = 1;
            S.shop_item_steals = 1;
            S.shop_timer = 0;
            S.pending_steal_elite_count = 0;
            bt_progress_shop_action(&S, BT_ACT_STEAL0 + 0);
            if (S.pending_steal_elite_count > 0) caught++;
        }
        float freq = (float)caught / (float)N;
        float tol = 0.015f;
        check(fabsf(freq - target_p) <= tol,
              "20000-trial caught frequency matches theoretical probability within 1.5%");
        printf("    mid-range sampling: caught=%d/%d freq=%.4f expected=%.4f\n",
               caught, N, (double)freq, (double)target_p);

        /* Clamped 0.95 frequency test (10,000 steals). */
        S.wave = 20;
        S.shop_kind[0] = BT_SHOP_ITEM; S.shop_id[0] = (unsigned short)item_t3; S.shop_price_wave[0] = 20;
        int caught_cap = 0;
        const int N_cap = 10000;
        for (int trial = 0; trial < N_cap; trial++) {
            S.shop_kind[0] = BT_SHOP_ITEM;
            S.shop_id[0] = (unsigned short)item_t3;
            S.shop_cursed[0] = 0;
            S.shop_price_wave[0] = 20;
            S.shop_available = 1;
            S.shop_item_steals = 1;
            S.shop_timer = 0;
            S.pending_steal_elite_count = 0;
            bt_progress_shop_action(&S, BT_ACT_STEAL0 + 0);
            if (S.pending_steal_elite_count > 0) caught_cap++;
        }
        float freq_cap = (float)caught_cap / (float)N_cap;
        check(fabsf(freq_cap - 0.95f) <= 0.015f,
              "10000-trial clamped caught frequency matches 0.95 within 1.5%");
        printf("    clamped sampling: caught=%d/%d freq=%.4f expected=0.9500\n",
               caught_cap, N_cap, (double)freq_cap);

        /* Verify queued stolen elite survives GO (action 8) and spawns into next wave. */
        bt_core_init(&S, 5005u, 0, 1, (unsigned short)BT_CHARACTER_GANGSTER, (unsigned short)BT_WEAPON_NONE);
        /* Clear scheduled wave-2 elites if any (wave 2 never schedules elites on Danger 5). */
        S.wave = 1;
        bt_progress_open_shop(&S);
        S.shop_kind[0] = BT_SHOP_ITEM; S.shop_id[0] = (unsigned short)item_t3; S.shop_price_wave[0] = 20;
        S.shop_available = 1;
        S.pending_steal_elite_count = 0;
        /* Steal on wave 20 to guarantee catching quickly (95% chance). */
        S.wave = 20;
        int tries = 0;
        while (S.pending_steal_elite_count == 0 && tries < 20) {
            S.shop_kind[0] = BT_SHOP_ITEM; S.shop_id[0] = (unsigned short)item_t3; S.shop_price_wave[0] = 20;
            S.shop_available = 1; S.shop_item_steals = 1; S.shop_timer = 0;
            bt_progress_shop_action(&S, BT_ACT_STEAL0 + 0);
            tries++;
        }
        check(S.pending_steal_elite_count == 1, "caught steal queued 1 neutral elite");
        /* Drop back to wave 1 so wave 2 has no scheduled elites/bosses. */
        S.wave = 1;
        bt_progress_shop_action(&S, BT_ACT_SKIP);
        check(S.shop_go_pending == 1 && S.pending_steal_elite_count == 1,
              "queued stolen elite survives GO button press (not overwritten by candy bag reset)");
        float obs_tmp[BT_OBS_SIZE], rew_tmp = 0.0f, term_tmp = 0.0f;
        bt_core_step(&S, BT_ACT_HOLD, obs_tmp, &rew_tmp, &term_tmp);
        check(S.phase == 0 && S.wave == 2, "entered wave 2");
        check(S.pending_steal_elite_count == 0, "pending_steal_elite_count consumed at wave start");
        check(count_live_or_queued_elites(&S) >= 1,
              "stolen elite spawned via bt_spawn_wave_extras into wave 2");
    }

    printf("[4] Bull steal mask is always false across shop states\n");
    {
        bt_core_init(&S, 6006u, 0, 1, (unsigned short)BT_CHARACTER_BULL, (unsigned short)BT_WEAPON_NONE);
        check_near(S.scalar_effect[BT_ISTR_ITEM_STEALS], 0.0f, 1e-6f,
                   "Bull has item_steals == 0");
        S.wave = 4;
        bt_progress_open_shop(&S);
        check(S.shop_item_steals == 0, "Bull shop_item_steals == 0");
        int item0 = find_item_of_tier(0);
        for (int i = 0; i < 4; i++) {
            S.shop_kind[i] = BT_SHOP_ITEM;
            S.shop_id[i] = (unsigned short)item0;
            S.shop_price_wave[i] = 4;
        }
        S.shop_available = 15;
        S.materials = 1000.0f;
        S.shop_timer = 0;
        bt_action_mask(&S, M_cpu);
        for (int i = 0; i < 4; i++) {
            check(M_cpu[BT_ACT_STEAL0 + i] == 0, "Bull steal mask slot is 0");
        }
        bt_core_observe(&S, O_cpu);
        check(O_cpu[484] == 0.0f && O_cpu[485] == 0.0f && O_cpu[486] == 0.0f &&
              O_cpu[487] == 0.0f && O_cpu[488] == 0.0f,
              "Bull obs[484..488] are all 0.0");
        int owned_before = (int)S.item_owned[item0];
        bt_progress_shop_action(&S, BT_ACT_STEAL0 + 0);
        check((int)S.item_owned[item0] == owned_before && S.materials == 1000.0f &&
              S.shop_kind[0] == BT_SHOP_ITEM,
              "Bull steal action is a no-op");
    }

    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
