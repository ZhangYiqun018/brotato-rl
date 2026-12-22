/* brotato_enemy_evolution.h -- DLC 2 evolved enemies for the shared Brotato core.
 *
 * OWNERSHIP
 *   The per-enemy evolution decision on spawn (TeamEvolution and the
 *   enemy_respawned handler), the meca / mutant boost, the camp's attack
 *   variant becoming current, the evolved gold modifier and the lethal-hit
 *   payouts of the meca / mutant enemy behaviours.  The generated block comes
 *   from extract_enemy_evolution.py; the attack variant rows live in
 *   brotato_attacks.h (BT_ATTACK_EVO_ROWS, from extract_gameplay.py).
 *
 * SOURCE (recovered single-pack v1.2)
 *   global/team_evolution.gd:26-88       chance, elite_chance, camp weights,
 *                                        magnitudes, draw_is_meca
 *   effect_behaviors/scenes/evolution_scene_effect_behavior.gd
 *     :36-56    _evolution_enemy: boost, can_be_boosted = false, the camp
 *               flags, the enemy behaviour, _attack_behavior.reset()
 *     :60-91    the boost arguments and their curves
 *     :106-146  _on_EntitySpawner_enemy_respawned, after the curse handler
 *               (effect_behavior_service.tscn orders curse, evolution)
 *   effect_behaviors/enemies/meca_enemy_effect_behavior.gd,
 *   mutant_enemy_effect_behavior.gd     gold modifier, on_taken_damage payouts
 *   global/spawn_request.gd:25-31 + entity_spawner.gd:428-432
 *               a spawner's camp passes to the children it requests
 *   singletons/utils.gd:460-462 get_evolution_factor(value, 100, 50)
 *
 * Single player: TeamEvolution's sums and divisions collapse to the one
 * player's values, and get_player_effect(stat_evolution) is the permanent
 * effect value, stat_raw[BT_STAT_EVOLUTION].
 */
#pragma once

#include "brotato_state.h"

/* ===================== BEGIN GENERATED =====================
 * extract_enemy_evolution.py -- DO NOT EDIT below; regenerate with
 *   python3 ocean/brotato/extract_enemy_evolution.py \
 *       --game-root <recovered> --write <this file>
 * =========================================================== */

/* evolution_scene_effect_behavior.gd:4-24 boost exports and constants,
 * the meca/mutant enemy behaviours' gold modifiers and
 * team_evolution.gd ELITE_CHANCE_MULTIPLIER. */
#define BT_EVO_HP_BOOST_MECA 50
#define BT_EVO_HP_BOOST_PER_EVOLUTION_MECA 2
#define BT_EVO_DAMAGE_BOOST_MECA_MIN 25
#define BT_EVO_DAMAGE_BOOST_MECA_MAX 50
#define BT_EVO_SPEED_BOOST_MECA_MIN 5
#define BT_EVO_SPEED_BOOST_MECA_MAX 25
#define BT_EVO_HP_BOOST_MUTANT 25
#define BT_EVO_HP_BOOST_PER_EVOLUTION_MUTANT 2.4f
#define BT_EVO_DAMAGE_BOOST_MUTANT_MIN 15
#define BT_EVO_DAMAGE_BOOST_MUTANT_MAX 80
#define BT_EVO_SPEED_BOOST_MUTANT_MIN 5
#define BT_EVO_SPEED_BOOST_MUTANT_MAX 25
#define BT_EVO_THRESHOLD_BOSS 30
#define BT_EVO_MAX_EVO_HP_BOOST 300
#define BT_EVO_MAX_EVO_FOR_BOOST 100.0f
#define BT_EVO_MAX_EVO_FOR_MUTANT_DAMAGE_BOOST 150.0f
#define BT_EVO_MECA_BONUS_GOLD 0.33f
#define BT_EVO_MUTANT_BONUS_GOLD 0.33f
#define BT_EVO_ELITE_CHANCE_MULT 4.0f

/* dlc_2_data.gd exports as the shipped dlc_2_data.tres sets them, and
 * item_service.gd EVOLUTION_CAMP_LOCK_THRESHOLD. */
#define BT_DLC2_BASE_ITEM_MECA_CHANCE 0.0f
#define BT_DLC2_MAX_MECA_ITEM_CHANCE 0.81f
#define BT_DLC2_MECA_ITEM_CHANCE_SCALE 70.0f
#define BT_DLC2_DISMANTLE_BASE_PRICE 11.0f
#define BT_DLC2_EVOLUTION_FRUIT_BASE_CHANCE 0.02f
#define BT_DLC2_MUTATION_FRUIT_CHANCE 0.04f
#define BT_DLC2_MECA_PARTS_CHANCE 0.025f
#define BT_DLC2_MUTATION_FRUIT_PITY_SCALE 20.0f
#define BT_DLC2_MUTATION_FRUIT_CHANCE_DECREASE 0.01f
#define BT_DLC2_MUTATION_FRUIT_CHANCE_DECREASE_EVERY_X_WAVES 10.0f
#define BT_DLC2_MUTATION_FRUIT_MIN_CHANCE 0.01f
#define BT_DLC2_MUTATION_FRUIT_MIN_ITEMS 3.0f
#define BT_DLC2_EVOLUTION_DROP_DIMINISHING 0.5f
#define BT_EVO_CAMP_LOCK_THRESHOLD 2.0f
/* pickup_sounds sizes (consumable.gd:9 get_rand_element). */
#define BT_EVO_SOUNDS_MECA_CONSUMABLE_FRUIT 3u
#define BT_EVO_SOUNDS_MUTANT_CONSUMABLE_FRUIT 3u
#define BT_EVO_SOUNDS_MUTATION_CONSUMABLE_FRUIT 1u
#define BT_EVO_SOUNDS_MECA_PARTS_CONSUMABLE 1u
/* the consumables' effect values (stat_evolution / meca_parts). */
#define BT_EVO_VALUE_MECA_FRUIT 1
#define BT_EVO_VALUE_MUTANT_FRUIT -1
#define BT_EVO_VALUE_MECA_PARTS 2

