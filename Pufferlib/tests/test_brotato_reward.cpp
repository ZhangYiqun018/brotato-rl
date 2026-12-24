/* tests/test_brotato_reward.cpp
 *
 * Deterministic regression tests for the potential-based reward shaping and the
 * episode-metric semantics (ocean/brotato/brotato_reward.h, the shaping hooks in
 * brotato_core.h bt_core_step, and bt_core_add_log).  Self-contained: includes
 * only the shared core header.  No Env, no raylib, no engine, no GPU.
 *
 * Build and run:
 *     g++ -std=c++17 -O2 -Wno-narrowing -ffp-contract=off -I. -Iocean/brotato \
 *         tests/test_brotato_reward.cpp -o /tmp/test_brotato_reward
 *     /tmp/test_brotato_reward
 *
 * Exit code 0 = all checks passed.  Prints "N checks, M failures" (the shape
 * tests/run_brotato_tests.sh parses).
 *
 * Coverage (behavioural only):
 *   - shaping OFF (every weight 0, the default) keeps the whole ledger exactly
 *     0 and leaves the reward stream untouched
 *   - shaping ON does not perturb the simulation: the BtState of a shaped run
 *     is bit-identical to an unshaped one except log/rew/episode_return
 *   - the reward delta over a run equals the logged shaping total (rw_total),
 *     and the per-group ledgers sum to it
 *   - with gamma = 1 the ledger telescopes exactly: rw_total == Phi(s_final) -
 *     Phi(s_0), i.e. F = gamma*Phi(s') - Phi(s) is what is actually added
 *     (Ng/Harada/Russell 1999: policy-invariant credit assignment)
 *   - each Phi group answers to its own state input (max-HP / harvesting /
 *     luck / banked materials behind the late_wave gate / item counts /
 *     owned pivot-weapon tier)
 *   - Log.perf is the wave REACHED (the game's DifficultyScore record), not a
 *     waves/20 fraction that saturates at 1.0, so it still ranks endless runs
 *
 * The run crosses a wave end (time_left is forced to 0) because that is where
 * Phi really moves: Demon converts half of its gold into Max HP there.
 */

#include "../ocean/brotato/brotato_core.h"
#include "../ocean/brotato/brotato_action_repeat.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* BtState is ~1.75 MiB (it embeds two persistent contact worlds); big states
 * MUST be static, never locals -- a 1.75 MiB stack frame overflows the default
 * stack (tests/test_brotato_core.cpp keeps its state in BSS for this reason). */
static BtState g_off, g_on, g_scratch;
static float g_obs[BT_OBS_SIZE];

static int g_checks = 0;
static int g_failures = 0;

static void check(int cond, const char* msg) {
    g_checks++;
    if (!cond) { g_failures++; printf("  FAIL: %s\n", msg); }
}
static void check_near(float got, float want, float rel, const char* msg) {
    g_checks++;
    if (!(bt_fabsf(got - want) <= rel * (1.0f + bt_fabsf(want)))) {
        g_failures++;
        printf("  FAIL: %s (got %.6f want %.6f)\n", msg, got, want);
    }
}

/* One env of the Demon/endless profile.  `shaping` selects the configured
 * weights; the loadout never changes, so the two runs stay comparable. */
static void setup(BtState* s, unsigned int seed, int shaping) {
    memset(s, 0, sizeof(*s));
    bt_core_init(s, (bt_u64)seed, 0, 1, BT_CHARACTER_DEMON,
                 bt_weapon_id_from_name("weapon_ghost_scepter"));
    /* max_hp is recomputed from the raw stat each step, so raise the STAT, not
     * the derived field: the run must survive the horizon (wave 9 has no
     * artificial cap in this test, and a random policy would die early). */
    s->stat_raw[BT_RW_STAT_MAX_HP] = 1.0e6f;
    s->stat_gain[BT_RW_STAT_MAX_HP] = 1.0f;
    s->hp = 1.0e6f;
    s->materials = 130.0f;            /* Demon: 50%/13-chunk -> +5 Max HP */
    if (!shaping) return;
    s->rew.gamma = 1.0f;              /* exact telescoping below */
    s->rew.hp = 0.5f;
    s->rew.harvest = 0.5f;
    s->rew.luck = 0.5f;
    s->rew.materials = 0.05f;
    s->rew.late_wave = 1;
    s->rew.items = 0.5f;
    s->rew.pivot = 1.0f;
    s->rew.pivot_family[0] = BT_WEAPONS[bt_weapon_index_from_id("weapon_pruner")].family;
    s->rew.pivot_family[1] = BT_WEAPONS[bt_weapon_index_from_id("weapon_potato_thrower")].family;
    s->rew.pivot_family[2] = BT_WEAPONS[bt_weapon_index_from_id("weapon_excalibur")].family;
    s->rew.on = 1;
}

