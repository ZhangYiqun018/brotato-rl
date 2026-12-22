#include "../ocean/brotato/brotato_core.h"
#include <cassert>
#include <cmath>
#include <cstdio>

static BtState run;
static float obs[BT_OBS_SIZE];

static double factor(int wave) {
    // run_data.gd:1396-1403
    long long n = wave - 20;
    return (n * (n + 1) / 2) / 100.0 * (2.0 + (wave - 35) * 0.2);
}

static void play(int wave) {
    bt_core_init(&run, 73, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    run.difficulty = 6;
    run.start_wave = wave;
    run.endless = 1;
    bt_core_reset(&run);
    assert(run.wave == wave && run.ep_start_wave == wave);
    assert(bt_endless_factor(wave) == factor(wave));

    // run_data.gd:1126-1174,1406-1418, main.gd:1243-1245
    int base = wave / 10 * 10;
    for (int ended = 10; ended < wave; ended += 10) {
        run.wave = ended;
        bt_schedule_elites_endless(&run, ended + 10, 0.0f);
        assert(!run.oe_overflow);
    }
    bt_enter_wave(&run, wave);
    assert(!run.group_overflow && !run.pend_overflow);
    assert(run.oe_n == 6);
    int extras = (int)std::ceil((wave - 20.0) / 10.0);
    int bosses = base == wave ? 2 + extras : 0;
    for (int i = 0; i < run.oe_n; ++i) {
        int lo = base - (base == wave ? 10 : 0) + (i / 3) * 10 + 1 + (i % 3) * 3;
        int w = run.oe_wave[i];
        assert(w == lo || w == lo + 1);
        assert(run.oe_type[i] == 0 && run.oe_fired[i] == (w == wave));
        assert(!bt_nm_has(run.nm_fog_mask, run.nm_origin, w));
        if (w == wave) bosses += 1 + extras;
    }
    assert(run.n_pend_boss == bosses);
    int kinds[100];
    assert(bt_elite_endless_extras(&run, kinds, BT_ELITE_GROUP_MAX) == extras);

    // zone_service.gd:141-156,175-196
    int groups = (int)((wave / 10.0) * 2);
    int bonus = (int)(groups / 5.0);
    int n = 0;
    for (int i = 0; i < run.n_live_groups; ++i) {
        if (!run.lg_dynamic[i]) continue;
        assert(run.lg_timing[i] == (int)(n * (50.0 / groups) + 1));
        assert(run.lg_minn[i] == 1 + bonus);
        assert(run.lg_maxn[i] == 1 + 2 * bonus || run.lg_maxn[i] == 2 + 2 * bonus);
        ++n;
    }
    assert(n == groups);
    run.invulnerable = 1;
    run.ticks = 3600000;
    run.kills = 65535;
    for (int i = 0; i < 90; ++i) {
        float reward, terminal;
        bt_core_step(&run, 0, obs, &reward, &terminal);
        assert(!terminal && run.wave == wave);
    }
    assert(run.ticks == 3600090 && run.tick_in_wave == 90 && run.kills >= 65535);
    assert(obs[65] == (float)(wave / 20.0));
    assert(obs[BT_OBS_SIZE - BT_OBS_TARGET + 2] == (float)(factor(wave) / (1.0 + factor(wave))));
    assert(obs[BT_OBS_SIZE - BT_OBS_TARGET + 3] == (float)(wave / 50.0));
    if (wave != 1000 && wave != 200) return;
    // zone_service.gd:141-148, entity_spawner.gd:161-174
    assert(run.wave_max_enemies == 144);
    int peak_elites = 0, peak_bosses = 0;
    for (int i = 90; i < 60 * 60; ++i) {
        float reward, terminal;
        bt_core_step(&run, 0, obs, &reward, &terminal);
        assert(!terminal && run.wave == wave);
        assert(!run.pend_drop_enemy && !run.pend_drop_summons && !run.pr_dropped);
        int elite = 0, boss = 0;
        for (int j = 0; j < run.e_used; j++) {
            if (!run.ealive[j]) continue;
            elite += run.eelite[j] == 1;
            boss += run.eelite[j] == 2;
        }
        if (elite > peak_elites) peak_elites = elite;
        if (boss > peak_bosses) peak_bosses = boss;
        if (wave == 200) assert(!run.entity_truncations && !run.elite_slot_warnings);
    }
    // run_data.gd:1406-1418, entity_spawner.gd:438-450
    assert(peak_bosses == 2 && peak_elites == (wave == 200 ? 18 : 98));
    assert(!run.elite_slot_warnings);
}

static void pending_order() {
    bt_core_init(&run, 73, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    run.time_left = run.wave_duration = 60;
    run.n_pend_enemy = run.n_pend_summons = 0;
    run.eevo[0] = BT_EVO_MUTANT;
    for (int i = 1; i <= 70000; ++i) bt_queue_enemy(&run, 0, (float)i, 0);
    for (int i = 1; i <= 6000; ++i) bt_queue_summon_src(&run, 0, (float)i, 0, 0, -1);
    assert(!run.pend_overflow);
    assert(run.enemy_queue_wraps == 70000 - BT_PEND_ENEMY_SLOTS);
    assert(run.summon_queue_wraps == 6000 - BT_PEND_SUMMON_SLOTS);
    // entity_spawner.gd:21-22,124-151,283
    for (int i = 0; i < 60 * 60 / 3; ++i) {
        run.n_births = 0;
        bt_spawn_poll(&run);
        assert(run.n_births == 3);
        assert(run.births[0].x == 6000 - i && run.births[0].evo == BT_EVO_MUTANT);
        assert(run.births[1].x == 70000 - 2 * i && run.births[2].x == 69999 - 2 * i);
    }
    assert(run.n_pend_enemy == 67600 && run.n_pend_summons == 4800);
    bt_enter_wave(&run, 1);
    assert(run.n_pend_enemy == 0 && run.n_pend_summons == 0);
    run.time_left = run.wave_duration = 90;
    for (int i = 0; i <= BT_PEND_SUMMON_SLOTS; ++i) bt_queue_summon(&run, 0, 0, 0);
    assert(run.pend_overflow && run.pend_drop_summons == 1);
    run.time_left = 60;
    bt_queue_summon_src(&run, 0, 5, 7, 0, 3);
    run.n_births = 0;
    bt_spawn_poll(&run);
    assert(run.births[0].x == 5 && run.births[0].charmed_by == 3);
}

static void economy() {
    // item_service.gd:1090-1104, difficulty_6_effect_9.tres:9
    long long price = (long long)((200.0 + 1000 + 200 * 1000 * (1.1 / 10)) * (1 + factor(1000) / 5));
    assert(price > 2147483647 && bt_economy_value(&run, 1000, 200, 1, 0, 0) == price);
    long long delta = (long long)(400 * std::sqrt(1.0 + factor(1000)));
    assert(bt_reroll_cost(1000, 6000) == 750 + 6001 * delta);
    run.materials = price;
    bt_wshop_pay(&run, price - 1);
    assert(run.materials == 1);
    // run_data.gd:1376-1393
    run.level = 50000;
    run.xp_need = bt_xp_needed_pct(run.character, run.level);
    assert(run.xp_need == 50004LL * 50004);
    run.xp = run.xp_need - 2;
    bt_progress_add_xp(&run, 1);
    assert(run.level == 50000 && run.xp == run.xp_need - 1);
    bt_progress_add_xp(&run, 1);
    assert(run.level == 50001 && run.xp == 0);
}

static void counters() {
    bt_core_init(&run, 101, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    run.difficulty = 6;
    run.wave = 990;
    run.scalar_effect[BT_ISTR_MORE_HORDE] = 1;
    bt_schedule_elites_endless(&run, 1000, 0.0f);
    // run_data.gd:1189-1226
    assert(run.oe_n == 5);
    int hordes = 0;
    for (int i = 0; i < run.oe_n; ++i) {
        assert(run.oe_wave[i] > 1000 && run.oe_wave[i] < 1010);
        assert(i == 0 || run.oe_wave[i] > run.oe_wave[i - 1]);
        hordes += run.oe_type[i];
    }
    assert(hordes == 2);
    // chainsaw_4_effect_0.tres:18, enemy.gd:92,414-419
    unsigned short row = bt_weapon_effect_row(BT_WEAPON_IDX_WEAPON_CHAINSAW_4, 0);
    run.ehp[0] = 1234567890123.0;
    for (int category = 0; category <= 2; ++category) {
        run.eelite[0] = category;
        double multiplier = 20.0 / (category ? 1000.0 : 100.0);
        long long bonus = (long long)(run.ehp[0] * multiplier / (factor(990) * 0.2));
        assert(bt_wfx_current_health_damage(&run, 0, &row, 1) == bonus);
    }
    run.item_owned[BT_ITEM_IDX_BAIT] = 65535;
    bt_apply_item(&run, BT_ITEM_IDX_BAIT);
    assert(run.item_owned[BT_ITEM_IDX_BAIT] == 65536);
    bt_spawn_material(&run, 0, 0, 65536);
    assert(run.matval[0] == 65536);
    run.pr_cre_next = run.wproj.cre_next = 65535;
    int shot = bt_spawn_projectile(&run, 0, 0, 0, 1, 16777217, BT_SHAPE_CIRCLE, 1, 0, 0, 0, 0);
    assert(shot >= 0 && run.prdmg[shot] == 16777217);
    bt_player_hitq_enqueue(&run, shot);
    assert(run.hitq.pa_cre[0] == 65536);
    BtWProjArgs args = {};
    args.speed = 600;
    args.max_range = 1000;
    int player_shot = bt_wproj_spawn(&run, args);
    assert(player_shot >= 0);
    bt_wproj_enqueue_hit(&run, player_shot, 0);
    assert(run.hitq.a_cre[0] == 65536);
}

int main() {
    const int waves[] = {200, 254, 255, 256, 300, 500, 661, 999, 1000};
    for (int wave : waves) play(wave);
    economy();
    pending_order();
    counters();
    std::puts("PASS");
}