/* The scene's _is_meca / _is_mutant exports: 0 none, 1 meca, 2 mutant. */
BT_TABLE unsigned char BT_KIND_EVO_SCENE[BT_NKINDS] = {
    0u,  /* anemone */
    0u,  /* anglerfish */
    0u,  /* bloated_pufferfish */
    0u,  /* blobfish */
    0u,  /* brainy_squid */
    0u,  /* clam */
    0u,  /* colossal_squid */
    0u,  /* cool_walrus */
    0u,  /* crab */
    0u,  /* diplocaulus */
    0u,  /* dragonfish */
    0u,  /* evil_mob_swimmer */
    0u,  /* firemane_anemone */
    0u,  /* goblin_shark */
    0u,  /* hermit */
    0u,  /* infected_blobfish */
    0u,  /* iron_lung */
    0u,  /* lobster */
    0u,  /* looting_pig */
    0u,  /* mad_dragonfish */
    0u,  /* narwhal */
    0u,  /* plankton */
    0u,  /* pufferfish */
    0u,  /* scaled_goblin_shark */
    0u,  /* scaled_stargazer */
    0u,  /* sea_pig */
    0u,  /* shielded_diplocaulus */
    0u,  /* shrimp */
    0u,  /* spiky_lung */
    0u,  /* stargazer */
    0u,  /* stonefish */
    0u,  /* vampire_squid */
    0u,  /* viperfish */
    0u,  /* walrus */
    0u,  /* baby_alien */
    0u,  /* bloated_spawner */
    0u,  /* bruiser */
    0u,  /* buffer */
    0u,  /* charger */
    0u,  /* chaser */
    0u,  /* corrupted_buffer */
    0u,  /* dire_junkie */
    0u,  /* evil_mob */
    0u,  /* fin_alien */
    0u,  /* fly */
    0u,  /* healer */
    0u,  /* helmet_alien */
    0u,  /* horned_bruiser */
    0u,  /* horned_charger */
    0u,  /* horned_fly */
    0u,  /* horned_spitter */
    0u,  /* infected_slasher_egg */
    0u,  /* junkie */
    0u,  /* lamprey */
    0u,  /* looter */
    0u,  /* mad_slasher */
    0u,  /* pursuer */
    0u,  /* slasher */
    0u,  /* slasher_egg */
    0u,  /* spawner */
    0u,  /* spitter */
    0u,  /* tentacle */
    0u,  /* alamosaurus */
    0u,  /* ankylosaurus */
    0u,  /* baby_pterosaur */
    0u,  /* baby_trex */
    0u,  /* baby_triceratops */
    0u,  /* carnivorus_plant_mother */
    0u,  /* carnivorus_plant */
    0u,  /* dilophosaurus */
    0u,  /* dimetrodon */
    0u,  /* dino_egg */
    0u,  /* enigmacursor */
    0u,  /* evil_mob_jungle */
    0u,  /* gallimimus */
    0u,  /* giant_dragonfly */
    0u,  /* graciliceratops */
    0u,  /* harpymimus_looter */
    0u,  /* hesperosaurus */
    0u,  /* iguanodon */
    0u,  /* lystrosaurus */
    0u,  /* oviraptor */
    0u,  /* pachycephalosaurus */
    0u,  /* pachyrhinosaurus */
    0u,  /* parasaurolorus */
    0u,  /* pterosaur */
    0u,  /* pyroraptor */
    0u,  /* stegosaurus */
    0u,  /* stintaosaurus */
    0u,  /* triceratops */
    0u,  /* velociraptor */
    0u,  /* brachiosaurus_foot */
    0u,  /* bat */
    0u,  /* giant */
    0u,  /* giant_isopod */
    0u,  /* impaled_worm */
    0u,  /* jellyfish */
    0u,  /* megalodon */
    0u,  /* prisoner */
    0u,  /* spider_crab */
    0u,  /* turtle */
    0u,  /* butcher */
    0u,  /* colossus */
    0u,  /* croc */
    0u,  /* gargoyle */
    0u,  /* mantis */
    0u,  /* mom */
    0u,  /* monk */
    0u,  /* rhino */
    1u,  /* baryonyx_meca */
    0u,  /* baryonyx_neutral */
    1u,  /* carnotaurus_meca */
    0u,  /* carnotaurus_neutral */
    0u,  /* diplodocus */
    2u,  /* diplodocus_mutant */
    2u,  /* quetzalcoatlus */
    0u,  /* silesaurus */
    1u,  /* silesaurus_meca */
    2u,  /* silesaurus_mutant */
    1u,  /* spinosaurus */
    2u,  /* spinosaurus_mutant */
    0u,  /* therizinosaurus */
    0u,  /* dead_whale */
    0u,  /* eel */
    0u,  /* invoker */
    0u,  /* predator */
    0u,  /* brachiosaurus */
    0u,  /* tyranosaurus */
};

/* evolution_scene_effect_behavior.gd:107 the loot-alien return: 0 = never
 * evolves and draws nothing. */