int main(void) {
    setbuf(stdout, NULL);   /* keep the progress lines even if a check crashes */
    const int horizon = 900;
    printf("[1] shaping OFF is exactly 0 and ON leaves the sim untouched\n");
    setup(&g_off, 1234u, 0);
    setup(&g_on, 1234u, 1);
    float scratch[BT_RW_NTERMS];
    float phi0 = bt_reward_phi(&g_on, scratch);

    int terminated = 0;
    float reward_off = 0.0f, reward_on = 0.0f;
    for (int t = 0; t < horizon; t++) {
        if (t == 500) { g_off.time_left = 0.0f; g_on.time_left = 0.0f; }  /* end wave 1 */
        int action = 1 + (t * 7) % 8;                                     /* fixed walk */
        float r_off = 0.0f, term_off = 0.0f, r_on = 0.0f, term_on = 0.0f;
        bt_core_step(&g_off, action, g_obs, &r_off, &term_off);
        bt_core_step(&g_on, action, g_obs, &r_on, &term_on);
        reward_off += r_off;
        reward_on += r_on;
        if (term_off || term_on) { terminated = 1; break; }
    }
    check(!terminated, "no episode ended inside the horizon");
    check(g_off.log.rw_total == 0.0f, "OFF: log.rw_total is exactly 0");
    int ledger_zero = 1;
    for (int i = 0; i < BT_RW_NTERMS; i++) if (g_off.log.rw[i] != 0.0f) ledger_zero = 0;
    check(ledger_zero, "OFF: every log.rw[i] is exactly 0");

    /* Neutralise only what shaping may legitimately change: the ledger, the
     * config and the accumulated return.  All other state must be identical. */
    Log log_off = g_off.log, log_on = g_on.log;
    BtReward rew_off = g_off.rew, rew_on = g_on.rew;
    float ret_off = g_off.episode_return, ret_on = g_on.episode_return;
    float sh_off = g_off.ep_rew_shaping, sh_on = g_on.ep_rew_shaping;
    memset(&g_off.log, 0, sizeof(g_off.log));
    memset(&g_on.log, 0, sizeof(g_on.log));
    memset(&g_off.rew, 0, sizeof(g_off.rew));
    memset(&g_on.rew, 0, sizeof(g_on.rew));
    g_off.episode_return = 0.0f;
    g_on.episode_return = 0.0f;
    g_off.ep_rew_shaping = 0.0f;
    g_on.ep_rew_shaping = 0.0f;
    check(memcmp(&g_off, &g_on, sizeof(BtState)) == 0, "ON vs OFF: BtState bit-identical");
    g_off.log = log_off; g_on.log = log_on;
    g_off.rew = rew_off; g_on.rew = rew_on;
    g_off.episode_return = ret_off; g_on.episode_return = ret_on;
    g_off.ep_rew_shaping = sh_off; g_on.ep_rew_shaping = sh_on;

    printf("[2] the reward delta is the logged shaping total\n");
    check(g_on.log.rw_total != 0.0f, "the ledger moved (wave-end gold->max_hp)");
    check_near(reward_on - reward_off, g_on.log.rw_total, 1e-4f,
               "reward(ON) - reward(OFF) == log.rw_total");
    float group_sum = 0.0f;
    for (int i = 0; i < BT_RW_NTERMS; i++) group_sum += g_on.log.rw[i];
    check_near(group_sum, g_on.log.rw_total, 1e-3f, "sum of group ledgers == rw_total");

    printf("[3] gamma = 1 telescopes to Phi(s_final) - Phi(s_0)\n");
    float phi1 = bt_reward_phi(&g_on, scratch);
    check_near(g_on.log.rw_total, phi1 - phi0, 1e-3f, "ledger == Phi(s_final) - Phi(s_0)");

    printf("[4] every Phi group answers to its own state input\n");
    BtState* s = &g_scratch;
    float part[BT_RW_NTERMS];
    setup(s, 7u, 1);
    s->item_owned[BT_ITEM_IDX_PADDING] += 2;
    bt_reward_phi(s, part);
    check(part[4] > 0.0f, "item counts pay (Padding)");
    check(bt_weapon_add(s, (unsigned short)bt_weapon_index_from_id("weapon_pruner"), 0, 0.0f) >= 0,
          "equip pivot weapon");
    bt_reward_phi(s, part);
    check(part[5] > 0.0f, "owned pivot weapon pays, by tier");
    s->materials = 100.0f;
    bt_reward_phi(s, part);
    check(part[3] > 0.0f, "banked materials pay from late_wave on");
    s->wave = 1;
    s->rew.late_wave = 20;
    bt_reward_phi(s, part);
    check(part[3] == 0.0f, "banked materials are gated by late_wave");
    s->rew.harvest = 1.0f;
    bt_core_stat_add(s, BT_RW_STAT_HARVESTING, 10.0f);
    bt_reward_phi(s, part);
    check(part[1] > 0.0f, "harvest group reads stat_harvesting");
    s->rew.hp = 1.0f;
    bt_reward_phi(s, part);
    check(part[0] > 0.0f, "hp group reads stat_max_hp");
    s->rew.on = 0;
    check(bt_reward_phi(s, part) == 0.0f, "shaping off => Phi is exactly 0");

    printf("[5] Log.perf is the wave reached (the game's run record)\n");
    BtState* m = &g_scratch;
    setup(m, 99u, 0);
    m->wave = 7;
    m->kills = 5;
    m->ticks = 11;
    bt_core_add_log(m);
    check(m->log.perf == 7.0f, "log.perf == wave reached (7)");
    check(m->log.score == 5.0f, "log.score == kill count (5)");
    check(m->log.n == 1.0f && m->log.episode_length == 11.0f, "log.n / episode_length");
    /* Endless: the metric must not saturate (a waves/20 fraction would cap at
     * 1.0 and rank wave 21 equal to wave 40). */
    BtState* e = &g_scratch;
    setup(e, 99u, 0);
    e->wave = 37;
    e->kills = 120;
    bt_core_add_log(e);
    check(e->log.perf == 37.0f, "log.perf == 37 in endless (no saturation)");

    printf("[6] default reward weights keep fixed-seed reward streams bit-identical to pre-F17 baseline\n");
    {
        auto fnv_f32 = [](uint64_t h, float v) -> uint64_t {
            uint32_t bits = 0u;
            memcpy(&bits, &v, 4);
            for (int b = 0; b < 4; b++) {
                h ^= (uint64_t)((bits >> (b * 8)) & 0xFFu);
                h *= 1099511628211ull;
            }
            return h;
        };
        auto run_digest = [&](uint64_t seed, unsigned short ch, unsigned short wp,
                              int diff, int endless, float wave_ovr, int steps) -> uint64_t {
            BtState* st = &g_scratch;
            memset(st, 0, sizeof(*st));
            bt_core_init_rng(st, seed, 0, 1, ch, wp, 0u);
            st->particles_rng = 0;
            st->difficulty = (unsigned char)diff;
            st->endless = (unsigned char)endless;
            st->wave_ovr = wave_ovr;
            bt_core_reset(st);
            uint64_t h = 14695981039346656037ull;
            for (int t = 0; t < steps; t++) {
                int act = 1 + (t / 15) % 8;
                if (st->phase == 2) act = (st->crate_kind != BT_SHOP_NONE) ? BT_ACT_CRATE_TAKE : 0;
                else if (st->phase == 1) act = (st->shop_actions_used < 4) ? st->shop_actions_used : BT_ACT_SKIP;
                float r = 0.0f, term = 0.0f;
                bt_core_step(st, act, g_obs, &r, &term);
                h = fnv_f32(h, r);
            }
            return h;
        };
        uint64_t h_demon = run_digest(42ull, BT_CHARACTER_DEMON,
            (unsigned short)bt_weapon_id_from_name("weapon_ghost_scepter"), 6, 1, 5.0f, 3000);
        uint64_t h_wr = run_digest(7ull, bt_character_id_from_name("well_rounded"),
            (unsigned short)bt_weapon_id_from_name("weapon_pistol"), 0, 1, 6.0f, 3000);
        uint64_t h_bull = run_digest(19ull, BT_CHARACTER_BULL, BT_WEAPON_NONE, 3, 1, 6.0f, 3000);
        check(h_demon == 0xd5c4fec9a235e696ull, "demon_d6_short reward stream bit-exact with 68df911");
        // 41061c9 仅改用 item_service.tscn:288 的 upgrades 顺序分档，按 item_service.gd:265,948 重放 3000 步。
        check(h_wr == 0x4037b4abed605075ull, "well_rounded_d0 奖励序列与按游戏候选顺序重放的 41061c9 逐位一致");
        check(h_bull == 0xec59c734cf7a931bull, "bull_d3 reward stream bit-exact with 68df911");
    }

    printf("[7] configurable base reward weights & per-episode reward breakdown\n");
    {
        BtState* c = &g_scratch;
        setup(c, 55u, 0);
        c->rew.wave = 0.0f;
        check_near(bt_reward_wave_bonus(c), 0.0f, 1e-6f, "rw_wave=0 disables wave bonus (no fallback)");
        c->rew.wave = 8.0f;
        c->rew.wave_scale = 1.0f;
        c->wave = 20;
        check_near(bt_reward_wave_bonus(c), 8.0f, 1e-6f, "rw_wave_scale=1 wave 20 pays 8.0");
        c->wave = 21;
        check_near(bt_reward_wave_bonus(c), 8.8f, 1e-5f, "rw_wave_scale=1 wave 21 pays 8.8");
        c->wave = 30;
        check_near(bt_reward_wave_bonus(c), 16.0f, 1e-5f, "rw_wave_scale=1 wave 30 pays 16.0");
        c->wave = 40;
        check_near(bt_reward_wave_bonus(c), 24.0f, 1e-5f, "rw_wave_scale=1 wave 40 pays 24.0");

        // Shop buy, shop steal, stat upgrade, weapon-slot upgrade honor rw_buy / rw_upgrade.
        memset(c, 0, sizeof(*c));
        bt_core_init_rng(c, 77u, 0, 1, bt_character_id_from_name("well_rounded"),
                         (unsigned short)bt_weapon_id_from_name("weapon_pistol"), 0u);
        c->particles_rng = 0;
        c->rew.buy = 0.0f;
        c->rew.upgrade = 0.0f;
        c->rew.kill = 0.2f;
        c->rew.herd = 0.05f;
        c->rew.dmg = -0.25f;
        c->rew.regen = 0.0f;
        c->rew.dodge = 0.0f;
        c->rew.wave = 8.0f;
        c->rew.win = 100.0f;
        c->rew.death = -15.0f;
        bt_core_reset(c);

        // Stat upgrade pick with rw_upgrade = 0.0f -> 0.0f.
        c->phase = 2;
        c->pending_upgrades = 2;
        bt_progress_roll_upgrade(c);
        float r = -1.0f, tm = 0.0f;
        bt_core_step(c, 0, g_obs, &r, &tm);
        check_near(r, 0.0f, 1e-6f, "stat upgrade with rw_upgrade=0 pays 0");
        check_near(c->ep_rew_upgrade, 0.0f, 1e-6f, "ep_rew_upgrade stays 0");

        // Weapon-slot upgrade offer with rw_upgrade = 1.25f -> 1.25f.
        c->rew.upgrade = 1.25f;
        c->phase = 2;
        c->pending_upgrades = 1;
        c->lvl_offers[0] = (unsigned short)BT_UPGRADE_SLOT_OFFER;
        c->lvl_offers[1] = c->lvl_offers[2] = c->lvl_offers[3] = 0;
        bt_core_step(c, 0, g_obs, &r, &tm);
        check_near(r, 1.25f, 1e-6f, "weapon-slot upgrade with rw_upgrade=1.25 pays 1.25");
        check_near(c->ep_rew_upgrade, 1.25f, 1e-6f, "ep_rew_upgrade tracks 1.25 even after transition to shop");

        // Shop buy with rw_buy = 0.0f -> 0.0f, then rw_buy = 0.75f -> 0.75f, then steal -> 0.75f.
        check(c->phase == 1, "entered shop after last upgrade");
        c->materials = 10000.0f;
        bt_core_step(c, BT_ACT_BUY0, g_obs, &r, &tm);
        check_near(r, 0.0f, 1e-6f, "shop buy with rw_buy=0 pays 0");
        c->rew.buy = 0.75f;
        bt_core_step(c, BT_ACT_BUY0 + 1, g_obs, &r, &tm);
        check_near(r, 0.75f, 1e-6f, "shop buy with rw_buy=0.75 pays 0.75");
        c->shop_item_steals = 1;
        bt_core_step(c, BT_ACT_STEAL0 + 2, g_obs, &r, &tm);
        check_near(r, 0.75f, 1e-6f, "shop steal with rw_buy=0.75 pays 0.75");
        check_near(c->ep_rew_buy, 1.50f, 1e-6f, "ep_rew_buy accumulates buy + steal == 1.50");

        // Dodge reward respects rw_dodge, damage respects rw_dmg, death respects rw_death.
        bt_core_reset(c);
        c->dodge = 1.0f;
        c->p_dodge = 1.0f;
        c->rew.dodge = 0.33f;
        float dr = 0.0f;
        (void)bt_player_take_damage(c, 5.0, 1, 1, 1, -1, &dr);
        check_near(dr, 0.33f, 1e-6f, "dodge pays rw_dodge=0.33");
        c->rew.dodge = 0.0f;
        dr = 0.0f;
        (void)bt_player_take_damage(c, 5.0, 1, 1, 1, -1, &dr);
        check_near(dr, 0.0f, 1e-6f, "dodge with rw_dodge=0 pays 0");

        // Wave clear + campaign wave-20 win + death breakdown flush into Log.
        bt_core_reset(c);
        c->endless = 0;
        c->wave = BT_WAVES;
        c->time_left = 0.0f;
        c->hp = c->p_max_hp;
        c->rew.wave = 8.0f;
        c->rew.win = 77.0f;
        bt_core_step(c, 0, g_obs, &r, &tm);
        check(tm == 1.0f, "wave 20 campaign clear terminates episode");
        check_near(r, 85.0f, 1e-4f, "wave 20 clear pays rw_wave(8) + rw_win(77) == 85");
        check_near(c->log.rew_wave, 8.0f, 1e-5f, "log.rew_wave flushed == 8.0");

        // Death with rw_death = -15.0f flushes log.rew_death == -15.0f.
        c->endless = 1;
        bt_core_reset(c);
        c->log.rew_death = 0.0f;
        c->hp = 0.0f;
        c->rew.death = -15.0f;
        c->rew.regen = 0.0f;
        bt_core_step(c, 0, g_obs, &r, &tm);
        check(tm == 1.0f, "hp==0 terminates episode");
        check_near(r, -15.0f, 1e-5f, "death pays rw_death == -15.0");
        check_near(c->log.rew_death, -15.0f, 1e-5f, "log.rew_death flushed == -15.0");
        check_near(c->ep_rew_death, 0.0f, 1e-6f, "ep_rew_death zeroed after autoreset");
    }

    printf("[8] F20 normalized rewards (rw_gold, rw_dmg_norm, rw_wave_drip_max, rw_terminal_phi_cap) & clamp tracking\n");
    {
        BtState* c = &g_scratch;

        // (a) rw_gold: combat floor pickup pays rw_gold * collected; wave-end bag & shop recycle do not.
        memset(c, 0, sizeof(*c));
        bt_core_init_rng(c, 101u, 0, 1, BT_CHARACTER_DEMON,
                         (unsigned short)bt_weapon_id_from_name("weapon_ghost_scepter"), 0u);
        c->particles_rng = 0;
        c->rew.regen = 0.0f;
        c->rew.gold = 0.0015f;
        bt_core_reset(c);
        c->e_used = 0;
        c->matalive[0] = 1;
        c->matcount = 1;
        c->mat_used = 1;
        c->matx[0] = c->px;
        c->maty[0] = c->py;
        c->matval[0] = 10;
        c->mat_mob[0] = -1;
        c->mat_by[0] = 0;
        c->mat_attr[0] = 1;
        c->mat_arc[0][BT_LOOT_ARC_MON] = 1.0f;
        c->mat_rot[0] = 0.0f;
        float r = 0.0f, tm = 0.0f;
        bt_core_step(c, BT_ACT_HOLD, g_obs, &r, &tm);
        check_near(c->ep_rew_gold, 0.015f, 1e-6f, "combat floor material pickup pays rw_gold * 10 == 0.015");
        check_near(r, 0.015f, 1e-6f, "step reward equals rw_gold * 10 when no other reward fires");

        // Wave-end bag banking must not pay rw_gold.
        c->end_wave_active = 1;
        c->end_wave_timer = 10;
        c->matalive[0] = 1;
        c->matcount = 1;
        c->mat_used = 1;
        float bx = 0.0f, by = 0.0f;
        bt_loot_bag_pos(c, &bx, &by);
        c->matx[0] = bx;
        c->maty[0] = by;
        c->matval[0] = 20;
        c->mat_arc[0][BT_LOOT_ARC_MON] = 1.0f;
        c->mat_rot[0] = 0.0f;
        float gold_before = c->ep_rew_gold;
        bt_core_step(c, BT_ACT_HOLD, g_obs, &r, &tm);
        check_near(c->ep_rew_gold, gold_before, 1e-6f, "wave-end bag banking does not pay rw_gold");

        // Shop weapon recycle must not pay rw_gold.
        c->phase = 1;
        c->end_wave_active = 0;
        c->rew.buy = 0.0f;
        bt_core_step(c, BT_ACT_RECYCLE0, g_obs, &r, &tm);
        check_near(c->ep_rew_gold, gold_before, 1e-6f, "shop weapon recycle does not pay rw_gold");

        // (b) rw_dmg_norm: raw vs max_hp-normalized clamp [0.08, 1.0].
        bt_core_reset(c);
        c->p_max_hp = 500.0f;
        c->rew.dmg = -0.08f;
        c->rew.dmg_norm = 0;
        check_near(bt_reward_dmg_penalty(c, 50.0f), -4.0f, 1e-6f, "rw_dmg_norm=0 uses raw taken * rw_dmg");
        c->rew.dmg_norm = 1;
        check_near(bt_reward_dmg_penalty(c, 1.0f), -0.08f * 0.08f, 1e-6f, "rw_dmg_norm=1 lower clamp at 0.08");
        check_near(bt_reward_dmg_penalty(c, 250.0f), -0.08f * 0.50f, 1e-6f, "rw_dmg_norm=1 scales taken/max_hp");
        check_near(bt_reward_dmg_penalty(c, 900.0f), -0.08f * 1.00f, 1e-6f, "rw_dmg_norm=1 upper clamp at 1.0");

        // (c) rw_wave_drip_max: drips at most cap per frame, zeroed on death.
        c->endless = 1;
        c->rew.wave = 0.45f;
        c->rew.wave_scale = 1.78f;
        c->rew.wave_drip_max = 0.20f;
        c->rew.regen = 0.0f;
        c->rew.death = -0.70f;
        bt_core_reset(c);
        c->wave = 30;
        check_near(bt_reward_wave_bonus(c), 0.45f * (1.0f + 1.78f * 1.0f), 1e-5f, "v3 wave 30 bonus == 1.251");
        c->wave = 1;
        c->time_left = 0.0f;
        c->hp = c->p_max_hp;
        c->e_used = 0;
        bt_step_repeat(c, BT_ACT_HOLD, g_obs, &r, &tm, 1);
        check_near(r, 0.20f, 1e-6f, "K=1 wave 1 clear drips 0.20 on first frame");
        check_near(c->pending_wave_rew, 0.25f, 1e-6f, "K=1 pending_wave_rew == 0.25");
        // Death before finishing drip clears pending_wave_rew and does not drip on death step.
        c->hp = 0.0f;
        bt_step_repeat(c, BT_ACT_HOLD, g_obs, &r, &tm, 2);
        check(tm == 1.0f, "death terminates during pending wave drip");
        check_near(r, -0.70f, 1e-6f, "death step pays -0.70 without dripping leftover wave bonus");
        check_near(c->log.rew_wave, 0.20f, 1e-5f, "log.rew_wave equals actually dripped 0.20");
        check_near(c->pending_wave_rew, 0.0f, 1e-6f, "pending_wave_rew zeroed after death");

        // Wave 30 (1.251 bonus) under K=2 drips at most 1x wave_drip_max (0.20) per decision step (F25).
        bt_core_reset(c);
        c->wave = 30;
        c->time_left = 0.0f;
        c->hp = c->p_max_hp;
        c->e_used = 0;
        bt_step_repeat(c, BT_ACT_HOLD, g_obs, &r, &tm, 2);
        check_near(r, 0.20f, 1e-5f, "K=2 wave 30 drips 1x 0.20 per decision step");
        check_near(c->pending_wave_rew, 1.251f - 0.20f, 1e-4f, "K=2 pending_wave_rew remaining == 1.051");

        // Campaign wave-20 win with rw_wave_drip_max writes rw_wave + rw_win to pending_wave_rew and caps step at drip_max.
        c->endless = 0;
        c->rew.win = 5.0f;
        bt_core_reset(c);
        c->wave = BT_WAVES;
        c->time_left = 0.0f;
        c->hp = c->p_max_hp;
        c->e_used = 0;
        bt_step_repeat(c, BT_ACT_HOLD, g_obs, &r, &tm, 1);
        check(tm == 1.0f, "campaign wave-20 win terminates");
        check_near(r, 0.20f, 1e-6f, "campaign wave-20 win with drip caps final step reward at rw_wave_drip_max");

        // (d) rw_terminal_phi_cap: death caps decay to -clamp(0.15*phi, 0, cap); non-death terminal is 0.
        c->endless = 1;
        c->rew.wave_drip_max = 0.0f;
        c->rew.gamma = 0.9995f;
        c->rew.scale = 1.0f;
        c->rew.hp = 0.5f;
        c->rew.on = 1;
        c->rew.terminal_phi_cap = 0.20f;
        bt_core_reset(c);
        c->stat_raw[BT_RW_STAT_MAX_HP] = 100.0f; // sqrt(100)*0.5 = 5.0 -> 0.15*5 = 0.75 -> capped at 0.20
        float p0[BT_RW_NTERMS];
        float phi_large = bt_reward_phi(c, p0);
        check_near(phi_large, 5.0f, 1e-5f, "phi_large == 5.0");
        c->hp = 0.0f;
        float f_death_cap = bt_reward_shaping(c, p0, 1);
        check_near(f_death_cap, -0.20f, 1e-6f, "death terminal_phi_cap caps large phi decay at -0.20");
        // Small phi below cap: 0.15 * 0.5 = 0.075.
        c->stat_raw[BT_RW_STAT_MAX_HP] = 1.0f; // sqrt(1)*0.5 = 0.5 -> 0.15*0.5 = 0.075
        float phi_small = bt_reward_phi(c, p0);
        check_near(phi_small, 0.5f, 1e-5f, "phi_small == 0.5");
        float f_death_small = bt_reward_shaping(c, p0, 1);
        check_near(f_death_small, -0.075f, 1e-6f, "death terminal_phi_cap scales small phi as -0.15*phi");
        // Non-death terminal (hp > 0) pays 0.0f.
        c->hp = 10.0f;
        float f_non_death = bt_reward_shaping(c, p0, 1);
        check_near(f_non_death, 0.0f, 1e-6f, "non-death terminal with terminal_phi_cap pays 0.0");

        // (e) rw_clamp_loss & rw_clamp_frac across K=1 and K=2 decision steps via BtStepStats.
        memset(c, 0, sizeof(*c));
        bt_core_init_rng(c, 102u, 0, 1, BT_CHARACTER_DEMON,
                         (unsigned short)bt_weapon_id_from_name("weapon_ghost_scepter"), 0u);
        c->particles_rng = 0;
        c->endless = 1;
        c->rew.regen = 0.60f; // hp < 0.85*max_hp pays +0.60/frame -> K=2 step pays +1.20 -> clamp loss 0.20!
        c->rew.death = -0.50f;
        bt_core_reset(c);
        c->e_used = 0;
        c->hp = c->p_max_hp * 0.5f;
        BtStepStats st_k2 = {0};
        // Decision 1 (K=2): 2 frames x 0.60 = 1.20 -> clamp loss +0.20, clamp cnt = 1.
        int f1 = bt_step_repeat(c, BT_ACT_HOLD, g_obs, &r, &tm, 2);
        bt_record_step(&st_k2, f1, r, tm);
        check_near(r, 1.20f, 1e-5f, "K=2 sums two 0.60 frames to 1.20");
        check_near(st_k2.episode_clamp_sum, 0.20f, 1e-5f, "K=2 tracks clamp loss 0.20 on combined decision reward");
        check(st_k2.episode_clamp_cnt == 1 && st_k2.episode_decisions == 1, "K=2 records 1 clamped decision out of 1");
        // Decision 2 (K=2, death on frame 1): regen 0.60 + death -0.50 = +0.10 (unclamped).
        c->hp = 0.0f;
        int f2 = bt_step_repeat(c, BT_ACT_HOLD, g_obs, &r, &tm, 2);
        bt_record_step(&st_k2, f2, r, tm);
        check(tm == 1.0f, "K=2 death terminates episode");
        check_near(st_k2.completed_clamp_loss, 0.20f, 1e-5f, "completed_clamp_loss == 0.20");
        check_near(st_k2.completed_clamp_frac, 0.50f, 1e-5f, "completed_clamp_frac == 1/2 == 0.50");
        check_near(st_k2.episode_clamp_sum, 0.0f, 1e-6f, "episode_clamp_sum reset after episode end");
        check(st_k2.episode_clamp_cnt == 0 && st_k2.episode_decisions == 0, "episode_clamp_cnt/decisions reset after episode end");
    }

    printf("[9] F21 rw_concave concave compression, monotonic weapon combines & 74-char bounds\n");
    {
        BtState* c = &g_scratch;
        float part[BT_RW_NTERMS];

        // (a) Demon monotonic Ghost Scepter combines & pivot gating under rw_concave=1.
        memset(c, 0, sizeof(*c));
        bt_core_init_rng(c, 201u, 0, 1, BT_CHARACTER_DEMON,
                         (unsigned short)bt_weapon_id_from_name("weapon_ghost_scepter"), 0u);
        c->particles_rng = 0;
        c->endless = 1;
        c->rew.on = 1;
        c->rew.concave = 1;
        c->rew.scale = 1.0f;
        c->rew.gamma = 0.9995f;
        c->rew.hp = 0.080f;
        c->rew.harvest = 0.055f;
        c->rew.luck = 0.028f;
        c->rew.materials = 0.022f;
        c->rew.late_wave = 12;
        c->rew.items = 0.045f;
        c->rew.pivot = 0.060f;
        c->rew.damage = 0.025f;
        c->rew.auto_role = 0.05f;
        c->rew.guide_char = BT_CHARACTER_DEMON;
        c->rew.pivot_family[0] = BT_WEAPONS[BT_WEAPON_IDX_WEAPON_PRUNER_1].family;
        c->rew.pivot_family[1] = BT_WEAPONS[BT_WEAPON_IDX_WEAPON_POTATO_THROWER_2].family;
        c->rew.pivot_family[2] = BT_WEAPONS[BT_WEAPON_IDX_WEAPON_EXCALIBUR_4].family;
        bt_core_reset(c);

        // 2x T1 Ghost Scepter -> early combine into 1x T2 must decrease part[5].
        c->wpn_count = 2;
        c->wpn_id[0] = BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1;
        c->wpn_id[1] = BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1;
        bt_reward_phi(c, part);
        float p_2t1 = part[5];
        c->wpn_count = 1;
        c->wpn_id[0] = BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_2;
        bt_reward_phi(c, part);
        float p_1t2 = part[5];
        check(p_2t1 > p_1t2 && p_1t2 > 0.0f, "concave Demon: 2xT1 Ghost Scepter > 1xT2 > 0");

        // Full 6 slots combining monotonically from 6xT1 up to 6xT4.
        const unsigned short scepter_tiers[4] = {
            BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1,
            BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_2,
            BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_3,
            BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_4,
        };
        c->wpn_count = 6;
        for (int i = 0; i < 6; i++) c->wpn_id[i] = scepter_tiers[0];
        bt_reward_phi(c, part);
        float prev_wpn = part[5];
        int mono_ok = 1;
        for (int tier = 1; tier <= 3; tier++) {
            for (int slot = 0; slot < 6; slot++) {
                c->wpn_id[slot] = scepter_tiers[tier];
                bt_reward_phi(c, part);
                if (!(part[5] > prev_wpn)) mono_ok = 0;
                prev_wpn = part[5];
            }
        }
        check(mono_ok, "concave Demon: 6-slot Ghost Scepter T1->T4 upgrades strictly monotonic");

        // Pre-pivot: Pruner without Spicy Sauce pays 0; with Spicy Sauce pays > 0.
        c->wave = 10;
        c->stat_raw[BT_RW_STAT_MAX_HP] = 100.0f;
        c->wpn_count = 1;
        c->wpn_id[0] = BT_WEAPON_IDX_WEAPON_PRUNER_4;
        c->item_owned[BT_ITEM_IDX_SPICY_SAUCE] = 0;
        bt_reward_phi(c, part);
        check_near(part[5], 0.0f, 1e-6f, "concave Demon pre-pivot Pruner without Spicy Sauce pays 0");
        c->item_owned[BT_ITEM_IDX_SPICY_SAUCE] = 1;
        bt_reward_phi(c, part);
        check(part[5] > 0.0f, "concave Demon pre-pivot Pruner with Spicy Sauce pays positive");

        // Post-pivot (wave >= 25 && max_hp >= 400): T4 pivot > T4 scepter > T1 pruner.
        c->wave = 25;
        c->stat_raw[BT_RW_STAT_MAX_HP] = 420.0f;
        c->wpn_id[0] = BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_4;
        bt_reward_phi(c, part);
        float p_scepter4_post = part[5];
        c->wpn_id[0] = BT_WEAPON_IDX_WEAPON_POTATO_THROWER_4;
        bt_reward_phi(c, part);
        float p_potato4_post = part[5];
        c->wpn_id[0] = BT_WEAPON_IDX_WEAPON_PRUNER_1;
        bt_reward_phi(c, part);
        float p_pruner1_post = part[5];
        check(p_potato4_post > p_scepter4_post && p_scepter4_post > p_pruner1_post,
              "concave Demon post-pivot: T4 Potato Thrower > T4 Scepter > T1 Pruner");

        // (b) Materials 120 cap without Padding, uncapped with Padding, and non-negative Demon wave-end conversion.
        c->wave = 12;
        c->item_owned[BT_ITEM_IDX_PADDING] = 0;
        c->materials = 120.0f;
        bt_reward_phi(c, part);
        float mat_120 = part[3];
        c->materials = 500.0f;
        bt_reward_phi(c, part);
        check_near(part[3], mat_120, 1e-6f, "concave materials capped at 120 without Padding");
        c->item_owned[BT_ITEM_IDX_PADDING] = 1;
        bt_reward_phi(c, part);
        check(part[3] > mat_120 && part[3] < 0.1f, "concave materials uncapped with Padding and bounded");

        const float test_mats[] = { 100.0f, 120.0f, 200.0f, 300.0f, 500.0f, 1000.0f };
        int conv_ok = 1;
        for (int pad = 0; pad <= 1; pad++) {
            for (int mi = 0; mi < 6; mi++) {
                c->wave = 12;
                c->stat_raw[BT_RW_STAT_MAX_HP] = 200.0f;
                c->stat_gain[BT_RW_STAT_MAX_HP] = 1.0f;
                c->item_owned[BT_ITEM_IDX_PADDING] = (unsigned short)pad;
                c->materials = test_mats[mi];
                float p0[BT_RW_NTERMS], p1[BT_RW_NTERMS];
                bt_reward_phi(c, p0);
                // demon_effect_1.tres: 50% materials -> +1 max_hp per 13 gold.
                bt_character_convert_end_of_wave(c);
                bt_reward_phi(c, p1);
                float d_hp_mat = (p1[0] + p1[3]) - (p0[0] + p0[3]);
                if (!(d_hp_mat >= 0.0f && d_hp_mat < 0.5f)) conv_ok = 0;
            }
        }
        check(conv_ok, "concave Demon W12 gold->HP conversion net delta >= 0 for M=100..1000 with/without Padding");

        // (c) Wave 21 harvesting 20% decay (run_data.gd:18 ENDLESS_HARVESTING_DECREASE = 20): |dPhi| <= 0.15.
        c->wave = 21;
        c->stat_raw[BT_RW_STAT_HARVESTING] = 500.0f;
        c->harvest = 500.0f;
        float ph0 = bt_reward_phi(c, part);
        bt_progress_harvest_timer(c);
        float ph1 = bt_reward_phi(c, part);
        check(bt_fabsf(ph1 - ph0) <= 0.15f && ph1 < ph0,
              "concave W21 harvesting 500->400 decay keeps |dPhi| <= 0.15");

        // (d) 0-slot Bull, multi-slot Baby/Multitasker bounds, BT_CHAR_RW_ITEMS cap at 8, and generic starting_weapon combines.
        memset(c, 0, sizeof(*c));
        bt_core_init_rng(c, 202u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE, 0u);
        c->rew.on = 1; c->rew.concave = 1; c->rew.scale = 1.0f; c->rew.auto_role = 0.05f;
        c->rew.guide_char = BT_CHARACTER_DEMON;
        bt_core_reset(c);
        bt_reward_phi(c, part);
        float bull_p7_0 = part[7];
        c->item_owned[BT_CHAR_RW_ITEMS[BT_CHAR_REWARDS[BT_CHARACTER_BULL].item_first].item] = 8;
        bt_reward_phi(c, part);
        float bull_p7_8 = part[7];
        c->item_owned[BT_CHAR_RW_ITEMS[BT_CHAR_REWARDS[BT_CHARACTER_BULL].item_first].item] = 20;
        bt_reward_phi(c, part);
        check(bull_p7_8 > bull_p7_0 && bt_fabsf(part[7] - bull_p7_8) <= 1e-6f,
              "concave auto_role caps BT_CHAR_RW_ITEMS per-item count at 8");

        // Baby 24 slots: monotonic and bounded.
        memset(c, 0, sizeof(*c));
        bt_core_init_rng(c, 203u, 0, 1, BT_CHARACTER_BABY,
                         (unsigned short)bt_weapon_id_from_name("weapon_stick"), 0u);
        c->rew.on = 1; c->rew.concave = 1; c->rew.scale = 1.0f; c->rew.auto_role = 0.05f;
        c->rew.guide_char = BT_CHARACTER_DEMON;
        bt_core_reset(c);
        c->weapon_slot_limit = 24;
        unsigned short stick4 = (unsigned short)bt_weapon_id_from_name("weapon_stick_4");
        c->wpn_count = 24;
        for (int i = 0; i < 24; i++) c->wpn_id[i] = stick4;
        bt_reward_phi(c, part);
        float baby_24 = part[7];
        c->wpn_count = 23;
        bt_reward_phi(c, part);
        check(baby_24 > part[7] && baby_24 < 2.0f,
              "concave Baby 24x T4 starting-family weapons stay monotonic and bounded");

        // Well-Rounded starting_weapon combines: 2xT1 > 1xT2, 6xT1 < 5xT1+1xT2.
        memset(c, 0, sizeof(*c));
        bt_core_init_rng(c, 204u, 0, 1, BT_CHARACTER_WELL_ROUNDED,
                         BT_WEAPON_IDX_WEAPON_PISTOL_1, 0u);
        c->rew.on = 1; c->rew.concave = 1; c->rew.scale = 1.0f; c->rew.auto_role = 0.05f;
        c->rew.guide_char = BT_CHARACTER_DEMON;
        bt_core_reset(c);
        c->wpn_count = 2;
        c->wpn_id[0] = c->wpn_id[1] = BT_WEAPON_IDX_WEAPON_PISTOL_1;
        bt_reward_phi(c, part);
        float wr_2t1 = part[7];
        c->wpn_count = 1;
        c->wpn_id[0] = BT_WEAPON_IDX_WEAPON_PISTOL_2;
        bt_reward_phi(c, part);
        float wr_1t2 = part[7];
        c->wpn_count = 6;
        for (int i = 0; i < 6; i++) c->wpn_id[i] = BT_WEAPON_IDX_WEAPON_PISTOL_1;
        bt_reward_phi(c, part);
        float wr_6t1 = part[7];
        c->wpn_id[0] = BT_WEAPON_IDX_WEAPON_PISTOL_2;
        bt_reward_phi(c, part);
        float wr_5t1_1t2 = part[7];
        check(wr_2t1 > wr_1t2 && wr_5t1_1t2 > wr_6t1,
              "concave Well-Rounded starting_weapon combines obey 2xT1 > 1xT2 and 5xT1+1xT2 > 6xT1");

        // Cyborg half-wave temp_stat conversion must not perturb concave permanent-stat Phi.
        memset(c, 0, sizeof(*c));
        bt_core_init_rng(c, 205u, 0, 1, BT_CHARACTER_CYBORG,
                         (unsigned short)bt_weapon_id_from_name("weapon_minigun"), 0u);
        c->rew.on = 1; c->rew.concave = 1; c->rew.scale = 1.0f;
        c->rew.damage = 0.025f; c->rew.auto_role = 0.05f;
        c->rew.guide_char = BT_CHARACTER_DEMON;
        bt_core_reset(c);
        c->stat_raw[BT_RW_STAT_RANGED_DAMAGE] = 150.0f;
        float cyb_before = bt_reward_phi(c, part);
        bt_character_convert_half_wave(c);
        float cyb_after = bt_reward_phi(c, part);
        check_near(cyb_after, cyb_before, 1e-6f,
                   "concave Cyborg half-wave temp_stat conversion leaves Phi invariant");
    }

    printf("[10] F25 decision-step shaping/drip, initial-phi anchoring, Demon traps/off-plan weapons & K=2 double-hit death bound\n");
    {
        BtState* c = &g_scratch;
        float part[BT_RW_NTERMS];
        auto set_v3_rew = [](BtState* st, int anchor) {
            st->rew.on = 1;
            st->rew.concave = 1;
            st->rew.anchor_init = (unsigned char)(anchor ? 1 : 0);
            st->rew.scale = 1.0f;
            st->rew.gamma = 0.9995f;
            st->rew.buy = 0.0f;
            st->rew.upgrade = 0.0f;
            st->rew.regen = 0.0f;
            st->rew.herd = 0.0f;
            st->rew.dodge = 0.0f;
            st->rew.win = 0.0f;
            st->rew.wave = 0.45f;
            st->rew.wave_scale = 1.78f;
            st->rew.wave_drip_max = 0.20f;
            st->rew.kill = 0.0020f;
            st->rew.gold = 0.0015f;
            st->rew.dmg = -0.08f;
            st->rew.dmg_norm = 1;
            st->rew.death = -0.70f;
            st->rew.terminal_phi_cap = 0.20f;
            st->rew.hp = 0.080f;
            st->rew.harvest = 0.055f;
            st->rew.luck = 0.028f;
            st->rew.materials = 0.022f;
            st->rew.late_wave = 12;
            st->rew.items = 0.045f;
            st->rew.pivot = 0.060f;
            st->rew.damage = 0.025f;
            st->rew.auto_role = 0.05f;
            st->rew.guide_char = BT_CHARACTER_DEMON;
            st->rew.item_w[0] = 0.048f; /* padding */
            st->rew.pivot_family[0] = BT_WEAPONS[BT_WEAPON_IDX_WEAPON_PRUNER_1].family;
            st->rew.pivot_family[1] = BT_WEAPONS[BT_WEAPON_IDX_WEAPON_POTATO_THROWER_2].family;
            st->rew.pivot_family[2] = BT_WEAPONS[BT_WEAPON_IDX_WEAPON_EXCALIBUR_4].family;
        };

        // (a) rw_anchor_init=1: all 74 characters start with Phi(s_0)==0 and every part[i]==0,
        //     and a no-change step produces shaping == 0.0f.
        int all74_zero_phi0 = 1;
        int all74_zero_idle_shaping = 1;
        for (int cid = 0; cid < BT_NCHARACTERS; cid++) {
            unsigned short sw = BT_WEAPON_NONE;
            if (BT_CHARACTERS[cid].weapon_slots > 0 && BT_CHARACTERS[cid].start_count > 0) {
                sw = BT_CHARACTER_START_IDS[BT_CHARACTERS[cid].start_first];
            }
            memset(c, 0, sizeof(*c));
            bt_core_init_rng(c, (bt_u64)(300 + cid), 0, 1, (unsigned short)cid, sw, 0u);
            c->particles_rng = 0;
            c->endless = 1;
            set_v3_rew(c, 1);
            bt_core_reset(c);
            float phi0 = bt_reward_phi(c, part);
            if (bt_fabsf(phi0) > 1e-6f) all74_zero_phi0 = 0;
            for (int i = 0; i < BT_RW_NTERMS; i++) {
                if (bt_fabsf(part[i]) > 1e-6f) all74_zero_phi0 = 0;
            }
            float idle_f = bt_reward_shaping(c, part, 0);
            if (bt_fabsf(idle_f) > 1e-6f) all74_zero_idle_shaping = 0;
        }
        check(all74_zero_phi0, "rw_anchor_init=1: all 74 characters start with Phi(s_0)==0 across all 8 terms");
        check(all74_zero_idle_shaping, "rw_anchor_init=1: no-change frame has bt_reward_shaping==0 across all 74 chars");

        // (b) Marginal buying deltas (Ghost Scepter / Padding) are invariant to rw_anchor_init,
        //     while off-plan weapons & Demon trap items produce exact negative deltas.
        memset(c, 0, sizeof(*c));
        bt_core_init_rng(c, 388u, 0, 1, BT_CHARACTER_DEMON, BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1, 0u);
        c->particles_rng = 0;
        c->endless = 1;
        set_v3_rew(c, 0);
        bt_core_reset(c);
        float p_unanch_0 = bt_reward_phi(c, part);
        c->item_owned[BT_ITEM_IDX_PADDING] += 1;
        float d_pad_unanch = bt_reward_phi(c, part) - p_unanch_0;
        c->wpn_id[c->wpn_count++] = BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1;
        float d_sc_unanch = bt_reward_phi(c, part) - (p_unanch_0 + d_pad_unanch);

        set_v3_rew(c, 1);
        bt_core_reset(c);
        float p_anch_0 = bt_reward_phi(c, part);
        check_near(p_anch_0, 0.0f, 1e-6f, "Demon anchored initial Phi == 0");
        c->item_owned[BT_ITEM_IDX_PADDING] += 1;
        float d_pad_anch = bt_reward_phi(c, part) - p_anch_0;
        c->wpn_id[c->wpn_count++] = BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1;
        float d_sc_anch = bt_reward_phi(c, part) - (p_anch_0 + d_pad_anch);
        check_near(d_pad_anch, d_pad_unanch, 1e-6f, "Padding marginal dPhi invariant to rw_anchor_init");
        check_near(d_sc_anch, d_sc_unanch, 1e-6f, "Ghost Scepter marginal dPhi invariant to rw_anchor_init");

        // Off-plan weapon (Pistol on Demon): pivot -= 0.25 -> part[5] delta == -0.015.
        float phi_before_off = bt_reward_phi(c, part);
        c->wpn_id[c->wpn_count++] = BT_WEAPON_IDX_WEAPON_PISTOL_1;
        float d_off = bt_reward_phi(c, part) - phi_before_off;
        check_near(d_off, -0.015f, 1e-6f, "Demon off-plan weapon pays -0.25 * 0.060 == -0.015");

        // Demon trap items in part[4].
        float phi_base = bt_reward_phi(c, part);
        c->item_owned[BT_ITEM_IDX_WEIRD_GHOST] = 1;
        check_near(bt_reward_phi(c, part) - phi_base, -0.55f, 1e-5f, "Demon weird_ghost penalty == -0.55");
        c->item_owned[BT_ITEM_IDX_WEIRD_GHOST] = 0;
        c->item_owned[BT_ITEM_IDX_HOURGLASS] = 1;
        c->item_owned[BT_ITEM_IDX_BROKEN_HOURGLASS] = 1;
        check_near(bt_reward_phi(c, part) - phi_base, -1.10f, 1e-5f, "Demon hourglass + broken_hourglass == -1.10");
        c->item_owned[BT_ITEM_IDX_HOURGLASS] = 0;
        c->item_owned[BT_ITEM_IDX_BROKEN_HOURGLASS] = 0;
        c->item_owned[BT_ITEM_IDX_BLOOD_DONATION] = 1;
        c->item_owned[BT_ITEM_IDX_BLOODY_HAND] = 1;
        check_near(bt_reward_phi(c, part) - phi_base, -0.90f, 1e-5f, "Demon blood_donation + bloody_hand == -0.90");
        c->item_owned[BT_ITEM_IDX_BLOOD_DONATION] = 0;
        c->item_owned[BT_ITEM_IDX_BLOODY_HAND] = 0;
        c->item_owned[BT_ITEM_IDX_HANDCUFFS] = 1;
        check_near(bt_reward_phi(c, part) - phi_base, -1.00f, 1e-5f, "Demon handcuffs penalty == -1.00");
        c->item_owned[BT_ITEM_IDX_HANDCUFFS] = 0;
        c->item_owned[BT_ITEM_IDX_SHACKLES] = 1;
        check_near(bt_reward_phi(c, part) - phi_base, -0.35f, 1e-5f, "Demon shackles penalty == -0.35");
        c->item_owned[BT_ITEM_IDX_SHACKLES] = 0;
        c->item_owned[BT_ITEM_IDX_BAIT] = 2;
        check_near(bt_reward_phi(c, part) - phi_base, -1.00f, 1e-5f, "Demon 2x bait penalty == -1.00");
        c->item_owned[BT_ITEM_IDX_BAIT] = 0;

        // Non-Demon (Masochist) with guide_char=demon must NOT get Demon trap penalties.
        memset(c, 0, sizeof(*c));
        bt_core_init_rng(c, 389u, 0, 1, bt_character_id_from_name("masochist"),
                         BT_WEAPON_IDX_WEAPON_SCISSORS_1, 0u);
        c->particles_rng = 0;
        c->endless = 1;
        set_v3_rew(c, 1);
        bt_core_reset(c);
        c->item_owned[BT_ITEM_IDX_BLOOD_DONATION] = 1;
        c->item_owned[BT_ITEM_IDX_HANDCUFFS] = 1;
        c->item_owned[BT_ITEM_IDX_WEIRD_GHOST] = 1;
        bt_reward_phi(c, part);
        check_near(part[4], 0.0f, 1e-6f, "non-Demon (masochist) part[4] unaffected by Demon-only trap penalties");

        // (d) K=2 decision-step shaping applies gamma*Phi(s_{t+2}) - Phi(s_t) ONCE, not twice.
        memset(c, 0, sizeof(*c));
        bt_core_init_rng(c, 390u, 0, 1, BT_CHARACTER_DEMON, BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1, 0u);
        c->particles_rng = 0;
        c->endless = 1;
        set_v3_rew(c, 0); /* keep Phi(s_t) large and positive so 1x vs 2x decay is clearly distinguishable */
        c->rew.gamma = 0.99f;
        bt_core_reset(c);
        c->stat_raw[BT_RW_STAT_MAX_HP] = 400.0f;
        c->p_max_hp = 400.0f;
        c->max_hp = 400.0f;
        c->hp = 400.0f;
        c->e_used = 0;
        float p_t0[BT_RW_NTERMS], p_t2[BT_RW_NTERMS];
        float phi_t0 = bt_reward_phi(c, p_t0);
        float r_k2 = 0.0f, tm_k2 = 0.0f;
        int f_k2 = bt_step_repeat(c, BT_ACT_HOLD, g_obs, &r_k2, &tm_k2, 2);
        float phi_t2 = bt_reward_phi(c, p_t2);
        float want_once = c->rew.gamma * phi_t2 - phi_t0;
        float wrong_twice = (c->rew.gamma * phi_t0 - phi_t0) + (c->rew.gamma * phi_t2 - phi_t0);
        check(f_k2 == 2 && tm_k2 == 0.0f, "K=2 combat decision step ran 2 subframes");
        check_near(r_k2, want_once, 1e-5f, "K=2 decision-step shaping == gamma*Phi(s_{t+2}) - Phi(s_t) once");
        check(bt_fabsf(r_k2 - wrong_twice) > 0.01f, "K=2 no longer leaks double subframe potential decay");

        // (e) Extreme K=2 double-subframe hit + death + terminal_phi_cap: total step reward >= -1.0f.
        memset(c, 0, sizeof(*c));
        bt_core_init_rng(c, 391u, 0, 1, BT_CHARACTER_DEMON, BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1, 0u);
        c->particles_rng = 0;
        c->endless = 1;
        set_v3_rew(c, 1);
        bt_core_reset(c);
        c->stat_raw[BT_RW_STAT_MAX_HP] = 2000.0f;
        c->p_max_hp = 2000.0f;
        c->max_hp = 2000.0f;
        c->hp = 2000.0f;
        /* Raise anchored Phi well above 0.20 / 0.15 so terminal_phi_cap saturates at -0.20f. */
        check(bt_reward_phi(c, part) > 2.0f, "extreme K=2 test starts with large anchored Phi");
        /* Subframe 1: non-lethal acid tick (dodgeable=0, grants NO iframes) dealing 1600 dmg (-0.064),
         * then player picks up a consumable fruit at (px, py) healing back toward max_hp so subframe 2
         * lethal contact takes > 1000 dmg (raw hit sum < -0.10, clamped to rw_dmg == -0.08). */
        c->acid_dot_active = 1;
        c->acid_in_puddle = 1;
        c->acid_tick_timer = 0.0;
        c->acid_damage_per_tick = 1600.0;
        c->scalar_effect[BT_ISTR_CONSUMABLE_HEAL] = 1500.0f;
        c->con_used = 1;
        c->conalive[0] = 1;
        c->conkind[0] = 0;
        c->conx[0] = c->px; c->cony[0] = c->py;
        c->con_attr[0] = 1;
        c->con_arc[0][BT_LOOT_ARC_MON] = 1.0f;
        /* Subframe 2: lethal contact queued by placing a live enemy overlapping player on subframe 1
         * -> contact scan queues epend at end of subframe 1, contact apply kills player on subframe 2. */
        c->e_used = 1;
        bt_enemy_set_alive(c, 0, 1);
        c->ex[0] = c->px; c->ey[0] = c->py;
        c->ehx[0] = c->px; c->ehy[0] = c->py;
        c->ehp[0] = 1e6; c->emax[0] = 1e6;
        c->edmg[0] = 5000.0;
        c->e_hold_tick[0] = -1;
        c->phys.bodies[0].active = 1;
        c->phys.bodies[0].pos = bt_v2(c->px, c->py);
        c->phys.bodies[0].vel = bt_v2(0.0f, 0.0f);
        c->iframe = 0.0f;
        c->p_hurtbox_frames = 0.0f;
        c->defer_reset = 1;
        float r_ext = 0.0f, tm_ext = 0.0f;
        int f_ext = bt_step_repeat(c, BT_ACT_HOLD, g_obs, &r_ext, &tm_ext, 2);
        c->defer_reset = 0;
        check(f_ext == 2 && tm_ext == 1.0f, "extreme K=2 double-subframe hit killed player on subframe 2");
        check(c->dmg_taken > 2000.0, "extreme K=2 recorded >max_hp cumulative damage across both subframes");
        check(r_ext >= -1.0f, "extreme K=2 double-hit + death + terminal_phi_cap stays >= -1.0f (zero clamp)");
        check_near(r_ext, -0.98f, 1e-4f, "extreme K=2 worst-case death step == -0.08 - 0.70 - 0.20 == -0.98");
    }

    printf("[11] F29 v3.2 universal def/off concave potentials, Demon items/uniques/ethereal weapons & penalized_stat_mask\n");
    {
        BtState* c = &g_scratch;
        float part[BT_RW_NTERMS];
        auto set_v32_rew = [](BtState* st, int concave, int anchor) {
            st->rew.on = 1;
            st->rew.concave = (unsigned char)(concave ? 1 : 0);
            st->rew.anchor_init = (unsigned char)(anchor ? 1 : 0);
            st->rew.scale = 1.0f;
            st->rew.gamma = 0.9995f;
            st->rew.hp = 0.080f;
            st->rew.harvest = 0.055f;
            st->rew.luck = 0.028f;
            st->rew.materials = 0.022f;
            st->rew.late_wave = 12;
            st->rew.items = 0.045f;
            st->rew.pivot = 0.060f;
            st->rew.damage = 0.025f;
            st->rew.auto_role = 0.05f;
            st->rew.guide_char = BT_CHARACTER_DEMON;
            st->rew.item_w[0] = 0.048f;
            st->rew.pivot_family[0] = BT_WEAPONS[BT_WEAPON_IDX_WEAPON_PRUNER_1].family;
            st->rew.pivot_family[1] = BT_WEAPONS[BT_WEAPON_IDX_WEAPON_POTATO_THROWER_2].family;
            st->rew.pivot_family[2] = BT_WEAPONS[BT_WEAPON_IDX_WEAPON_EXCALIBUR_4].family;
        };

        // (a) concave == 0 ignores F29 defense/offense/Demon guide additions.
        memset(c, 0, sizeof(*c));
        bt_core_init_rng(c, 401u, 0, 1, BT_CHARACTER_DEMON, BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1, 0u);
        c->particles_rng = 0;
        c->endless = 1;
        set_v32_rew(c, 0, 0);
        bt_core_reset(c);
        float p_c0_before[BT_RW_NTERMS];
        float phi_c0_before = bt_reward_phi(c, p_c0_before);
        c->stat_raw[BT_RW_STAT_ARMOR] += 5.0f;
        c->stat_raw[BT_RW_STAT_DODGE] += 30.0f;
        c->stat_raw[BT_RW_STAT_SPEED] += 20.0f;
        c->stat_raw[BT_RW_STAT_LIFESTEAL] += 10.0f;
        c->stat_raw[BT_RW_STAT_HP_REGEN] += 10.0f;
        c->stat_raw[BT_RW_STAT_PERCENT_DAMAGE] += 25.0f;
        c->stat_raw[BT_RW_STAT_ATTACK_SPEED] += 25.0f;
        c->stat_raw[BT_RW_STAT_CRIT_CHANCE] += 20.0f;
        c->item_owned[BT_ITEM_IDX_COUPON] = 2;
        c->item_owned[BT_ITEM_IDX_SHARP_BULLET] = 1;
        c->wpn_id[c->wpn_count++] = BT_WEAPON_IDX_WEAPON_GHOST_AXE_1;
        c->wpn_id[c->wpn_count++] = BT_WEAPON_IDX_WEAPON_GHOST_FLINT_1;
        float p_c0_after[BT_RW_NTERMS];
        float phi_c0_after = bt_reward_phi(c, p_c0_after);
        check_near(phi_c0_after, phi_c0_before, 1e-6f, "concave == 0 leaves Phi completely unchanged by F29 stats/items/weapons");

        // (b) Demon (max_hp = 12) spending 2 Max HP on Coupon, Sharp Bullet, generic combat stats,
        //     Ghost Axe 1, and Ghost Flint 1 all yield strictly positive net Phi(s') - Phi(s) > 0.
        auto make_demon_12hp = [&]() {
            memset(c, 0, sizeof(*c));
            bt_core_init_rng(c, 402u, 0, 1, BT_CHARACTER_DEMON, BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1, 0u);
            c->particles_rng = 0;
            c->endless = 1;
            set_v32_rew(c, 1, 1);
            bt_core_reset(c);
            c->stat_raw[BT_RW_STAT_MAX_HP] = 12.0f;
            c->stat_gain[BT_RW_STAT_MAX_HP] = 1.0f;
            c->link_stat[BT_RW_STAT_MAX_HP] = 0.0f;
        };

        make_demon_12hp();
        float base_phi = bt_reward_phi(c, part);
        c->stat_raw[BT_RW_STAT_MAX_HP] -= 2.0f;
        c->item_owned[BT_ITEM_IDX_COUPON] += 1;
        check(bt_reward_phi(c, part) - base_phi > 0.0f, "Demon(12HP) -2HP + Coupon yields net dPhi > 0");

        make_demon_12hp();
        base_phi = bt_reward_phi(c, part);
        c->stat_raw[BT_RW_STAT_MAX_HP] -= 2.0f;
        c->item_owned[BT_ITEM_IDX_SHARP_BULLET] += 1;
        c->stat_raw[BT_RW_STAT_PERCENT_DAMAGE] -= 5.0f;
        check(bt_reward_phi(c, part) - base_phi > 0.0f, "Demon(12HP) -2HP + Sharp Bullet(-5% dmg) yields net dPhi > 0");

        make_demon_12hp();
        base_phi = bt_reward_phi(c, part);
        c->stat_raw[BT_RW_STAT_MAX_HP] -= 2.0f;
        c->stat_raw[BT_RW_STAT_ARMOR] += 2.0f;
        c->stat_raw[BT_RW_STAT_ATTACK_SPEED] += 10.0f;
        c->stat_raw[BT_RW_STAT_PERCENT_DAMAGE] += 10.0f;
        check(bt_reward_phi(c, part) - base_phi > 0.0f, "Demon(12HP) -2HP + (+2 Armor/+10% AS/+10% Dmg) yields net dPhi > 0");

        make_demon_12hp();
        base_phi = bt_reward_phi(c, part);
        c->stat_raw[BT_RW_STAT_MAX_HP] -= 2.0f;
        c->wpn_id[c->wpn_count++] = BT_WEAPON_IDX_WEAPON_GHOST_AXE_1;
        float phi_axe = bt_reward_phi(c, part);
        check(phi_axe - base_phi > 0.03f, "Demon(12HP) -2HP + empty-slot Ghost Axe 1 yields net dPhi > +0.03");
        // Replacing Ghost Axe 1 with Ghost Scepter 1 is strictly positive (both free swap and -2HP swap).
        c->wpn_id[c->wpn_count - 1] = BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1;
        float phi_scepter_swap = bt_reward_phi(c, part);
        check_near(phi_scepter_swap - phi_axe, 0.65f * 0.060f, 1e-6f, "Ghost Axe 1 -> Ghost Scepter 1 swap pays +0.039");
        c->stat_raw[BT_RW_STAT_MAX_HP] -= 2.0f;
        check(bt_reward_phi(c, part) - phi_axe > 0.0f, "Ghost Axe 1 -> Ghost Scepter 1 even costing -2HP yields dPhi > 0");

        make_demon_12hp();
        base_phi = bt_reward_phi(c, part);
        c->stat_raw[BT_RW_STAT_MAX_HP] -= 2.0f;
        c->wpn_id[c->wpn_count++] = BT_WEAPON_IDX_WEAPON_GHOST_FLINT_1;
        float phi_flint = bt_reward_phi(c, part);
        check(phi_flint - base_phi > 0.03f, "Demon(12HP) -2HP + empty-slot Ghost Flint 1 yields net dPhi > +0.03");
        c->wpn_id[c->wpn_count - 1] = BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1;
        check_near(bt_reward_phi(c, part) - phi_flint, 0.65f * 0.060f, 1e-6f, "Ghost Flint 1 -> Ghost Scepter 1 swap pays +0.039");

        // Post-pivot (wave >= 25 && max_hp >= 400): Ghost Axe/Flint drops to 0.50 * tier_val.
        make_demon_12hp();
        c->rew.anchor_init = 0;
        c->wave = 25;
        c->stat_raw[BT_RW_STAT_MAX_HP] = 420.0f;
        c->wpn_count = 1;
        c->wpn_id[0] = BT_WEAPON_IDX_WEAPON_GHOST_AXE_1;
        bt_reward_phi(c, part);
        check_near(part[5], 0.50f * 0.060f, 1e-6f, "post-pivot Demon Ghost Axe 1 pays 0.50 * 0.060 == 0.030");

        // (c) Demon guide item wave gates, caps, and non-trap unique pool-thinning cap (25).
        make_demon_12hp();
        c->rew.anchor_init = 0;
        c->wave = 19;
        c->item_owned[BT_ITEM_IDX_CROWN] = 5; /* cap 4 + unique(+0.012) */
        bt_reward_phi(c, part);
        check_near(part[4], 4.0f * 0.035f + 0.012f, 1e-5f, "Demon W19 Crown capped at 4 (+ unique bonus)");
        c->wave = 20;
        bt_reward_phi(c, part);
        check_near(part[4], 0.012f, 1e-5f, "Demon W20 Crown wave<20 bonus disabled (keeps unique bonus)");
        c->item_owned[BT_ITEM_IDX_CROWN] = 0;

        c->wave = 20;
        c->item_owned[BT_ITEM_IDX_PIGGY_BANK] = 3; /* cap 2 + unique(+0.012) */
        bt_reward_phi(c, part);
        check_near(part[4], 2.0f * 0.035f + 0.012f, 1e-5f, "Demon W20 Piggy Bank capped at 2 (+ unique bonus)");
        c->wave = 21;
        bt_reward_phi(c, part);
        check_near(part[4], 0.012f, 1e-5f, "Demon W21 Piggy Bank wave<=20 bonus disabled (keeps unique bonus)");
        c->item_owned[BT_ITEM_IDX_PIGGY_BANK] = 0;

        // Unique pool-thinning: excludes trap uniques (sad_tomato without sauce), caps at 25.
        c->item_owned[BT_ITEM_IDX_SAD_TOMATO] = 1;
        bt_reward_phi(c, part);
        check_near(part[4], 0.0f, 1e-6f, "Demon sad_tomato without spicy_sauce gets 0 unique bonus");
        c->item_owned[BT_ITEM_IDX_SAD_TOMATO] = 0;
        int added_uniques = 0;
        for (int idx = 0; idx < BT_NITEMS && added_uniques < 30; idx++) {
            if (BT_ITEMS[idx].max_nb == 1 && !bt_rw_is_demon_trap((unsigned short)idx, 0)) {
                int skip_guide = 0;
                for (int k = 0; k < BT_RW_NITEMS; k++) if (BT_RW_ITEM_IDX[k] == (unsigned short)idx) skip_guide = 1;
                if (idx == BT_ITEM_IDX_CROWN || idx == BT_ITEM_IDX_PIGGY_BANK ||
                    idx == BT_ITEM_IDX_RETROMATIONS_HOODIE || idx == BT_ITEM_IDX_SHARP_BULLET ||
                    idx == BT_ITEM_IDX_COMMUNITY_SUPPORT || idx == BT_ITEM_IDX_GIANT_BELT) skip_guide = 1;
                if (!skip_guide) {
                    c->item_owned[idx] = 1;
                    added_uniques++;
                }
            }
        }
        check(added_uniques == 30, "found 30 non-guide non-trap unique items");
        bt_reward_phi(c, part);
        check_near(part[4], 25.0f * 0.012f, 1e-5f, "Demon non-trap unique pool-thinning caps at 25 * 0.012 == 0.30");

        // (d) Dodge cap at 60, negative armor penalty, Bull weaponless off_score, and penalized_stat_mask gating.
        make_demon_12hp();
        c->rew.anchor_init = 0;
        c->stat_raw[BT_RW_STAT_DODGE] = 60.0f;
        bt_reward_phi(c, part);
        float p0_d60 = part[0];
        c->stat_raw[BT_RW_STAT_DODGE] = 85.0f;
        bt_reward_phi(c, part);
        check_near(part[0], p0_d60, 1e-6f, "concave def_score caps dodge at 60");
        c->stat_raw[BT_RW_STAT_ARMOR] = -5.0f;
        bt_reward_phi(c, part);
        float p0_arm_neg = part[0];
        c->stat_raw[BT_RW_STAT_ARMOR] = 0.0f;
        bt_reward_phi(c, part);
        check(part[0] > p0_arm_neg, "concave def_score penalizes negative armor");

        // Bull (starting_weapon == BT_WEAPON_NONE) benefits from off_score (percent_damage / attack_speed / crit).
        memset(c, 0, sizeof(*c));
        bt_core_init_rng(c, 403u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE, 0u);
        c->particles_rng = 0;
        c->endless = 1;
        set_v32_rew(c, 1, 0);
        bt_core_reset(c);
        bt_reward_phi(c, part);
        float bull_p6_0 = part[6];
        c->stat_raw[BT_RW_STAT_PERCENT_DAMAGE] += 20.0f;
        bt_reward_phi(c, part);
        check(part[6] > bull_p6_0, "Bull (weaponless) receives positive off_score from stat_percent_damage");

        // Pacifist (penalized bit 5 = percent_damage): percent_damage does not raise part[6].
        memset(c, 0, sizeof(*c));
        bt_core_init_rng(c, 404u, 0, 1, bt_character_id_from_name("pacifist"), BT_WEAPON_IDX_WEAPON_HAND_1, 0u);
        c->particles_rng = 0;
        c->endless = 1;
        set_v32_rew(c, 1, 0);
        bt_core_reset(c);
        bt_reward_phi(c, part);
        float pac_p6_0 = part[6];
        c->stat_raw[BT_RW_STAT_PERCENT_DAMAGE] += 50.0f;
        bt_reward_phi(c, part);
        check_near(part[6], pac_p6_0, 1e-6f, "Pacifist penalized percent_damage excluded from off_score");

        // Ghost (penalized bit 2 = armor): armor does not raise part[0].
        memset(c, 0, sizeof(*c));
        bt_core_init_rng(c, 405u, 0, 1, bt_character_id_from_name("ghost"), BT_WEAPON_IDX_WEAPON_GHOST_FLINT_1, 0u);
        c->particles_rng = 0;
        c->endless = 1;
        set_v32_rew(c, 1, 0);
        bt_core_reset(c);
        bt_reward_phi(c, part);
        float ghost_p0_0 = part[0];
        c->stat_raw[BT_RW_STAT_ARMOR] += 10.0f;
        bt_reward_phi(c, part);
        check_near(part[0], ghost_p0_0, 1e-6f, "Ghost penalized armor excluded from def_score");

        // Chunky (penalized bits 1=regen, 3=speed, 4=dodge, 17=lifesteal): excluded from def_score.
        memset(c, 0, sizeof(*c));
        bt_core_init_rng(c, 406u, 0, 1, bt_character_id_from_name("chunky"), BT_WEAPON_IDX_WEAPON_PRUNER_1, 0u);
        c->particles_rng = 0;
        c->endless = 1;
        set_v32_rew(c, 1, 0);
        bt_core_reset(c);
        bt_reward_phi(c, part);
        float chunky_p0_0 = part[0];
        c->stat_raw[BT_RW_STAT_DODGE] += 30.0f;
        c->stat_raw[BT_RW_STAT_SPEED] += 20.0f;
        c->stat_raw[BT_RW_STAT_HP_REGEN] += 15.0f;
        c->stat_raw[BT_RW_STAT_LIFESTEAL] += 15.0f;
        bt_reward_phi(c, part);
        check_near(part[0], chunky_p0_0, 1e-6f, "Chunky penalized dodge/speed/regen/lifesteal excluded from def_score");

        // Lucky (penalized bit 15 = attack_speed): attack_speed excluded from off_score.
        memset(c, 0, sizeof(*c));
        bt_core_init_rng(c, 407u, 0, 1, bt_character_id_from_name("lucky"), BT_WEAPON_IDX_WEAPON_SLINGSHOT_1, 0u);
        c->particles_rng = 0;
        c->endless = 1;
        set_v32_rew(c, 1, 0);
        bt_core_reset(c);
        bt_reward_phi(c, part);
        float lucky_p6_0 = part[6];
        c->stat_raw[BT_RW_STAT_ATTACK_SPEED] += 40.0f;
        bt_reward_phi(c, part);
        check_near(part[6], lucky_p6_0, 1e-6f, "Lucky penalized attack_speed excluded from off_score");
    }

    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0;
}
