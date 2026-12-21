#include "../ocean/brotato/brotato_core.h"

#include <stdio.h>

static int failures = 0;
static int checks = 0;

static void check(int ok, const char* message) {
    checks++;
    if (!ok) { failures++; printf("  FAIL: %s\n", message); }
}

static int loot_kind(int zone) {
    BT_CONST_PTR(BtSpawnGroup) g = &BT_GROUPS[BT_ZONE_LOOT_GROUPS[zone][0]];
    return (int)BT_ZONE_UNIT(g->zone, g->unit_first)->index;
}

static int scheduled_hordes(const BtState* s) {
    int n = 0;
    for (int i = 0; i < BT_ELITE_EVENTS; i++)
        if (s->elite_wave[i] != 0 && s->elite_type[i] == 1) n++;
    return n;
}

int main() {
    BtState base;
    BtState effect;

    printf("[1] extra_loot_aliens persists and combines with next-wave loot groups (wave_manager.gd:58-70)\n");
    bt_core_init(&base, 1001u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    base.n_exg_active = 0;
    base.scalar_effect[BT_ISTR_EXTRA_LOOT_ALIENS] = 0.0f;
    base.scalar_effect[BT_ISTR_EXTRA_LOOT_ALIENS_NEXT_WAVE] = 0.0f;
    bt_build_live_groups(&base);
    int plain = 0;
    for (int i = 0; i < base.n_live_groups; i++)
        if (base.live_group[i] == BT_ZONE_LOOT_GROUPS[0][0]) plain++;
    bt_core_init(&effect, 1001u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    effect.n_exg_active = 0;
    effect.scalar_effect[BT_ISTR_EXTRA_LOOT_ALIENS] = 2.0f;
    effect.scalar_effect[BT_ISTR_EXTRA_LOOT_ALIENS_NEXT_WAVE] = 1.0f;
    bt_build_live_groups(&effect);
    int boosted = 0;
    for (int i = 0; i < effect.n_live_groups; i++)
        if (effect.live_group[i] == BT_ZONE_LOOT_GROUPS[0][0]) boosted++;
    check(boosted == plain + 3, "persistent and next-wave values each append one loot-group copy per value");
    check(effect.scalar_effect[BT_ISTR_EXTRA_LOOT_ALIENS] == 2.0f,
          "persistent extra_loot_aliens remains armed after wave construction");
    check(effect.scalar_effect[BT_ISTR_EXTRA_LOOT_ALIENS_NEXT_WAVE] == 0.0f,
          "next-wave extra loot is cleared after wave construction");

    printf("[2] stronger_loot_aliens_on_kill raises loot-alien HP by 8 per prior kill (enemy.gd:75-78)\n");
    bt_core_init(&base, 1002u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    base.wave = 13;
    int lk = loot_kind(0);
    bt_spawn_kind(&base, lk, 400.0f, 400.0f);
    float plain_hp = 0.0f;
    for (int i = 0; i < BT_MAX; i++) if (base.ealive[i] && base.ekind[i] == lk) plain_hp = base.emax[i];
    bt_core_init(&effect, 1002u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    effect.wave = 13;
    effect.scalar_effect[BT_ISTR_STRONGER_LOOT_ALIENS_ON_KILL] = 8.0f;
    effect.loot_aliens_killed_this_run = 2;
    bt_spawn_kind(&effect, lk, 400.0f, 400.0f);
    float boosted_hp = 0.0f;
    for (int i = 0; i < BT_MAX; i++) if (effect.ealive[i] && effect.ekind[i] == lk) boosted_hp = effect.emax[i];
    check(boosted_hp == plain_hp + 16.0f, "loot alien HP includes 8 * loot_aliens_killed_this_run");
    check(effect.loot_aliens_killed_this_run == 2, "no-effect comparison state remains unchanged");

    printf("[3] stronger_elites_on_kill raises elite HP and damage by 15 per elite or boss kill (boss.gd:38-42)\n");
    bt_core_init(&base, 1003u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    base.wave = 13;
    unsigned short ek = BT_ZONE_ELITES[0][0];
    bt_spawn_kind(&base, ek, 400.0f, 400.0f);
    float elite_hp = 0.0f, elite_damage = 0.0f;
    for (int i = 0; i < BT_MAX; i++) if (base.ealive[i] && base.ekind[i] == ek) {
        elite_hp = base.emax[i]; elite_damage = base.edmg[i];
    }
    bt_core_init(&effect, 1003u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    effect.wave = 13;
    effect.scalar_effect[BT_ISTR_STRONGER_ELITES_ON_KILL] = 15.0f;
    effect.elites_killed_this_run = 2;
    effect.bosses_killed_this_run = 1;
    bt_spawn_kind(&effect, ek, 400.0f, 400.0f);
    float elite_hp_boost = 0.0f, elite_damage_boost = 0.0f;
    for (int i = 0; i < BT_MAX; i++) if (effect.ealive[i] && effect.ekind[i] == ek) {
        elite_hp_boost = effect.emax[i]; elite_damage_boost = effect.edmg[i];
    }
    check(elite_hp_boost == elite_hp + 45.0f, "elite HP includes 15 * (elites + bosses) killed");
    check(elite_damage_boost == elite_damage + 22.5f, "elite damage includes half the elite HP bonus");
    int elite_slot = -1;
    for (int i = 0; i < BT_MAX; i++) if (effect.ealive[i] && effect.ekind[i] == ek) elite_slot = i;
    bt_credit_kill(&effect, elite_slot, 1);
    check(effect.elites_killed_this_run == 3,
          "player kill increments the elite count used by the next elite spawn");

    printf("[4] more_horde adds one wave in 9-10 and two in the following nine-wave window (run_data.gd:1189-1194)\n");
    bt_core_init(&base, 1004u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    bt_schedule_elites(&base);
    int plain_hordes = scheduled_hordes(&base);
    bt_core_init(&effect, 1004u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    effect.scalar_effect[BT_ISTR_MORE_HORDE] = 1.0f;
    bt_schedule_elites(&effect);
    check(scheduled_hordes(&effect) == plain_hordes + 3,
          "more_horde adds three free horde events");
    check(scheduled_hordes(&base) == plain_hordes, "without more_horde the schedule is unchanged");

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