BT_TABLE unsigned char BT_KIND_EVO_ROLLS[BT_NKINDS] = {
    1u,  /* anemone */
    1u,  /* anglerfish */
    1u,  /* bloated_pufferfish */
    1u,  /* blobfish */
    1u,  /* brainy_squid */
    1u,  /* clam */
    1u,  /* colossal_squid */
    1u,  /* cool_walrus */
    1u,  /* crab */
    1u,  /* diplocaulus */
    1u,  /* dragonfish */
    0u,  /* evil_mob_swimmer */
    1u,  /* firemane_anemone */
    1u,  /* goblin_shark */
    1u,  /* hermit */
    1u,  /* infected_blobfish */
    1u,  /* iron_lung */
    1u,  /* lobster */
    0u,  /* looting_pig */
    1u,  /* mad_dragonfish */
    1u,  /* narwhal */
    1u,  /* plankton */
    1u,  /* pufferfish */
    1u,  /* scaled_goblin_shark */
    1u,  /* scaled_stargazer */
    1u,  /* sea_pig */
    1u,  /* shielded_diplocaulus */
    1u,  /* shrimp */
    1u,  /* spiky_lung */
    1u,  /* stargazer */
    1u,  /* stonefish */
    1u,  /* vampire_squid */
    1u,  /* viperfish */
    1u,  /* walrus */
    1u,  /* baby_alien */
    1u,  /* bloated_spawner */
    1u,  /* bruiser */
    1u,  /* buffer */
    1u,  /* charger */
    1u,  /* chaser */
    1u,  /* corrupted_buffer */
    1u,  /* dire_junkie */
    0u,  /* evil_mob */
    1u,  /* fin_alien */
    1u,  /* fly */
    1u,  /* healer */
    1u,  /* helmet_alien */
    1u,  /* horned_bruiser */
    1u,  /* horned_charger */
    1u,  /* horned_fly */
    1u,  /* horned_spitter */
    1u,  /* infected_slasher_egg */
    1u,  /* junkie */
    1u,  /* lamprey */
    0u,  /* looter */
    1u,  /* mad_slasher */
    1u,  /* pursuer */
    1u,  /* slasher */
    1u,  /* slasher_egg */
    1u,  /* spawner */
    1u,  /* spitter */
    1u,  /* tentacle */
    1u,  /* alamosaurus */
    1u,  /* ankylosaurus */
    1u,  /* baby_pterosaur */
    1u,  /* baby_trex */
    1u,  /* baby_triceratops */
    1u,  /* carnivorus_plant_mother */
    1u,  /* carnivorus_plant */
    1u,  /* dilophosaurus */
    1u,  /* dimetrodon */
    1u,  /* dino_egg */
    1u,  /* enigmacursor */
    0u,  /* evil_mob_jungle */
    1u,  /* gallimimus */
    1u,  /* giant_dragonfly */
    1u,  /* graciliceratops */
    0u,  /* harpymimus_looter */
    1u,  /* hesperosaurus */
    1u,  /* iguanodon */
    1u,  /* lystrosaurus */
    1u,  /* oviraptor */
    1u,  /* pachycephalosaurus */
    1u,  /* pachyrhinosaurus */
    1u,  /* parasaurolorus */
    1u,  /* pterosaur */
    1u,  /* pyroraptor */
    1u,  /* stegosaurus */
    1u,  /* stintaosaurus */
    1u,  /* triceratops */
    1u,  /* velociraptor */
    1u,  /* brachiosaurus_foot */
    1u,  /* bat */
    1u,  /* giant */
    1u,  /* giant_isopod */
    1u,  /* impaled_worm */
    1u,  /* jellyfish */
    1u,  /* megalodon */
    1u,  /* prisoner */
    1u,  /* spider_crab */
    1u,  /* turtle */
    1u,  /* butcher */
    1u,  /* colossus */
    1u,  /* croc */
    1u,  /* gargoyle */
    1u,  /* mantis */
    1u,  /* mom */
    1u,  /* monk */
    1u,  /* rhino */
    1u,  /* baryonyx_meca */
    1u,  /* baryonyx_neutral */
    1u,  /* carnotaurus_meca */
    1u,  /* carnotaurus_neutral */
    1u,  /* diplodocus */
    1u,  /* diplodocus_mutant */
    1u,  /* quetzalcoatlus */
    1u,  /* silesaurus */
    1u,  /* silesaurus_meca */
    1u,  /* silesaurus_mutant */
    1u,  /* spinosaurus */
    1u,  /* spinosaurus_mutant */
    1u,  /* therizinosaurus */
    1u,  /* dead_whale */
    1u,  /* eel */
    1u,  /* invoker */
    1u,  /* predator */
    1u,  /* brachiosaurus */
    1u,  /* tyranosaurus */
};

/* ankylosaurus.gd:18-30: a mutant one keeps one acid puddle at its feet. */
BT_TABLE unsigned char BT_KIND_ACID_TRAIL[BT_NKINDS] = {
    0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u
};

/* zone_service.gd:343-346 has_evolved_elites, per zone id. */
#define BT_EVO_NZONES 3
BT_TABLE unsigned char BT_ZONE_EVO_ELITES[BT_EVO_NZONES] = { 0u, 0u, 1u };

/* dlc_2_data.gd meca stats: MecaStatCategory order, each category's core
 * stat ids in BT_MECA_STATS[first..first+count), and get_meca_stat_value
 * per BT_MECA_STATS entry and rank 1..MECA_STAT_MAX_RANK. */
#define BT_MECA_STAT_MAX_RANK 8
#define BT_MECA_DAMAGE_PER_POWER 0.03
#define BT_MECA_CRIT_PER_POWER 0.02
#define BT_MECA_NCATS 4
#define BT_MECA_NSTATS 16
#define BT_MECA_CAT_DEFENSE 0
#define BT_MECA_CAT_SUPPORT 1
#define BT_MECA_CAT_DAMAGE 2
#define BT_MECA_CAT_BUILD_DAMAGE 3
BT_TABLE unsigned char BT_MECA_CAT_FIRST[BT_MECA_NCATS] = { 0u, 5u, 9u, 12u };
BT_TABLE unsigned char BT_MECA_CAT_COUNT[BT_MECA_NCATS] = { 5u, 4u, 3u, 4u };
BT_TABLE unsigned char BT_MECA_STATS[BT_MECA_NSTATS] = { 0u, 2u, 4u, 1u, 17u, 3u, 18u, 10u, 12u, 5u, 15u, 9u, 6u, 7u, 16u, 8u };
/* The evolution puddles (entities/gpe acid_puddle and petrol_puddle,
 * gpe_spawner.gd): index 0 acid, 1 petrol. */
#define BT_PUDDLE_CHARGE_PERIOD 30
#define BT_ACID_DAMAGE_PER_TICK 1.0f
#define BT_ACID_DAMAGE_PER_WAVE 0.12f
#define BT_ACID_TICK_INTERVAL 1.0f
#define BT_ACID_DOT_AFTER_EXIT 0.0f
BT_TABLE int BT_PUDDLE_MAX[2] = { 40, 40 };
BT_TABLE int BT_PUDDLE_SPRITES[2] = { 3, 3 };
BT_TABLE float BT_PUDDLE_LIFETIME[2] = { 5.0f, 5.0f };
BT_TABLE float BT_PUDDLE_SPAWN_DUR[2] = { 0.3f, 0.3f };
BT_TABLE float BT_PUDDLE_DESPAWN_DUR[2] = { 0.5f, 0.5f };
BT_TABLE float BT_PUDDLE_RADIUS[2] = { 40.0f, 30.0f };
BT_TABLE float BT_PUDDLE_BASE_SX[2] = { 1.0f, 1.0f };
BT_TABLE float BT_PUDDLE_BASE_SY[2] = { 0.7f, 0.7f };
BT_TABLE float BT_PUDDLE_NORMAL[2] = { 2.0f, 3.0f };
BT_TABLE float BT_PUDDLE_SMALL[2] = { 1.0f, 1.5f };

BT_TABLE short BT_MECA_STAT_VALUE[BT_MECA_NSTATS][BT_MECA_STAT_MAX_RANK] = {
    { 3, 4, 6, 7, 8, 9, 11, 12 },  /* stat_max_hp */
    { 1, 1, 2, 2, 3, 3, 4, 4 },  /* stat_armor */
    { 3, 4, 6, 7, 8, 9, 11, 12 },  /* stat_dodge */
    { 2, 2, 3, 3, 4, 4, 5, 5 },  /* stat_hp_regeneration */
    { 1, 1, 2, 2, 3, 3, 4, 4 },  /* stat_lifesteal */
    { 3, 4, 6, 7, 8, 9, 11, 12 },  /* stat_speed */
    { 15, 21, 28, 34, 41, 47, 54, 60 },  /* stat_range */
    { 5, 7, 9, 11, 14, 16, 18, 20 },  /* stat_luck */
    { 5, 6, 8, 9, 9, 10, 11, 12 },  /* stat_harvesting */
    { 5, 6, 8, 9, 11, 13, 14, 16 },  /* stat_percent_damage */
    { 5, 7, 9, 11, 14, 16, 18, 20 },  /* stat_attack_speed */
    { 3, 4, 5, 6, 6, 7, 8, 9 },  /* stat_crit_chance */
    { 2, 3, 4, 5, 5, 6, 7, 8 },  /* stat_melee_damage */
    { 1, 1, 2, 2, 3, 3, 4, 4 },  /* stat_ranged_damage */
    { 2, 2, 3, 3, 4, 4, 5, 5 },  /* stat_engineering */
    { 1, 1, 2, 2, 3, 3, 4, 4 },  /* stat_elemental_damage */
};
/* ====================== END GENERATED ====================== */

#define BT_EVO_MECA   1
#define BT_EVO_MUTANT 2

/* RunData.is_dual_evolution: the character effect dual_evolution (REPLACE
 * bool); 0 while no extracted character carries the key. */
BT_HD static int bt_evo_dual(BT_DEVICE BtState* s) {
#if defined(BT_ISTR_DUAL_EVOLUTION)
    return s->scalar_effect[BT_ISTR_DUAL_EVOLUTION] > 0.0f;
#else
    (void)s;
    return 0;
#endif
}

typedef struct {
    float chance, elite_chance;
    float meca_w, mutant_w;
    float meca_mag, mutant_mag;
} BtTeamEvo;

/* team_evolution.gd:26-69 for one player. */
BT_HD static BtTeamEvo bt_evo_team(BT_DEVICE BtState* s) {
    BtTeamEvo T;
    T.chance = T.elite_chance = T.meca_w = T.mutant_w = T.meca_mag = T.mutant_mag = 0.0f;
    float evo = s->stat_raw[BT_STAT_EVOLUTION];
    float chance_stat = s->scalar_effect[BT_ISTR_ENEMY_EVOLUTION_CHANCE];
    float weighted = bt_fabsf(evo * (1.0f + chance_stat / 100.0f));
    double endless_bonus = 1.0 + bt_loot_endless_factor(s->wave) / 2.0;
    float factor = 100.0f * (1.0f - 1.0f / (1.0f + weighted / 50.0f));
    double p = factor / 100.0 / 2.0 * endless_bonus;
    T.chance = bt_minf(1.0f, p);
    T.elite_chance = bt_minf(1.0f, p * BT_EVO_ELITE_CHANCE_MULT);
    if (bt_evo_dual(s) && evo != 0.0f) {
        T.meca_w = T.mutant_w = T.meca_mag = T.mutant_mag = bt_fabsf(evo);
    } else if (evo > 0.0f) {
        T.meca_w = T.meca_mag = evo;
    } else if (evo < 0.0f) {
        T.mutant_w = T.mutant_mag = -evo;
    }
    return T;
}

/* team_evolution.gd:78-84: one randf() when any camp has weight. */
BT_HD static int bt_evo_draw_is_meca(BT_DEVICE BtState* s, BT_THREAD const BtTeamEvo* T) {
    float total = T->meca_w + T->mutant_w;
    if (total <= 0.0f) return 0;
    return bt_math_randf(&s->rng) * total < T->meca_w;
}

/* evolution_scene_effect_behavior.gd:80-91 */
BT_HD static int bt_evo_scaled_boost(int lo, int hi, float magnitude) {
    float depth = bt_fabsf(magnitude);
    depth = depth < 1.0f ? 1.0f : (depth > BT_EVO_MAX_EVO_FOR_BOOST ? BT_EVO_MAX_EVO_FOR_BOOST : depth);
    float progress = bt_sqrtf((depth - 1.0f) / (BT_EVO_MAX_EVO_FOR_BOOST - 1.0f));
    return (int)bt_roundf((float)lo + (float)(hi - lo) * progress);
}
BT_HD static int bt_evo_linear_boost(int lo, int hi, float magnitude) {
    float m = BT_EVO_MAX_EVO_FOR_MUTANT_DAMAGE_BOOST;
    float depth = bt_fabsf(magnitude);
    depth = depth < 1.0f ? 1.0f : (depth > m ? m : depth);
    return (int)bt_roundf((float)lo + (float)(hi - lo) * (depth - 1.0f) / (m - 1.0f));
}

/* enemy._attack_behavior.reset() (:56) on the root behaviour.  A
 * DetectEvolution wrapper's force_evolution makes the camp's child current
 * with the cooldown its own _ready drew, after its initial_cooldown (no child
 * of that camp: the Normal one keeps running).  Shooting, charging and
 * spawning behaviours redraw get_cd() over the full initial_cooldown; a jump
 * restarts its timers (jump_attack_behavior.gd:42-62). */
BT_HD static void bt_enemy_evo_attack_reset(BT_DEVICE BtState* s, int slot, int kind) {
    short er = BT_KIND_ATK_EVO_ROW[kind];
    if (er >= 0) {
        int v = (int)s->eevo[slot] - 1;
        if (!BT_ATTACK_EVO_HAS[er][v]) return;
        BT_CONST_PTR(BtAttack) V = &BT_ATTACK_EVO_ROWS[er][v];
        float cd = (float)V->initial_cd_f;
        bt_u64 bits;
        if (bt_enemy_init_find(s, slot, v == 0 ? BT_INITDEST_ATK_CD_MECA : BT_INITDEST_ATK_CD_MUTANT,
                               BT_INIT_ROOT_STATE, &bits))
            cd += bt_rng_f64_to_float_bits(bits);
        s->eatk[slot] = cd;
        s->eshots[slot] = 0;
        return;
    }
    BT_CONST_PTR(BtAttack) A = &BT_ATTACKS[kind];
    if (A->beh == BT_BEH_SHOOT || A->beh == BT_BEH_CHARGE || A->beh == BT_BEH_SPAWN) {
        float r = (float)A->max_cd_rand;
        s->eatk[slot] = (float)A->initial_cd_f +
            bt_rand_range(s, bt_maxf(1.0f, (float)A->cooldown_f - r), (float)A->cooldown_f + r);
        s->eshots[slot] = 0;
        s->espawn_n[slot] = 0;
    } else if (A->beh == BT_BEH_JUMP) {
        s->e_jump_timer[slot] = (double)A->jump_cd;
        s->e_land_timer[slot] = (double)A->landing_cd;
    }
}

/* _evolution_enemy (:36-56).  Enemy.boost is skipped whole when
 * can_be_boosted is false -- the scene flag, or a curse already applied
 * (curse_scene_effect_behavior.gd sets it false), so a cursed evolved enemy
 * keeps the curse stats.  The boost recomputes health/damage/speed from the
 * kind base (unit.gd:130-149), which also drops a Boss's low-wave health
 * factor (boss.gd:38-49 only ran in init). */
BT_HD static void bt_enemy_evo_apply(BT_DEVICE BtState* s, int slot, int kind, int is_meca, float mag) {
    if (!s->ecurse[slot] && bt_enemy_can_boost(s, slot)) {
        float m = mag < (float)BT_EVO_MAX_EVO_HP_BOOST ? mag : (float)BT_EVO_MAX_EVO_HP_BOOST;
        int hp_pct, dmg_pct, spd_pct;
        if (is_meca) {
            hp_pct = BT_EVO_HP_BOOST_MECA + (int)m * BT_EVO_HP_BOOST_PER_EVOLUTION_MECA;
            dmg_pct = bt_evo_scaled_boost(BT_EVO_DAMAGE_BOOST_MECA_MIN, BT_EVO_DAMAGE_BOOST_MECA_MAX, mag);
            spd_pct = bt_evo_scaled_boost(BT_EVO_SPEED_BOOST_MECA_MIN, BT_EVO_SPEED_BOOST_MECA_MAX, mag);
        } else {
            hp_pct = BT_EVO_HP_BOOST_MUTANT + (int)bt_roundf(m * BT_EVO_HP_BOOST_PER_EVOLUTION_MUTANT);
            dmg_pct = bt_evo_linear_boost(BT_EVO_DAMAGE_BOOST_MUTANT_MIN, BT_EVO_DAMAGE_BOOST_MUTANT_MAX, mag);
            spd_pct = bt_evo_scaled_boost(BT_EVO_SPEED_BOOST_MUTANT_MIN, BT_EVO_SPEED_BOOST_MUTANT_MAX, mag);
        }
        float w1 = (float)(s->wave - 1);
        BT_CONST_PTR(BtUnitKind) K = bt_kunit(s, slot);
        double hp = bt_enemy_final_health(s, (long long)(K->hp + K->hp_grow * w1), (float)hp_pct);
        if (hp < 1.0f) hp = 1.0f;
        double dmg = bt_enemy_final_damage(s, K->dmg + K->dmg_grow * w1, (float)dmg_pct);
        if (dmg < 1.0f) dmg = 1.0f;
        s->emax[slot] = hp; s->ehp[slot] = hp;
        s->edmg[slot] = dmg;
        s->e_dmg_pct[slot] = (float)dmg_pct;
        s->espd[slot] = bt_enemy_slot_speed(s, slot, (float)K->speed + s->espeed_rand[slot], (float)spd_pct);
        s->eboosted[slot] = 1;
        s->eboost_hp[slot] = (float)hp_pct;
        s->eboost_dmg[slot] = (float)dmg_pct;
        s->eboost_spd[slot] = (float)spd_pct;
    }
    s->eevo[slot] = (unsigned char)(is_meca ? BT_EVO_MECA : BT_EVO_MUTANT);
    bt_enemy_evo_attack_reset(s, slot, kind);
}

/* _on_EntitySpawner_enemy_respawned (:106-146), after the curse roll.
 * `inherited` is the camp the spawn request carried (0 none). */
BT_HD static void bt_enemy_evo_roll(BT_DEVICE BtState* s, int slot, int kind, int inherited) {
    s->eevo[slot] = 0;
    if (!s->evo_active || !BT_KIND_EVO_ROLLS[kind]) return;
    BtTeamEvo T = bt_evo_team(s);
    if (BT_KIND_FOOT[kind] >= 0) {
        /* :111-116 the foot follows dino_mom's flags */
        int mom = bt_foot_mom(s, slot);
        if (mom >= 0 && s->eevo[mom] == BT_EVO_MECA) bt_enemy_evo_apply(s, slot, kind, 1, T.meca_mag);
        else if (mom >= 0 && s->eevo[mom] == BT_EVO_MUTANT) bt_enemy_evo_apply(s, slot, kind, 0, T.mutant_mag);
        return;
    }
    int cls = bt_kind_class(kind);
    if (cls == 2) {
        /* :117-128 a boss draws its camp first, then evolves past the
         * threshold or on the chance roll */
        float evo = s->stat_raw[BT_STAT_EVOLUTION];
        int is_meca = bt_evo_draw_is_meca(s, &T);
        float mag = is_meca ? T.meca_mag : T.mutant_mag;
        if (evo > (float)BT_EVO_THRESHOLD_BOSS || evo < -(float)BT_EVO_THRESHOLD_BOSS) {
            bt_enemy_evo_apply(s, slot, kind, is_meca, mag);
            return;
        }
        if (bt_chance(s, T.chance)) bt_enemy_evo_apply(s, slot, kind, is_meca, mag);
        return;
    }
    int scene = (int)BT_KIND_EVO_SCENE[kind];
    if (cls == 1 && s->zone >= 0 && s->zone < BT_EVO_NZONES && BT_ZONE_EVO_ELITES[s->zone]) {
        /* :129-134 the zone's evolved elites carry their camp in the scene */
        if (scene) bt_enemy_evo_apply(s, slot, kind, scene == BT_EVO_MECA,
                                      scene == BT_EVO_MECA ? T.meca_mag : T.mutant_mag);
        return;
    }
    int camp = inherited ? inherited : scene;
    if (camp) {
        bt_enemy_evo_apply(s, slot, kind, camp == BT_EVO_MECA, camp == BT_EVO_MECA ? T.meca_mag : T.mutant_mag);
        return;
    }
    if (T.meca_w + T.mutant_w <= 0.0f) return;
    if (bt_chance(s, T.chance)) {
        int is_meca = bt_evo_draw_is_meca(s, &T);
        bt_enemy_evo_apply(s, slot, kind, is_meca, is_meca ? T.meca_mag : T.mutant_mag);
    }
}

/* run_data.gd:1245-1289 apply_evolution_to_current_elite for this wave's first
 * ELITE event: once per event, TeamEvolution.elite_chance replaces its elite by
 * a pick from the drawn camp's list.  The rolled list filter in the source
 * compares the pushed `true` flags with elite ids, so it never removes one. */
BT_HD static void bt_elite_evo_apply(BT_DEVICE BtState* s) {
    s->wave_elite_camp = 0;
    BT_DEVICE unsigned short* kind = 0;
    BT_DEVICE unsigned char* rolled = 0;
    for (int i = 0; i < BT_ELITE_EVENTS && !kind; i++)
        if ((int)s->elite_wave[i] == s->wave && s->elite_type[i] == 0) {
            kind = &s->elite_kind[i];
            rolled = &s->elite_evo[i];
        }
    for (int i = 0; i < (int)s->oe_n && !kind; i++)
        if ((int)s->oe_wave[i] == s->wave && s->oe_type[i] == 0) {
            kind = &s->oe_kind[i];
            rolled = &s->oe_evo[i];
        }
    if (!kind || !s->evo_active || s->zone < 0 || s->zone >= BT_EVO_NZONES || !BT_ZONE_EVO_ELITES[s->zone])
        return;
    if (*rolled) {
        s->wave_elite_camp = (unsigned char)bt_zone_elite_camp_of(s, (int)*kind);
        return;
    }
    *rolled = 1;
    BtTeamEvo T = bt_evo_team(s);
    if (T.meca_w + T.mutant_w <= 0.0f || !bt_chance(s, T.elite_chance)) return;
    int camp = bt_evo_draw_is_meca(s, &T) ? 1 : 2;
    unsigned short list[BT_MAX_ELITES];
    int n = bt_zone_elites_by_camp(s, camp, 0, list);
    if (n <= 0) return;
    s->wave_elite_camp = (unsigned char)camp;
    *kind = list[(int)bt_rng_bounded(&s->rng, (unsigned int)n)];
}

/* The meca / mutant behaviour's get_gold_value_modifier. */
BT_HD static float bt_enemy_evo_gold_modifier(BT_DEVICE BtState* s, int slot) {
    if (slot < 0 || slot >= BT_MAX) return 0.0f;
    if (s->eevo[slot] == BT_EVO_MECA) return BT_EVO_MECA_BONUS_GOLD;
    if (s->eevo[slot] == BT_EVO_MUTANT) return BT_EVO_MUTANT_BONUS_GOLD;
    return 0.0f;
}

/* on_taken_damage on a lethal player hit (meca :36-48, mutant :36-51): a
 * mutant first rolls heal_on_mutant_kill (healing_effect 1), then either camp
 * pays material_on_evolved_enemy_kill straight into the purse. */
BT_HD static void bt_enemy_evo_player_kill(BT_DEVICE BtState* s, int slot) {
    if (s->eneutral[slot] || !s->eevo[slot]) return;
    if (s->eevo[slot] == BT_EVO_MUTANT &&
        bt_chance(s, s->scalar_effect[BT_ISTR_HEAL_ON_MUTANT_KILL] / 100.0f))
        (void)bt_scalar_heal(s, 1.0f);
    float g = s->scalar_effect[BT_ISTR_MATERIAL_ON_EVOLVED_ENEMY_KILL];
    if (g > 0.0f) s->materials += (float)(int)g;
}
/* ---------------------------------------------------------------------------
 * DLC 2 consumables: spawn_loot's evolution drops (main.gd:675-682, 763-856;
 * dlc_2_data.gd:336-435), the pickup gate (run_data.gd:419-445), the pickup
 * effects and the wave-end hand-off (main.gd:874-909, 1320-1345).
 * ------------------------------------------------------------------------- */

/* RunData.is_meca_only / is_mutant_only: REPLACE bool character effects; 0
 * while no extracted character carries the key. */
BT_HD static int bt_evo_meca_only(BT_DEVICE BtState* s) {
#if defined(BT_ISTR_MECA_ONLY)
    return s->scalar_effect[BT_ISTR_MECA_ONLY] > 0.0f;
#else
    (void)s;
    return 0;
#endif
}
BT_HD static int bt_evo_mutant_only(BT_DEVICE BtState* s) {
#if defined(BT_ISTR_MUTANT_ONLY)
    return s->scalar_effect[BT_ISTR_MUTANT_ONLY] > 0.0f;
#else
    (void)s;
    return 0;
#endif
}

/* item_service.gd:427-447 update_pools: is an item of this BT_ITEM_EVO_CAMP
 * list in the tier pools now? */
BT_HD static int bt_evo_item_camp_ok(BT_DEVICE BtState* s, int camp) {
    if (camp == 0) return 1;
    if (!s->evo_active) return 0;
    float evo = s->stat_raw[BT_STAT_EVOLUTION];
    if (camp == 1) return evo > BT_EVO_CAMP_LOCK_THRESHOLD;
    if (camp == 2) return evo < -BT_EVO_CAMP_LOCK_THRESHOLD ||
                          (bt_evo_dual(s) && evo > BT_EVO_CAMP_LOCK_THRESHOLD);
    return evo > BT_EVO_CAMP_LOCK_THRESHOLD || evo < -BT_EVO_CAMP_LOCK_THRESHOLD;
}

/* RunData.is_consumable_banned for one DLC 2 consumable kind. */
BT_HD static int bt_evo_banned(BT_DEVICE BtState* s, int kind) {
    if ((int)s->character >= BT_NCHARACTERS) return 0;
    unsigned int bit = kind == BT_CONS_MECA_FRUIT ? BT_CONS_BAN_MECA_CONSUMABLE_FRUIT
                     : kind == BT_CONS_MUTANT_FRUIT ? BT_CONS_BAN_MUTANT_CONSUMABLE_FRUIT
                     : kind == BT_CONS_MUTATION_FRUIT ? BT_CONS_BAN_MUTATION_CONSUMABLE_FRUIT
                     : kind == BT_CONS_MECA_PARTS ? BT_CONS_BAN_MECA_PARTS_CONSUMABLE : 0u;
    return (BT_CHARACTERS[s->character].ban_consumables & bit) != 0u;
}

/* run_data.gd:419-445 can_pick_up_consumable; every older kind passes. */
BT_HD static int bt_evo_can_pick_up(BT_DEVICE BtState* s, int kind) {
    if (kind < BT_CONS_MECA_FRUIT) return 1;
    if (bt_evo_banned(s, kind)) return 0;
    float evo = s->stat_raw[BT_STAT_EVOLUTION];
    int dual = bt_evo_dual(s), meca_only = bt_evo_meca_only(s), mutant_only = bt_evo_mutant_only(s);
    if (kind == BT_CONS_MECA_PARTS || kind == BT_CONS_MUTATION_FRUIT) {
        if (dual) return evo != 0.0f;
        if (kind == BT_CONS_MECA_PARTS) return meca_only || (!mutant_only && evo > 0.0f);
        return mutant_only || (!meca_only && evo < 0.0f);
    }
    if (dual) return 1;
    if (kind == BT_CONS_MECA_FRUIT) return !mutant_only && evo >= -BT_EVO_CAMP_LOCK_THRESHOLD;
    return !meca_only && evo <= BT_EVO_CAMP_LOCK_THRESHOLD;
}

/* consumable.gd:9 get_rand_element(pickup_sounds) size of a DLC 2 kind. */
BT_HD static unsigned int bt_evo_pickup_sounds(int kind) {
    if (kind == BT_CONS_MECA_FRUIT) return BT_EVO_SOUNDS_MECA_CONSUMABLE_FRUIT;
    if (kind == BT_CONS_MUTANT_FRUIT) return BT_EVO_SOUNDS_MUTANT_CONSUMABLE_FRUIT;
    if (kind == BT_CONS_MUTATION_FRUIT) return BT_EVO_SOUNDS_MUTATION_CONSUMABLE_FRUIT;
    return BT_EVO_SOUNDS_MECA_PARTS_CONSUMABLE;
}

/* The pickup's own effects: player.gd:1116-1117 queues a mutation unless
 * meca_only; apply_item_effects (main.gd:973) adds the fruit's
 * stat_evolution (its absolute value under dual_evolution, effect.gd:93-97)
 * or the parts' GainMecaPartsEffect. */
BT_HD static void bt_evo_consumable_effects(BT_DEVICE BtState* s, int kind) {
    if (kind == BT_CONS_MUTATION_FRUIT) {
        if (!bt_evo_meca_only(s)) s->pending_mutations++;
    } else if (kind == BT_CONS_MECA_FRUIT || kind == BT_CONS_MUTANT_FRUIT) {
        int v = kind == BT_CONS_MECA_FRUIT ? BT_EVO_VALUE_MECA_FRUIT : BT_EVO_VALUE_MUTANT_FRUIT;
        if (bt_evo_dual(s) && v < 0) v = -v;
        bt_core_stat_add(s, BT_STAT_EVOLUTION, (float)v);
    } else if (kind == BT_CONS_MECA_PARTS) {
        s->meca_parts += BT_EVO_VALUE_MECA_PARTS;
    }
}

/* player_run_data.gd:753-760 get_list_of_items_that_can_get_mutated minus the
 * character entry: owned item copies that item_service.gd:1362-1366
 * can_item_be_mutated accepts (no builder turret, evolved leap, tumor or
 * axolotl, no cursed copy). */
BT_HD static int bt_evo_mutable_items(BT_DEVICE BtState* s) {
    int n = 0;
    for (int it = 0; it < BT_NITEMS; it++) {
        if (!s->item_owned[it]) continue;
        if ((it >= BT_ITEM_IDX_BUILDER_TURRET_0 && it <= BT_ITEM_IDX_BUILDER_TURRET_3) ||
            it == BT_ITEM_IDX_MECA_EVOLVED_LEAP || it == BT_ITEM_IDX_MUT_EVOLVED_LEAP ||
            it == BT_ITEM_IDX_TUMOR || it == BT_ITEM_IDX_AXOLOTL) continue;
        n += (int)s->item_owned[it] - (int)s->item_cursed_owned[it];
    }
    return n;
}

/* dlc_2_data.gd:336-344 get_mutation_fruit_base_chance */
BT_HD static float bt_evo_mutation_base_chance(int wave) {
    int after = wave - BT_WAVES;
    if (after <= 0) return BT_DLC2_MUTATION_FRUIT_CHANCE;
    int steps = after / (int)BT_DLC2_MUTATION_FRUIT_CHANCE_DECREASE_EVERY_X_WAVES;
    float lo = bt_minf(BT_DLC2_MUTATION_FRUIT_MIN_CHANCE, BT_DLC2_MUTATION_FRUIT_CHANCE);
    return bt_maxf(lo, BT_DLC2_MUTATION_FRUIT_CHANCE - BT_DLC2_MUTATION_FRUIT_CHANCE_DECREASE * (float)steps);
}

/* main.gd:784-786 (and its two siblings): dist = rand_range(50, 100 +
 * gold_spread), pos = get_rand_pos_in_area(unit, dist, 0), then
 * consumable.drop(pos, 0, pos) -- placed on its destination, no flight. */
BT_HD static void bt_evo_drop(BT_DEVICE BtState* s, int kind, float x, float y, int gold_spread) {
    float dist = bt_rand_range(s, 50.0f, 100.0f + (float)gold_spread);
    float px, py;
    bt_loot_rand_pos_in_area(s, x, y, dist, &px, &py);
    int slot = -1;
    for (int c = 0; c < BT_MAX_CONS; c++) if (!s->conalive[c]) { slot = c; break; }
    if (slot < 0) { s->pend_overflow = 1; s->pend_drop_cons++; return; }
    s->conx[slot] = px; s->cony[slot] = py;
    s->conkind[slot] = (unsigned char)kind;
    s->conalive[slot] = 1;
    if (slot >= (int)s->con_used) s->con_used = (unsigned short)(slot + 1);
    s->con_seq[slot] = s->con_seq_next++;
    s->conspd[slot] = BT_ATTRACT_SPEED;
    s->con_attr[slot] = 0;
    bt_loot_item_place(s->con_arc[slot], px, py);
}

/* spawn_evolution_fruit, spawn_mutation_fruit, spawn_meca_parts for a dying
 * enemy that can drop consumables, after spawn_consumables. */
BT_HD static void bt_evo_loot(BT_DEVICE BtState* s, int j, float x, float y, int gold_spread) {
    if (!s->evo_active || s->eneutral[j]) return;
    if (!s->eevo[j] && bt_chance(s, BT_DLC2_EVOLUTION_FRUIT_BASE_CHANCE)) {
        /* dlc_2_data.gd:400-435 get_evolution_fruit_to_drop */
        int mb = bt_evo_banned(s, BT_CONS_MECA_FRUIT), ub = bt_evo_banned(s, BT_CONS_MUTANT_FRUIT);
        float evo = s->stat_raw[BT_STAT_EVOLUTION];
        int kind = -1;
        if (mb && ub) kind = -1;
        else if (mb) kind = BT_CONS_MUTANT_FRUIT;
        else if (ub) kind = BT_CONS_MECA_FRUIT;
        else if (bt_evo_meca_only(s)) kind = BT_CONS_MECA_FRUIT;
        else if (bt_evo_mutant_only(s)) kind = BT_CONS_MUTANT_FRUIT;
        else if (bt_evo_dual(s)) kind = bt_rng_bounded(&s->rng, 2u) ? BT_CONS_MUTANT_FRUIT : BT_CONS_MECA_FRUIT;
        else if (evo > BT_EVO_CAMP_LOCK_THRESHOLD) kind = BT_CONS_MECA_FRUIT;
        else if (evo < -BT_EVO_CAMP_LOCK_THRESHOLD) kind = BT_CONS_MUTANT_FRUIT;
        else kind = bt_rng_bounded(&s->rng, 2u) ? BT_CONS_MUTANT_FRUIT : BT_CONS_MECA_FRUIT;
        if (kind >= 0) bt_evo_drop(s, kind, x, y, gold_spread);
    }
    if (s->eevo[j] == BT_EVO_MUTANT && bt_evo_mutable_items(s) >= (int)BT_DLC2_MUTATION_FRUIT_MIN_ITEMS) {
        /* dlc_2_data.gd:347-362; the pity counter is run-wide */
        float bonus = s->scalar_effect[BT_ISTR_MUTATION_FRUIT_CHANCE] / 100.0f;
        float pity = 1.0f + (float)s->evo_mut_misses / BT_DLC2_MUTATION_FRUIT_PITY_SCALE;
        float chance = bt_minf(1.0f, bt_evo_mutation_base_chance(s->wave) * pity * (1.0f + bonus)) /
                       (1.0f + BT_DLC2_EVOLUTION_DROP_DIMINISHING * (float)s->evo_mut_dropped);
        if (!bt_chance(s, chance)) {
            s->evo_mut_misses++;
        } else {
            s->evo_mut_misses = 0;
            s->evo_mut_dropped++;
            bt_evo_drop(s, BT_CONS_MUTATION_FRUIT, x, y, gold_spread);
        }
    }
    if (s->eevo[j] == BT_EVO_MECA) {
        /* dlc_2_data.gd:365-379 */
        float pity = 1.0f + (float)s->evo_meca_misses / BT_DLC2_MUTATION_FRUIT_PITY_SCALE;
        float chance = bt_minf(1.0f, BT_DLC2_MECA_PARTS_CHANCE * pity) /
                       (1.0f + BT_DLC2_EVOLUTION_DROP_DIMINISHING * (float)s->evo_meca_dropped);
        if (!bt_chance(s, chance)) {
            s->evo_meca_misses++;
        } else {
            s->evo_meca_misses = 0;
            s->evo_meca_dropped++;
            bt_evo_drop(s, BT_CONS_MECA_PARTS, x, y, gold_spread);
        }
    }
}

/* clean_up_room's hand-off for the DLC 2 kinds (main.gd:1326-1341): a meca /
 * mutant fruit stays unless _try_attract_evolution_fruit's instant chance
 * lands (one roll, then the receiver's randf), mutation fruits and parts go to
 * a player able to pick them up.  Returns 1 when the consumable flies to the
 * player. */
BT_HD static int bt_evo_wave_end_attract(BT_DEVICE BtState* s, int kind) {
    if (kind == BT_CONS_MECA_FRUIT || kind == BT_CONS_MUTANT_FRUIT) {
        float c = s->scalar_effect[kind == BT_CONS_MECA_FRUIT ? BT_ISTR_INSTANT_MECA_FRUIT_ATTRACTING
                                                             : BT_ISTR_INSTANT_MUTANT_FRUIT_ATTRACTING] / 100.0f;
        c = c < 0.0f ? 0.0f : (c > 1.0f ? 1.0f : c);
        if (c <= 0.0f || !bt_evo_can_pick_up(s, kind)) return 0;
        if (!bt_chance(s, 1.0f - (1.0f - c))) return 0;
        (void)bt_math_randf(&s->rng);   /* roll * total_chance picks the one candidate */
        return 1;
    }
    return bt_evo_can_pick_up(s, kind);
}

