# Brotato v1.2.0.7 角色效果清单

源目录为 `items/characters/`、`updates/item_sets/` 与 `dlcs/dlc_1`、`dlcs/dlc_2` 注册池。角色表保持 Bull、Knight、Demon 为 0、1、2，其余角色按 `character_*` 源 ID 字典序分配。

## 分类说明

| 分类 | 判定 |
| --- | --- |
| 现有分派已覆盖 | 效果资源可进入 `bt_apply_effect_row`，或已由角色字段直接处理 |
| 需要新增机制 | 效果需要新的状态、事件、武器修正或实体行为 |
| D/C 线依赖 | 按协调约定暂留 gap |

## 0. `character_apprentice`
源文件 `res://items/characters/apprentice/apprentice_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/apprentice/apprentice_effect_2.tres` | `Effect` | `stat_melee_damage` | 2 | 现有分派已覆盖 |
| `res://items/characters/apprentice/apprentice_effect_3.tres` | `Effect` | `stat_ranged_damage` | 1 | 现有分派已覆盖 |
| `res://items/characters/apprentice/apprentice_effect_4.tres` | `Effect` | `stat_elemental_damage` | 1 | 现有分派已覆盖 |
| `res://items/characters/apprentice/apprentice_effect_5.tres` | `Effect` | `stat_engineering` | 1 | 现有分派已覆盖 |
| `res://items/characters/apprentice/apprentice_effect_6.tres` | `Effect` | `stat_max_hp` | -2 | 现有分派已覆盖 |

## 1. `character_archaeologist`
源文件 `res://items/characters/archaeologist/archaeologist_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/archaeologist/archaeologist_effect_dig_sites.tres` | `Effect` | `dig_sites` | 4 | 需要新增机制（D 线地形与 GPE） |
| `res://items/characters/archaeologist/archaeologist_effect_crate_recycling.tres` | `Effect` | `item_box_recycling_gains` | 75 | 现有分派已覆盖 |
| `res://items/characters/archaeologist/archaeologist_effect_xp_per_crate.tres` | `GainStatForEveryStatEffect` | `xp_gain` | 3 | 现有分派已覆盖 |
| `res://items/characters/archaeologist/archaeologist_effect_pickup_range.tres` | `Effect` | `pickup_range` | 25 | 现有分派已覆盖 |
| `res://items/characters/archaeologist/archaeologist_effect_enemy_materials.tres` | `Effect` | `enemy_gold_drops` | -50 | 现有分派已覆盖 |

## 2. `character_arms_dealer`
源文件 `res://items/characters/arms_dealer/arms_dealer_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/arms_dealer/arms_dealer_effect_1.tres` | `Effect` | `weapons_price` | -95 | 现有分派已覆盖 |
| `res://items/characters/arms_dealer/arms_dealer_effect_1a.tres` | `Effect` | `stat_harvesting` | 30 | 现有分派已覆盖 |
| `res://items/characters/arms_dealer/arms_dealer_effect_1b.tres` | `StatGainsModificationEffect` | `effect_increase_stat_gains` | 33 | 现有分派已覆盖 |
| `res://items/characters/arms_dealer/arms_dealer_effect_1c.tres` | `Effect` | `item_dangerous_bunny` | 1 | 现有分派已覆盖 |
| `res://items/characters/arms_dealer/arms_dealer_effect_2.tres` | `Effect` | `minimum_weapons_in_shop` | 1 | 现有分派已覆盖 |
| `res://items/characters/arms_dealer/arms_dealer_effect_3.tres` | `Effect` | `destroy_weapons` | 1 | 现有分派已覆盖 |

## 3. `character_arsonist`
源文件 `res://items/characters/arsonist/arsonist_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/arsonist/arsonist_effect_explosion_fire.tres` | `FireTrailEffect` | `fire_explosion` | 1 | 需要新增机制 |
| `res://items/characters/arsonist/arsonist_effect_burning_death_puddle.tres` | `FirePuddleOnBurningDeathEffect` | `fire_puddle_on_burning_death` | 1 | 需要新增机制 |
| `res://items/characters/arsonist/arsonist_effect_speed.tres` | `Effect` | `stat_speed` | 5 | 现有分派已覆盖 |
| `res://items/characters/arsonist/arsonist_effect_melee_gains.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -100 | 现有分派已覆盖 |
| `res://items/characters/arsonist/arsonist_effect_ranged_gains.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -100 | 现有分派已覆盖 |
| `res://items/characters/arsonist/arsonist_effect_engineering_gains.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -100 | 现有分派已覆盖 |

## 4. `character_artificer`
源文件 `res://items/characters/artificer/artificer_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/artificer/artificer_effect_1.tres` | `Effect` | `explosion_damage` | 175 | 现有分派已覆盖 |
| `res://items/characters/artificer/artificer_effect_1b.tres` | `GainStatForEveryStatEffect` | `explosion_size` | 4 | 现有分派已覆盖 |
| `res://items/characters/artificer/artificer_effect_1c.tres` | `ClassBonusEffect` | `effect_weapon_class_bonus` | 100 | 现有分派已覆盖 |
| `res://items/characters/artificer/artificer_effect_2.tres` | `Effect` | `stat_percent_damage` | -100 | 现有分派已覆盖 |
| `res://items/characters/artificer/artificer_effect_3.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -50 | 现有分派已覆盖 |

## 5. `character_baby`
源文件 `res://items/characters/baby/baby_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/baby/effects/baby_effect_0a.tres` | `Effect` | `stat_harvesting` | 12 | 现有分派已覆盖 |
| `res://items/characters/baby/effects/baby_effect_0b.tres` | `Effect` | `items_price` | -20 | 现有分派已覆盖 |
| `res://items/characters/baby/effects/baby_effect_1.tres` | `Effect` | `weapon_slot_upgrades` | 24 | 现有分派已覆盖 |
| `res://items/characters/baby/effects/baby_effect_3.tres` | `Effect` | `weapon_slot` | -5 | 现有分派已覆盖 |
| `res://items/characters/baby/effects/baby_effect_3b.tres` | `Effect` | `minimum_weapons_in_shop` | 1 | 现有分派已覆盖 |
| `res://items/characters/baby/effects/baby_effect_4.tres` | `Effect` | `next_level_xp_needed` | 130 | 现有分派已覆盖 |

## 6. `character_beast_master`
源文件 `res://items/characters/beast_master/beast_master_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/beast_master/beast_master_effect_4.tres` | `Effect` | `item_lootworm` | 1 | 需要新增机制（C 线宠物子类） |
| `res://items/characters/beast_master/beast_master_effect_2.tres` | `Effect` | `weapon_slot` | 0 | 需要新增机制（C 线宠物子类） |
| `res://items/characters/beast_master/beast_master_effect_5.tres` | `GainStatForEveryStatEffect` | `stat_speed` | 2 | 需要新增机制（C 线宠物子类） |
| `res://items/characters/beast_master/beast_master_effect_6.tres` | `Effect` | `beast_master_effect` | 1 | 需要新增机制（C 线宠物子类） |
| `res://items/characters/beast_master/beast_master_effect_7.tres` | `Effect` | `stat_luck` | 10 | 需要新增机制（C 线宠物子类） |
| `res://items/characters/beast_master/beast_master_effect_8.tres` | `Effect` | `boosted_wanted_item_tag` | 1 | 需要新增机制（C 线宠物子类） |
| `res://items/characters/beast_master/beastmaster_effect_start_with_rat.tres` | `Effect` | `item_ratzilla` | 1 | 需要新增机制（C 线宠物子类） |

## 7. `character_brawler`
源文件 `res://items/characters/brawler/brawler_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/brawler/brawler_effect_1.tres` | `ClassBonusEffect` | `EFFECT_WEAPON_CLASS_BONUS` | 50 | 现有分派已覆盖 |
| `res://items/characters/brawler/brawler_effect_2.tres` | `Effect` | `extra_starting_weapon_choices` | 1 | 现有分派已覆盖 |
| `res://items/characters/brawler/brawler_effect_3.tres` | `Effect` | `stat_dodge` | 15 | 现有分派已覆盖 |
| `res://items/characters/brawler/brawler_effect_4.tres` | `Effect` | `stat_range` | -50 | 现有分派已覆盖 |
| `res://items/characters/brawler/brawler_effect_5.tres` | `Effect` | `stat_ranged_damage` | -50 | 现有分派已覆盖 |

## 8. `character_buccaneer`
源文件 `res://dlcs/dlc_1/characters/buccaneer/buccaneer_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://dlcs/dlc_1/characters/buccaneer/effects/buccaneer_effect_0.tres` | `Effect` | `increase_material_value` | 100 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/buccaneer/effects/buccaneer_effect_1.tres` | `Effect` | `reload_when_pickup_gold` | 1 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/buccaneer/effects/buccaneer_effect_3.tres` | `Effect` | `stat_attack_speed` | -100 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/buccaneer/effects/buccaneer_effect_3b.tres` | `Effect` | `enemy_gold_drops` | -50 | 现有分派已覆盖 |

## 9. `character_builder`
源文件 `res://dlcs/dlc_1/characters/builder/builder_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://dlcs/dlc_1/characters/builder/effects/builder_effect_0a.tres` | `Effect` | `item_builder_turret_0` | 1 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/builder/effects/builder_effect_0b.tres` | `Effect` | `max_turret_count` | 1 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/builder/effects/builder_effect_1.tres` | `EffectWithSubEffects` | `convert_bonus_gold` | 5 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/builder/effects/builder_effect_2.tres` | `StatGainsModificationEffect` | `effect_increase_stat_gains` | 50 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/builder/effects/builder_effect_2a.tres` | `Effect` | `stat_harvesting` | 20 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/builder/effects/builder_effect_2b.tres` | `Effect` | `structure` | 0 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/builder/effects/builder_effect_2c.tres` | `Effect` | `pickup_range` | -30 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/builder/effects/builder_effect_3.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -75 | 现有分派已覆盖 |

## 10. `character_bull`
源文件 `res://items/characters/bull/bull_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/bull/bull_effect_1.tres` | `Effect` | `stat_max_hp` | 20 | 现有分派已覆盖 |
| `res://items/characters/bull/bull_effect_2.tres` | `Effect` | `stat_hp_regeneration` | 15 | 现有分派已覆盖 |
| `res://items/characters/bull/bull_effect_3.tres` | `Effect` | `stat_armor` | 10 | 现有分派已覆盖 |
| `res://items/characters/bull/bull_effect_3b.tres` | `StatGainsModificationEffect` | `effect_increase_stat_gains` | 50 | 现有分派已覆盖 |
| `res://items/characters/bull/bull_effect_4.tres` | `ItemExplodingEffect` | `explode_on_hit` | 1 | 现有分派已覆盖 |
| `res://items/characters/bull/bull_effect_5.tres` | `Effect` | `weapon_slot` | 0 | 现有分派已覆盖 |

## 11. `character_captain`
源文件 `res://dlcs/dlc_1/characters/captain/captain_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://dlcs/dlc_1/characters/captain/effects/captain_effect_1.tres` | `GainStatForEveryStatEffect` | `xp_gain` | 60 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/captain/effects/captain_effect_3.tres` | `Effect` | `level_upgrades_modifications` | 100 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/captain/effects/captain_effect_4.tres` | `Effect` | `next_level_xp_needed` | 200 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/captain/effects/captain_effect_5.tres` | `Effect` | `enemy_health` | 2 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/captain/effects/captain_effect_6.tres` | `Effect` | `enemy_damage` | 2 | 现有分派已覆盖 |

## 12. `character_caveman`
源文件 `res://items/characters/caveman/caveman_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/caveman/caveman_effect_1.tres` | `Effect` | `fog_of_war_permanent` | 1 | 现有分派已覆盖 |
| `res://items/characters/caveman/caveman_effect_5.tres` | `Effect` | `burn_weapon` | 1 | 现有分派已覆盖 |
| `res://items/characters/caveman/caveman_effect_4.tres` | `Effect` | `no_ranged_weapons` | 1 | 现有分派已覆盖 |
| `res://items/characters/caveman/caveman_effect_6.tres` | `Effect` | `burn_weapon_give_primitive_bonus` | 1 | 现有分派已覆盖 |

## 13. `character_chef`
源文件 `res://dlcs/dlc_1/characters/chef/chef_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://dlcs/dlc_1/characters/chef/effects/chef_effect_0.tres` | `Effect` | `stat_luck` | 35 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/chef/effects/chef_effect_0b.tres` | `Effect` | `bonus_non_elemental_damage_against_burning_targets` | 200 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/chef/effects/chef_effect_2b.tres` | `ItemExplodingAndBurnEffect` | `explode_on_consumable_burning` | 1 | 需要新增机制 |
| `res://dlcs/dlc_1/characters/chef/effects/chef_effect_2c.tres` | `Effect` | `item_scared_sausage` | 1 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/chef/effects/chef_effect_3.tres` | `Effect` | `enemy_health` | 100 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/chef/effects/chef_effect_4.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -75 | 现有分派已覆盖 |

## 14. `character_chunky`
源文件 `res://items/characters/chunky/chunky_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/chunky/chunky_effect_2.tres` | `StatGainsModificationEffect` | `effect_increase_stat_gains` | 25 | 现有分派已覆盖 |
| `res://items/characters/chunky/chunky_effect_2a.tres` | `GainStatForEveryStatEffect` | `stat_percent_damage` | 1 | 现有分派已覆盖 |
| `res://items/characters/chunky/chunky_effect_3.tres` | `Effect` | `consumable_heal` | 3 | 现有分派已覆盖 |
| `res://items/characters/chunky/chunky_effect_3a.tres` | `Effect` | `stat_lifesteal` | -100 | 现有分派已覆盖 |
| `res://items/characters/chunky/chunky_effect_3b.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -50 | 现有分派已覆盖 |
| `res://items/characters/chunky/chunky_effect_3c.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -50 | 现有分派已覆盖 |
| `res://items/characters/chunky/chunky_effect_4.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -100 | 现有分派已覆盖 |

## 15. `character_crazy`
源文件 `res://items/characters/crazy/crazy_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/crazy/crazy_effect_1.tres` | `ClassBonusEffect` | `effect_weapon_class_bonus` | 100 | 现有分派已覆盖 |
| `res://items/characters/crazy/crazy_effect_2.tres` | `Effect` | `stat_attack_speed` | 25 | 现有分派已覆盖 |
| `res://items/characters/crazy/crazy_effect_3.tres` | `Effect` | `extra_starting_weapon_choices` | 1 | 现有分派已覆盖 |
| `res://items/characters/crazy/crazy_effect_4.tres` | `Effect` | `stat_dodge` | -30 | 现有分派已覆盖 |
| `res://items/characters/crazy/crazy_effect_5.tres` | `Effect` | `stat_engineering` | -10 | 现有分派已覆盖 |
| `res://items/characters/crazy/crazy_effect_6.tres` | `Effect` | `stat_ranged_damage` | -10 | 现有分派已覆盖 |

## 16. `character_creature`
源文件 `res://dlcs/dlc_1/characters/creature/creature_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://dlcs/dlc_1/characters/creature/effects/creature_effect_0.tres` | `Effect` | `stat_curse` | 35 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/creature/effects/creature_effect_2a.tres` | `Effect` | `item_fish_hook` | 1 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/creature/effects/creature_effect_2b.tres` | `Effect` | `stat_curse` | 1 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/creature/effects/creature_effect_3.tres` | `Effect` | `stat_range` | -10 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/creature/effects/creature_effect_4.tres` | `Effect` | `xp_gain` | -5 | 现有分派已覆盖 |

## 17. `character_cryptid`
源文件 `res://items/characters/cryptid/cryptid_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/cryptid/cryptid_effect_0.tres` | `Effect` | `trees` | 6 | 现有分派已覆盖 |
| `res://items/characters/cryptid/cryptid_effect_1.tres` | `Effect` | `cryptid` | 12 | 现有分派已覆盖 |
| `res://items/characters/cryptid/cryptid_effect_2.tres` | `GainStatForEveryStatEffect` | `stat_hp_regeneration` | 3 | 现有分派已覆盖 |
| `res://items/characters/cryptid/cryptid_effect_2b.tres` | `Effect` | `dodge_cap` | 70 | 现有分派已覆盖 |
| `res://items/characters/cryptid/cryptid_effect_3.tres` | `Effect` | `stat_attack_speed` | 3 | 现有分派已覆盖 |
| `res://items/characters/cryptid/cryptid_effect_4.tres` | `Effect` | `stat_lifesteal` | -100 | 现有分派已覆盖 |
| `res://items/characters/cryptid/cryptid_effect_5.tres` | `Effect` | `stat_range` | -100 | 现有分派已覆盖 |
| `res://items/characters/cryptid/cryptid_effect_6.tres` | `Effect` | `enemy_gold_drops` | -50 | 现有分派已覆盖 |

## 18. `character_curious`
源文件 `res://dlcs/dlc_1/characters/curious/curious_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://dlcs/dlc_1/characters/curious/effects/curious_effect_0.tres` | `Effect` | `item_spyglass` | 1 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/curious/effects/curious_effect_0b.tres` | `Effect` | `extra_loot_aliens` | 2 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/curious/effects/curious_effect_1.tres` | `Effect` | `stronger_loot_aliens_on_kill` | 8 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/curious/effects/curious_effect_2.tres` | `GainStatForEveryStatEffect` | `xp_gain` | 2 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/curious/effects/curious_effect_3.tres` | `GainStatForEveryStatEffect` | `stat_percent_damage` | -10 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/curious/effects/curious_effect_4.tres` | `Effect` | `enemy_health` | 25 | 现有分派已覆盖 |

## 19. `character_cyborg`
源文件 `res://items/characters/cyborg/cyborg_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/cyborg/cyborg_effect_0b.tres` | `Effect` | `weapon_minigun_3` | 1 | 现有分派已覆盖 |
| `res://items/characters/cyborg/cyborg_effect_1a.tres` | `StatGainsModificationEffect` | `effect_increase_stat_gains` | 200 | 现有分派已覆盖 |
| `res://items/characters/cyborg/cyborg_effect_1b.tres` | `ConvertStatEffect` | `stat_ranged_damage` | 1 | 现有分派已覆盖 |
| `res://items/characters/cyborg/cyborg_effect_2.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -75 | 现有分派已覆盖 |
| `res://items/characters/cyborg/cyborg_effect_3.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -100 | 现有分派已覆盖 |
| `res://items/characters/cyborg/cyborg_effect_4.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -100 | 现有分派已覆盖 |

## 20. `character_demon`
源文件 `res://items/characters/demon/demon_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/demon/demon_effect_1.tres` | `ConvertStatEffect` | `materials` | 13 | 现有分派已覆盖 |
| `res://items/characters/demon/demon_effect_2.tres` | `Effect` | `hp_shop` | 1 | 现有分派已覆盖 |

## 21. `character_diver`
源文件 `res://dlcs/dlc_1/characters/diver/diver_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://dlcs/dlc_1/characters/diver/effects/diver_effect_0.tres` | `Effect` | `weapon_harpoon_gun_2` | 1 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/diver/effects/diver_effect_1.tres` | `Effect` | `weapon_harpoon_gun` | -100 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/diver/effects/diver_effect_1b.tres` | `ClassBonusEffect` | `effect_weapon_class_bonus` | 200 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/diver/effects/diver_effect_1c.tres` | `StatGainsModificationEffect` | `effect_increase_stat_gains` | 25 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/diver/effects/diver_effect_2.tres` | `GainStatForEveryStatEffect` | `stat_hp_regeneration` | 1 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/diver/effects/diver_effect_3.tres` | `PercentDamageEffect` | `stat_ranged_damage` | 300 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/diver/effects/diver_effect_4.tres` | `Effect` | `stat_ranged_damage` | -100 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/diver/effects/diver_effect_5.tres` | `Effect` | `enemy_health` | 200 | 现有分派已覆盖 |

## 22. `character_doctor`
源文件 `res://items/characters/doctor/doctor_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/doctor/doctor_effect_1.tres` | `ClassBonusEffect` | `EFFECT_WEAPON_CLASS_BONUS` | 200 | 现有分派已覆盖 |
| `res://items/characters/doctor/doctor_effect_2.tres` | `Effect` | `stat_hp_regeneration` | 5 | 现有分派已覆盖 |
| `res://items/characters/doctor/doctor_effect_4.tres` | `Effect` | `stat_harvesting` | 5 | 现有分派已覆盖 |
| `res://items/characters/doctor/doctor_effect_4b.tres` | `StatGainsModificationEffect` | `effect_increase_stat_gains` | 100 | 现有分派已覆盖 |
| `res://items/characters/doctor/doctor_effect_5.tres` | `Effect` | `stat_attack_speed` | -100 | 现有分派已覆盖 |
| `res://items/characters/doctor/doctor_effect_6.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -50 | 现有分派已覆盖 |

## 23. `character_droid`
源文件 `res://items/characters/droid/droid_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/droid/droid_effect_materials_as_health.tres` | `Effect` | `materials_as_health` | 1 | 现有分派已覆盖 |
| `res://items/characters/droid/droid_effect_meca_only.tres` | `Effect` | `meca_only` | 1 | 现有分派已覆盖 |
| `res://items/characters/droid/droid_effect_meca_parts_on_level_up.tres` | `Effect` | `meca_parts_on_level_up` | 1 | 现有分派已覆盖 |
| `res://items/characters/droid/droid_effect_enemy_damage_on_level_up.tres` | `Effect` | `enemy_damage` | 6 | 现有分派已覆盖 |
| `res://items/characters/droid/droid_effect_no_level_upgrades.tres` | `Effect` | `no_level_upgrades` | 1 | 现有分派已覆盖 |
| `res://items/characters/droid/droid_effect_evolution_end_of_wave.tres` | `Effect` | `stat_evolution` | 1 | 现有分派已覆盖 |

## 24. `character_druid`
源文件 `res://dlcs/dlc_1/characters/druid/druid_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://dlcs/dlc_1/characters/druid/effects/druid_effect_0.tres` | `Effect` | `stat_max_hp` | 5 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/druid/effects/druid_effect_0b.tres` | `Effect` | `stat_luck` | 15 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/druid/effects/druid_effect_0c.tres` | `Effect` | `enemy_fruit_drops` | 4 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/druid/effects/druid_effect_1.tres` | `DoubleValueEffect` | `stat_luck` | 1 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/druid/effects/druid_effect_3.tres` | `Effect` | `poisoned_fruit` | 33 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/druid/effects/druid_effect_4.tres` | `Effect` | `stat_hp_regeneration` | -100 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/druid/effects/druid_effect_5.tres` | `Effect` | `stat_lifesteal` | -100 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/druid/effects/druid_effect_6.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -50 | 现有分派已覆盖 |

## 25. `character_dwarf`
源文件 `res://dlcs/dlc_1/characters/dwarf/dwarf_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://dlcs/dlc_1/characters/dwarf/effects/dwarf_effect_0.tres` | `DoubleValueEffect` | `stat_engineering` | 1 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/dwarf/effects/dwarf_effect_1.tres` | `GainStatForEveryStatEffect` | `stat_melee_damage` | 1 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/dwarf/effects/dwarf_effect_1a.tres` | `Effect` | `no_ranged_weapons` | 1 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/dwarf/effects/dwarf_effect_1b.tres` | `Effect` | `stat_dodge` | -20 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/dwarf/effects/dwarf_effect_2.tres` | `Effect` | `stat_attack_speed` | -100 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/dwarf/effects/dwarf_effect_3.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -50 | 现有分派已覆盖 |

## 26. `character_engineer`
源文件 `res://items/characters/engineer/engineer_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/engineer/engineer_effect_1.tres` | `Effect` | `stat_engineering` | 10 | 现有分派已覆盖 |
| `res://items/characters/engineer/engineer_effect_1b.tres` | `StatGainsModificationEffect` | `effect_increase_stat_gains` | 25 | 现有分派已覆盖 |
| `res://items/characters/engineer/engineer_effect_2.tres` | `Effect` | `extra_starting_weapon_choices` | 1 | 现有分派已覆盖 |
| `res://items/characters/engineer/engineer_effect_3.tres` | `Effect` | `group_structures` | 1 | 现有分派已覆盖 |
| `res://items/characters/engineer/engineer_effect_4.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -50 | 现有分派已覆盖 |

## 27. `character_entrepreneur`
源文件 `res://items/characters/entrepreneur/entrepreneur_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/entrepreneur/entrepreneur_effect_0.tres` | `Effect` | `items_price` | -25 | 现有分派已覆盖 |
| `res://items/characters/entrepreneur/entrepreneur_effect_1.tres` | `StatGainsModificationEffect` | `effect_increase_stat_gains` | 50 | 现有分派已覆盖 |
| `res://items/characters/entrepreneur/entrepreneur_effect_2.tres` | `Effect` | `recycling_gains` | 25 | 现有分派已覆盖 |
| `res://items/characters/entrepreneur/entrepreneur_effect_3.tres` | `Effect` | `gain_pct_gold_start_wave` | -100 | 现有分派已覆盖 |
| `res://items/characters/entrepreneur/entrepreneur_effect_4.tres` | `StatGainsModificationEffect` | `EFFECT_REDUCE_STAT_GAINS` | -50 | 现有分派已覆盖 |

## 28. `character_explorer`
源文件 `res://items/characters/explorer/explorer_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/explorer/explorer_effect_1.tres` | `Effect` | `trees` | 12 | 现有分派已覆盖 |
| `res://items/characters/explorer/explorer_effect_1b.tres` | `Effect` | `item_lumberjack_shirt` | 1 | 现有分派已覆盖 |
| `res://items/characters/explorer/explorer_effect_2.tres` | `Effect` | `stat_speed` | 10 | 现有分派已覆盖 |
| `res://items/characters/explorer/explorer_effect_4.tres` | `Effect` | `pickup_range` | 50 | 现有分派已覆盖 |
| `res://items/characters/explorer/explorer_effect_6.tres` | `Effect` | `map_size` | 33 | 需要新增机制（D 线地形与 GPE） |
| `res://items/characters/explorer/explorer_effect_7.tres` | `Effect` | `number_of_enemies` | 25 | 现有分派已覆盖 |
| `res://items/characters/explorer/explorer_effect_8.tres` | `Effect` | `enemy_gold_drops` | -50 | 现有分派已覆盖 |
| `res://items/characters/explorer/explorer_effect_9.tres` | `Effect` | `enemy_speed` | 10 | 现有分派已覆盖 |
| `res://items/characters/explorer/explorer_effect_10.tres` | `Effect` | `stat_percent_damage` | -40 | 现有分派已覆盖 |
| `res://items/characters/explorer/explorer_effect_11.tres` | `Effect` | `trees_start_wave` | 1 | 需要新增机制（D 线地形与 GPE） |

## 29. `character_farmer`
源文件 `res://items/characters/farmer/farmer_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/farmer/farmer_effect_1.tres` | `Effect` | `stat_harvesting` | 20 | 现有分派已覆盖 |
| `res://items/characters/farmer/farmer_effect_2.tres` | `Effect` | `harvesting_growth` | 3 | 现有分派已覆盖 |
| `res://items/characters/farmer/farmer_effect_2b.tres` | `Effect` | `stat_harvesting` | 1 | 现有分派已覆盖 |
| `res://items/characters/farmer/farmer_effect_3.tres` | `Effect` | `gold_drops` | -50 | 现有分派已覆盖 |
| `res://items/characters/farmer/farmer_effect_start_with_garden.tres` | `Effect` | `item_garden` | 1 | 现有分派已覆盖 |

## 30. `character_fisherman`
源文件 `res://items/characters/fisherman/fisherman_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/fisherman/fisherman_effect_0b.tres` | `Effect` | `stat_max_hp` | 5 | 现有分派已覆盖 |
| `res://items/characters/fisherman/fisherman_effect_0c.tres` | `Effect` | `stat_harvesting` | 20 | 现有分派已覆盖 |
| `res://items/characters/fisherman/fisherman_effect_1.tres` | `Effect` | `item_bait` | 1 | 现有分派已覆盖 |
| `res://items/characters/fisherman/fisherman_effect_2.tres` | `Effect` | `item_bait` | -100 | 现有分派已覆盖 |
| `res://items/characters/fisherman/fisherman_effect_4.tres` | `GainStatForEveryStatEffect` | `stat_harvesting` | 2 | 现有分派已覆盖 |
| `res://items/characters/fisherman/fisherman_effect_4a.tres` | `Effect` | `upgraded_baits` | 1 | 现有分派已覆盖 |
| `res://items/characters/fisherman/fisherman_effect_5.tres` | `Effect` | `enemy_gold_drops` | -40 | 现有分派已覆盖 |

## 31. `character_gangster`
源文件 `res://dlcs/dlc_1/characters/gangster/gangster_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://dlcs/dlc_1/characters/gangster/effects/gangster_effect_0.tres` | `Effect` | `item_steals` | 1 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/gangster/effects/gangster_effect_0b.tres` | `Effect` | `item_steals_spawns_random_elite` | 0 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/gangster/effects/gangster_effect_1.tres` | `Effect` | `stronger_elites_on_kill` | 15 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/gangster/effects/gangster_effect_4.tres` | `Effect` | `items_price` | 20 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/gangster/effects/gangster_effect_5.tres` | `Effect` | `disable_item_locking` | 1 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/gangster/effects/gangster_effect_0c.tres` | `Effect` | `lock` | 0 | 现有分派已覆盖 |

## 32. `character_generalist`
源文件 `res://items/characters/generalist/generalist_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/generalist/generalist_effect_1.tres` | `GainStatForEveryStatEffect` | `stat_melee_damage` | 2 | 现有分派已覆盖 |
| `res://items/characters/generalist/generalist_effect_2.tres` | `GainStatForEveryStatEffect` | `stat_ranged_damage` | 1 | 现有分派已覆盖 |
| `res://items/characters/generalist/generalist_effect_3.tres` | `Effect` | `max_melee_weapons` | 3 | 现有分派已覆盖 |
| `res://items/characters/generalist/generalist_effect_4.tres` | `Effect` | `max_ranged_weapons` | 3 | 现有分派已覆盖 |

## 33. `character_ghost`
源文件 `res://items/characters/ghost/ghost_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/ghost/ghost_effect_1.tres` | `ClassBonusEffect` | `EFFECT_WEAPON_CLASS_BONUS` | 10 | 现有分派已覆盖 |
| `res://items/characters/ghost/ghost_effect_2.tres` | `Effect` | `stat_dodge` | 30 | 现有分派已覆盖 |
| `res://items/characters/ghost/ghost_effect_3.tres` | `Effect` | `dodge_cap` | 90 | 现有分派已覆盖 |
| `res://items/characters/ghost/ghost_effect_4.tres` | `Effect` | `stat_armor` | -100 | 现有分派已覆盖 |

## 34. `character_gladiator`
源文件 `res://items/characters/gladiator/gladiator_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/gladiator/gladiator_effect_1.tres` | `Effect` | `stat_attack_speed` | 20 | 现有分派已覆盖 |
| `res://items/characters/gladiator/gladiator_effect_2.tres` | `Effect` | `stat_melee_damage` | 5 | 现有分派已覆盖 |
| `res://items/characters/gladiator/gladiator_effect_3.tres` | `Effect` | `no_ranged_weapons` | 1 | 现有分派已覆盖 |
| `res://items/characters/gladiator/gladiator_effect_4.tres` | `Effect` | `stat_attack_speed` | -40 | 现有分派已覆盖 |
| `res://items/characters/gladiator/gladiator_effect_5.tres` | `Effect` | `stat_luck` | -30 | 现有分派已覆盖 |

## 35. `character_glutton`
源文件 `res://items/characters/glutton/glutton_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/glutton/glutton_effect_0.tres` | `Effect` | `stat_luck` | 50 | 现有分派已覆盖 |
| `res://items/characters/glutton/glutton_effect_1.tres` | `Effect` | `explosion_damage` | 1 | 现有分派已覆盖 |
| `res://items/characters/glutton/glutton_effect_2.tres` | `ItemExplodingEffect` | `explode_on_consumable` | 1 | 现有分派已覆盖 |
| `res://items/characters/glutton/glutton_effect_3.tres` | `Effect` | `items_price` | 25 | 现有分派已覆盖 |
| `res://items/characters/glutton/glutton_effect_4.tres` | `Effect` | `xp_gain` | -25 | 现有分派已覆盖 |

## 36. `character_golem`
源文件 `res://items/characters/golem/golem_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/golem/golem_effect_1.tres` | `Effect` | `stat_max_hp` | 20 | 现有分派已覆盖 |
| `res://items/characters/golem/golem_effect_2.tres` | `StatGainsModificationEffect` | `effect_increase_stat_gains` | 33 | 现有分派已覆盖 |
| `res://items/characters/golem/golem_effect_3.tres` | `StatGainsModificationEffect` | `effect_increase_stat_gains` | 33 | 现有分派已覆盖 |
| `res://items/characters/golem/golem_effect_4.tres` | `Effect` | `stat_attack_speed` | 40 | 现有分派已覆盖 |
| `res://items/characters/golem/golem_effect_4b.tres` | `Effect` | `stat_speed` | 20 | 现有分派已覆盖 |
| `res://items/characters/golem/golem_effect_5.tres` | `Effect` | `no_heal` | 1 | 现有分派已覆盖 |

## 37. `character_hiker`
源文件 `res://dlcs/dlc_1/characters/hiker/hiker_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://dlcs/dlc_1/characters/hiker/effects/hiker_effect_0.tres` | `DoubleValueEffect` | `gold` | 6 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/hiker/effects/hiker_effect_1.tres` | `DoubleValueEffect` | `stat_max_hp` | 1 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/hiker/effects/hiker_effect_2.tres` | `StatGainsModificationEffect` | `effect_increase_stat_gains` | 10 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/hiker/effects/hiker_effect_2b.tres` | `Effect` | `gold_drops` | -50 | 现有分派已覆盖 |

## 38. `character_hunter`
源文件 `res://items/characters/hunter/hunter_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/hunter/hunter_effect_0.tres` | `Effect` | `stat_range` | 100 | 现有分派已覆盖 |
| `res://items/characters/hunter/hunter_effect_1.tres` | `GainStatForEveryStatEffect` | `stat_percent_damage` | 1 | 现有分派已覆盖 |
| `res://items/characters/hunter/hunter_effect_2.tres` | `StatGainsModificationEffect` | `effect_increase_stat_gains` | 25 | 现有分派已覆盖 |
| `res://items/characters/hunter/hunter_effect_4.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -100 | 现有分派已覆盖 |
| `res://items/characters/hunter/hunter_effect_5.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -33 | 现有分派已覆盖 |

## 39. `character_jack`
源文件 `res://items/characters/jack/jack_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/jack/jack_effect_0.tres` | `Effect` | `damage_against_bosses` | 125 | 现有分派已覆盖 |
| `res://items/characters/jack/jack_effect_0b.tres` | `Effect` | `gold_drops` | 200 | 现有分派已覆盖 |
| `res://items/characters/jack/jack_effect_1.tres` | `Effect` | `number_of_enemies` | -70 | 现有分派已覆盖 |
| `res://items/characters/jack/jack_effect_3.tres` | `Effect` | `enemy_health` | 175 | 现有分派已覆盖 |
| `res://items/characters/jack/jack_effect_4.tres` | `Effect` | `enemy_damage` | 35 | 现有分派已覆盖 |

## 40. `character_king`
源文件 `res://items/characters/king/king_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/king/king_effect_0.tres` | `Effect` | `stat_luck` | 50 | 现有分派已覆盖 |
| `res://items/characters/king/king_effect_1.tres` | `Effect` | `stat_percent_damage` | 25 | 现有分派已覆盖 |
| `res://items/characters/king/king_effect_1b.tres` | `Effect` | `stat_attack_speed` | 25 | 现有分派已覆盖 |
| `res://items/characters/king/king_effect_1c.tres` | `GainStatForEveryStatEffect` | `stat_max_hp` | 5 | 现有分派已覆盖 |
| `res://items/characters/king/king_effect_2.tres` | `Effect` | `stat_percent_damage` | -15 | 现有分派已覆盖 |
| `res://items/characters/king/king_effect_3.tres` | `Effect` | `stat_attack_speed` | -15 | 现有分派已覆盖 |
| `res://items/characters/king/king_effect_4.tres` | `GainStatForEveryStatEffect` | `stat_max_hp` | -2 | 现有分派已覆盖 |

## 41. `character_knight`
源文件 `res://items/characters/knight/knight_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/knight/knight_effect_1.tres` | `GainStatForEveryStatEffect` | `stat_melee_damage` | 2 | 现有分派已覆盖 |
| `res://items/characters/knight/knight_effect_2.tres` | `Effect` | `stat_armor` | 3 | 现有分派已覆盖 |
| `res://items/characters/knight/knight_effect_3.tres` | `Effect` | `no_ranged_weapons` | 1 | 现有分派已覆盖 |
| `res://items/characters/knight/knight_effect_4.tres` | `Effect` | `min_weapon_tier` | 1 | 现有分派已覆盖 |
| `res://items/characters/knight/knight_effect_5.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -50 | 现有分派已覆盖 |
| `res://items/characters/knight/knight_effect_7.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -80 | 现有分派已覆盖 |

## 42. `character_lich`
源文件 `res://items/characters/lich/lich_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/lich/lich_effect_0.tres` | `Effect` | `stat_hp_regeneration` | 10 | 现有分派已覆盖 |
| `res://items/characters/lich/lich_effect_0b.tres` | `Effect` | `stat_lifesteal` | 10 | 现有分派已覆盖 |
| `res://items/characters/lich/lich_effect_0c.tres` | `ChanceStatDamageEffect` | `stat_max_hp` | 100 | 现有分派已覆盖 |
| `res://items/characters/lich/lich_effect_3.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -50 | 现有分派已覆盖 |

## 43. `character_loud`
源文件 `res://items/characters/loud/loud_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/loud/loud_effect_1.tres` | `Effect` | `stat_percent_damage` | 30 | 现有分派已覆盖 |
| `res://items/characters/loud/loud_effect_2.tres` | `Effect` | `number_of_enemies` | 50 | 现有分派已覆盖 |
| `res://items/characters/loud/loud_effect_3.tres` | `Effect` | `stat_harvesting` | -3 | 现有分派已覆盖 |

## 44. `character_lucky`
源文件 `res://items/characters/lucky/lucky_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/lucky/lucky_effect_1.tres` | `Effect` | `stat_luck` | 100 | 现有分派已覆盖 |
| `res://items/characters/lucky/lucky_effect_2.tres` | `StatGainsModificationEffect` | `effect_increase_stat_gains` | 25 | 现有分派已覆盖 |
| `res://items/characters/lucky/lucky_effect_3.tres` | `ChanceStatDamageEffect` | `stat_luck` | 15 | 现有分派已覆盖 |
| `res://items/characters/lucky/lucky_effect_4.tres` | `Effect` | `stat_attack_speed` | -60 | 现有分派已覆盖 |
| `res://items/characters/lucky/lucky_effect_5.tres` | `Effect` | `xp_gain` | -50 | 现有分派已覆盖 |

## 45. `character_mad_scientist`
源文件 `res://items/characters/mad_scientist/mad_scientist_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/mad_scientist/mad_scientist_effect_dual_evolution.tres` | `Effect` | `dual_evolution` | 1 | 现有分派已覆盖 |
| `res://items/characters/mad_scientist/mad_scientist_effect_evolution_end_of_wave.tres` | `Effect` | `stat_evolution` | 2 | 现有分派已覆盖 |
| `res://items/characters/mad_scientist/mad_scientist_effect_xp_end_of_wave.tres` | `Effect` | `xp_gain` | -5 | 现有分派已覆盖 |
| `res://items/characters/mad_scientist/mad_scientist_effect_mutation_fruit_chance.tres` | `Effect` | `mutation_fruit_chance` | 100 | 现有分派已覆盖 |

## 46. `character_mage`
源文件 `res://items/characters/mage/mage_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/mage/mage_effect_2.tres` | `StatGainsModificationEffect` | `effect_increase_stat_gains` | 25 | 现有分派已覆盖 |
| `res://items/characters/mage/mage_effect_3.tres` | `Effect` | `item_snake` | 1 | 现有分派已覆盖 |
| `res://items/characters/mage/mage_effect_3b.tres` | `Effect` | `item_scared_sausage` | 1 | 现有分派已覆盖 |
| `res://items/characters/mage/mage_effect_7.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -100 | 现有分派已覆盖 |
| `res://items/characters/mage/mage_effect_8.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -100 | 现有分派已覆盖 |
| `res://items/characters/mage/mage_effect_9.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -50 | 现有分派已覆盖 |

## 47. `character_masochist`
源文件 `res://items/characters/masochist/masochist_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/masochist/masochist_effect_1.tres` | `Effect` | `stat_percent_damage` | 5 | 现有分派已覆盖 |
| `res://items/characters/masochist/masochist_effect_2.tres` | `Effect` | `stat_max_hp` | 10 | 现有分派已覆盖 |
| `res://items/characters/masochist/masochist_effect_3.tres` | `Effect` | `stat_hp_regeneration` | 20 | 现有分派已覆盖 |
| `res://items/characters/masochist/masochist_effect_4.tres` | `Effect` | `stat_armor` | 8 | 现有分派已覆盖 |
| `res://items/characters/masochist/masochist_effect_5.tres` | `Effect` | `stat_percent_damage` | -100 | 现有分派已覆盖 |

## 48. `character_multitasker`
源文件 `res://items/characters/multitasker/multitasker_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/multitasker/multitasker_effect_0.tres` | `Effect` | `stat_percent_damage` | 20 | 现有分派已覆盖 |
| `res://items/characters/multitasker/multitasker_effect_1.tres` | `Effect` | `weapon_slot` | 12 | 现有分派已覆盖 |
| `res://items/characters/multitasker/multitasker_effect_2.tres` | `Effect` | `stat_percent_damage` | -5 | 现有分派已覆盖 |

## 49. `character_mutant`
源文件 `res://items/characters/mutant/mutant_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/mutant/mutant_effect_1.tres` | `Effect` | `next_level_xp_needed` | -66 | 现有分派已覆盖 |
| `res://items/characters/mutant/mutant_effect_2.tres` | `Effect` | `items_price` | 50 | 现有分派已覆盖 |

## 50. `character_ogre`
源文件 `res://dlcs/dlc_1/characters/ogre/ogre_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://dlcs/dlc_1/characters/ogre/effects/ogre_effect_0.tres` | `ItemExplodingEffect` | `explode_on_overkill` | 200 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/ogre/effects/ogre_effect_1.tres` | `Effect` | `stat_melee_damage` | 10 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/ogre/effects/ogre_effect_2.tres` | `Effect` | `no_ranged_weapons` | 1 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/ogre/effects/ogre_effect_3.tres` | `Effect` | `stat_attack_speed` | -50 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/ogre/effects/ogre_effect_4.tres` | `Effect` | `stat_speed` | -10 | 现有分派已覆盖 |

## 51. `character_old`
源文件 `res://items/characters/old/old_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/old/old_effect_1.tres` | `Effect` | `enemy_speed` | -25 | 现有分派已覆盖 |
| `res://items/characters/old/old_effect_2.tres` | `Effect` | `stat_harvesting` | 10 | 现有分派已覆盖 |
| `res://items/characters/old/old_effect_3.tres` | `Effect` | `map_size` | -33 | 需要新增机制（D 线地形与 GPE） |
| `res://items/characters/old/old_effect_4.tres` | `Effect` | `number_of_enemies` | -10 | 现有分派已覆盖 |
| `res://items/characters/old/old_effect_5.tres` | `Effect` | `stat_speed` | -10 | 现有分派已覆盖 |

## 52. `character_one_arm`
源文件 `res://items/characters/one_arm/one_arm_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/one_arm/one_arm_effect_1.tres` | `Effect` | `stat_attack_speed` | 200 | 现有分派已覆盖 |
| `res://items/characters/one_arm/one_arm_effect_2.tres` | `StatGainsModificationEffect` | `effect_increase_stat_gains` | 100 | 现有分派已覆盖 |
| `res://items/characters/one_arm/one_arm_effect_3.tres` | `Effect` | `weapon_slot` | -5 | 现有分派已覆盖 |
| `res://items/characters/one_arm/one_arm_effect_weapon_set_bonus.tres` | `Effect` | `weapon_set_bonus` | 3 | 现有分派已覆盖 |

## 53. `character_pacifist`
源文件 `res://items/characters/pacifist/pacifist_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/pacifist/pacifist_effect_2.tres` | `Effect` | `pacifist` | 65 | 现有分派已覆盖 |
| `res://items/characters/pacifist/pacifist_effect_3.tres` | `Effect` | `item_lumberjack_shirt` | 1 | 现有分派已覆盖 |
| `res://items/characters/pacifist/pacifist_effect_4.tres` | `Effect` | `stat_percent_damage` | -100 | 现有分派已覆盖 |
| `res://items/characters/pacifist/pacifist_effect_5.tres` | `Effect` | `stat_engineering` | -100 | 现有分派已覆盖 |

## 54. `character_poacher`
源文件 `res://items/characters/poacher/poacher_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/poacher/poacher_effect_gain_stat_killed_mob_in_zone.tres` | `GainStatForKilledEnemiesWhileBurning` | `stat_percent_damage` | 15 | 现有分派已覆盖 |
| `res://items/characters/poacher/poacher_effect_materials_in_zone.tres` | `Effect` | `poacher_zone_materials` | -50 | 需要新增机制（D 线地形与 GPE） |

## 55. `character_ranger`
源文件 `res://items/characters/ranger/ranger_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/ranger/ranger_effect_2.tres` | `Effect` | `stat_range` | 50 | 现有分派已覆盖 |
| `res://items/characters/ranger/ranger_effect_3.tres` | `Effect` | `extra_starting_weapon_choices` | 1 | 现有分派已覆盖 |
| `res://items/characters/ranger/ranger_effect_4.tres` | `StatGainsModificationEffect` | `effect_increase_stat_gains` | 50 | 现有分派已覆盖 |
| `res://items/characters/ranger/ranger_effect_5.tres` | `Effect` | `no_melee_weapons` | 1 | 现有分派已覆盖 |
| `res://items/characters/ranger/ranger_effect_6.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -25 | 现有分派已覆盖 |

## 56. `character_renegade`
源文件 `res://items/characters/renegade/renegade_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/renegade/renegade_effect_0.tres` | `Effect` | `projectiles` | 2 | 现有分派已覆盖 |
| `res://items/characters/renegade/renegade_effect_0a.tres` | `Effect` | `piercing` | 1 | 现有分派已覆盖 |
| `res://items/characters/renegade/renegade_effect_1.tres` | `GainStatForEveryStatEffect` | `stat_percent_damage` | 10 | 现有分派已覆盖 |
| `res://items/characters/renegade/renegade_effect_2.tres` | `Effect` | `no_melee_weapons` | 1 | 现有分派已覆盖 |
| `res://items/characters/renegade/renegade_effect_2b.tres` | `Effect` | `stat_percent_damage` | -400 | 现有分派已覆盖 |
| `res://items/characters/renegade/renegade_effect_3.tres` | `Effect` | `accuracy` | -50 | 现有分派已覆盖 |
| `res://items/characters/renegade/renegade_effect_5.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -80 | 现有分派已覆盖 |

## 57. `character_romantic`
源文件 `res://dlcs/dlc_1/characters/romantic/romantic_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://dlcs/dlc_1/characters/romantic/effects/romantic_effect_0.tres` | `CharmEffect` | `stat_max_hp` | 50 | 需要新增机制 |
| `res://dlcs/dlc_1/characters/romantic/effects/romantic_effect_0a.tres` | `WeaponTypeBonusEffect` | `` | 50 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/romantic/effects/romantic_effect_1.tres` | `GainStatForEveryStatEffect` | `stat_percent_damage` | -3 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/romantic/effects/romantic_effect_1b.tres` | `GainStatForEveryStatEffect` | `stat_armor` | -1 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/romantic/effects/romantic_effect_2.tres` | `Effect` | `stat_curse` | 1 | 现有分派已覆盖 |

## 58. `character_sailor`
源文件 `res://dlcs/dlc_1/characters/sailor/sailor_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://dlcs/dlc_1/characters/sailor/effects/sailor_effect_1.tres` | `Effect` | `weapon_class_naval` | 200 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/sailor/effects/sailor_effect_2.tres` | `Effect` | `stat_curse` | 25 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/sailor/effects/sailor_effect_3.tres` | `Effect` | `stat_percent_damage` | -25 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/sailor/effects/sailor_effect_3b.tres` | `Effect` | `min_weapon_tier` | 1 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/sailor/effects/sailor_effect_5.tres` | `Effect` | `dodge_cap` | 20 | 现有分派已覆盖 |
| `res://dlcs/dlc_1/characters/sailor/effects/sailor_effect_6.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -100 | 现有分派已覆盖 |

## 59. `character_saver`
源文件 `res://items/characters/saver/saver_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/saver/saver_effect_1.tres` | `Effect` | `stat_harvesting` | 15 | 现有分派已覆盖 |
| `res://items/characters/saver/saver_effect_2.tres` | `GainStatForEveryStatEffect` | `stat_percent_damage` | 1 | 现有分派已覆盖 |
| `res://items/characters/saver/saver_effect_3.tres` | `Effect` | `item_piggy_bank` | 1 | 现有分派已覆盖 |
| `res://items/characters/saver/saver_effect_4.tres` | `Effect` | `items_price` | 50 | 现有分派已覆盖 |

## 60. `character_sick`
源文件 `res://items/characters/sick/sick_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/sick/sick_effect_1.tres` | `Effect` | `stat_max_hp` | 12 | 现有分派已覆盖 |
| `res://items/characters/sick/sick_effect_2.tres` | `Effect` | `stat_lifesteal` | 25 | 现有分派已覆盖 |
| `res://items/characters/sick/sick_effect_3.tres` | `Effect` | `lose_hp_per_second` | 1 | 现有分派已覆盖 |
| `res://items/characters/sick/sick_effect_4.tres` | `Effect` | `stat_hp_regeneration` | -100 | 现有分派已覆盖 |

## 61. `character_soldier`
源文件 `res://items/characters/soldier/soldier_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/soldier/soldier_effect_1.tres` | `Effect` | `stat_percent_damage` | 50 | 现有分派已覆盖 |
| `res://items/characters/soldier/soldier_effect_2.tres` | `Effect` | `stat_attack_speed` | 50 | 现有分派已覆盖 |
| `res://items/characters/soldier/soldier_effect_2b.tres` | `Effect` | `stat_speed` | 10 | 现有分派已覆盖 |
| `res://items/characters/soldier/soldier_effect_3.tres` | `Effect` | `pickup_range` | 200 | 现有分派已覆盖 |
| `res://items/characters/soldier/soldier_effect_4.tres` | `Effect` | `knockback` | 15 | 现有分派已覆盖 |
| `res://items/characters/soldier/soldier_effect_5.tres` | `Effect` | `can_attack_while_moving` | 0 | 现有分派已覆盖 |

## 62. `character_speedy`
源文件 `res://items/characters/speedy/speedy_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/speedy/speedy_effect_1.tres` | `Effect` | `stat_speed` | 30 | 现有分派已覆盖 |
| `res://items/characters/speedy/speedy_effect_2.tres` | `GainStatForEveryStatEffect` | `stat_melee_damage` | 1 | 现有分派已覆盖 |
| `res://items/characters/speedy/speedy_effect_3.tres` | `Effect` | `stat_armor` | -100 | 现有分派已覆盖 |
| `res://items/characters/speedy/speedy_effect_4.tres` | `Effect` | `stat_armor` | -3 | 现有分派已覆盖 |

## 63. `character_streamer`
源文件 `res://items/characters/streamer/streamer_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/streamer/streamer_effect_1.tres` | `DoubleValueEffect` | `percent_materials` | 3 | 现有分派已覆盖 |
| `res://items/characters/streamer/streamer_effect_1b.tres` | `Effect` | `stat_percent_damage` | 40 | 现有分派已覆盖 |
| `res://items/characters/streamer/streamer_effect_1c.tres` | `Effect` | `stat_attack_speed` | 40 | 现有分派已覆盖 |
| `res://items/characters/streamer/streamer_effect_2.tres` | `GainStatForEveryStatEffect` | `stat_armor` | 2 | 现有分派已覆盖 |
| `res://items/characters/streamer/streamer_effect_2b.tres` | `Effect` | `gold_drops` | -50 | 现有分派已覆盖 |
| `res://items/characters/streamer/streamer_effect_3.tres` | `GainStatForEveryStatEffect` | `stat_percent_damage` | -1 | 现有分派已覆盖 |
| `res://items/characters/streamer/streamer_effect_4.tres` | `GainStatForEveryStatEffect` | `stat_speed` | -1 | 现有分派已覆盖 |

## 64. `character_survivor`
源文件 `res://items/characters/survivor/survivor_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/survivor/survivor_effect_crate_give_weapon.tres` | `Effect` | `effect_crate_give_weapon` | 1 | 现有分派已覆盖 |
| `res://items/characters/survivor/survivor_effect_no_weapon_in_shop.tres` | `Effect` | `effect_no_weapon_in_shop` | 1 | 现有分派已覆盖 |
| `res://items/characters/survivor/survivor_effect_max_weapons.tres` | `Effect` | `weapon_slot` | 8 | 现有分派已覆盖 |
| `res://items/characters/survivor/survivor_effect_more_trees.tres` | `Effect` | `trees` | 12 | 现有分派已覆盖 |
| `res://items/characters/survivor/survivor_effect_crate_chance.tres` | `Effect` | `crate_chance` | 25 | 现有分派已覆盖 |
| `res://items/characters/survivor/survivor_effect_gold_drops.tres` | `Effect` | `gold_drops` | -25 | 现有分派已覆盖 |
| `res://items/characters/survivor/survivor_effect_extra_starting_weapon.tres` | `Effect` | `extra_starting_weapon_choices` | 1 | 现有分派已覆盖 |
| `res://items/characters/survivor/survivor_effect_less_hp_consumable.tres` | `Effect` | `consumable_heal` | -2 | 现有分派已覆盖 |

## 65. `character_technomage`
源文件 `res://items/characters/technomage/technomage_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/technomage/effects/technomage_effect_0.tres` | `Effect` | `item_turret` | 2 | 现有分派已覆盖 |
| `res://items/characters/technomage/effects/technomage_effect_1.tres` | `GainStatForEveryStatEffect` | `structure_attack_speed` | 5 | 现有分派已覆盖 |
| `res://items/characters/technomage/effects/technomage_effect_1b.tres` | `GainStatForEveryStatEffect` | `stat_elemental_damage` | 2 | 现有分派已覆盖 |
| `res://items/characters/technomage/effects/technomage_effect_2.tres` | `Effect` | `next_level_xp_needed` | 75 | 现有分派已覆盖 |
| `res://items/characters/technomage/effects/technomage_effect_3.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -100 | 现有分派已覆盖 |
| `res://items/characters/technomage/effects/technomage_effect_4.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -100 | 现有分派已覆盖 |

## 66. `character_time_shifter`
源文件 `res://items/characters/time_shifter/time_shifter_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/time_shifter/time_shifter_effect_5.tres` | `Effect` | `time_shift_on_hit` | 75 | 现有分派已覆盖 |
| `res://items/characters/time_shifter/time_shifter_effect_7.tres` | `Effect` | `effect_mixing_up_wave` | 1 | 现有分派已覆盖 |
| `res://items/characters/time_shifter/time_shifter_effect_1.tres` | `Effect` | `stat_speed` | 5 | 现有分派已覆盖 |
| `res://items/characters/time_shifter/time_shifter_effect_2.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -100 | 现有分派已覆盖 |
| `res://items/characters/time_shifter/time_shifter_effect_hp_regeneration_gains.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -50 | 现有分派已覆盖 |
| `res://items/characters/time_shifter/time_shifter_effect_lifesteal_gains.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -50 | 现有分派已覆盖 |
| `res://items/characters/time_shifter/time_shifter_effect_consumable_heal.tres` | `Effect` | `consumable_heal_percent` | -50 | 现有分派已覆盖 |

## 67. `character_vagabond`
源文件 `res://items/characters/vagabond/vagabond_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/vagabond/effects/vagabond_effect_0.tres` | `Effect` | `all_weapons_count_for_sets` | 1 | 现有分派已覆盖 |
| `res://items/characters/vagabond/effects/vagabond_effect_0b.tres` | `Effect` | `no_duplicate_weapons` | 1 | 现有分派已覆盖 |
| `res://items/characters/vagabond/effects/vagabond_effect_1.tres` | `Effect` | `stat_armor` | -5 | 现有分派已覆盖 |
| `res://items/characters/vagabond/effects/vagabond_effect_1a.tres` | `Effect` | `stat_dodge` | -5 | 现有分派已覆盖 |
| `res://items/characters/vagabond/effects/vagabond_effect_1b.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -50 | 现有分派已覆盖 |
| `res://items/characters/vagabond/effects/vagabond_effect_2.tres` | `StatGainsModificationEffect` | `effect_reduce_stat_gains` | -50 | 现有分派已覆盖 |

## 68. `character_vampire`
源文件 `res://items/characters/vampire/vampire_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/vampire/effects/vampire_effect_0.tres` | `GainStatForEveryStatEffect` | `stat_percent_damage` | 2 | 现有分派已覆盖 |
| `res://items/characters/vampire/effects/vampire_effect_0b.tres` | `GainStatForEveryStatEffect` | `stat_lifesteal` | 1 | 现有分派已覆盖 |
| `res://items/characters/vampire/effects/vampire_effect_0c.tres` | `GainStatForEveryStatEffect` | `stat_armor` | 1 | 现有分派已覆盖 |
| `res://items/characters/vampire/effects/vampire_effect_2.tres` | `StatGainsModificationEffect` | `EFFECT_REDUCE_STAT_GAINS` | -25 | 现有分派已覆盖 |
| `res://items/characters/vampire/effects/vampire_effect_2b.tres` | `Effect` | `stat_percent_damage` | -60 | 现有分派已覆盖 |
| `res://items/characters/vampire/effects/vampire_effect_2d.tres` | `Effect` | `stat_hp_regeneration` | -100 | 现有分派已覆盖 |
| `res://items/characters/vampire/effects/vampire_effect_2e.tres` | `Effect` | `consumable_heal` | -100 | 现有分派已覆盖 |

## 69. `character_variant`
源文件 `res://items/characters/variant/variant_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/variant/variant_effect_less_xp.tres` | `Effect` | `xp_gain` | -25 | 现有分派已覆盖 |
| `res://items/characters/variant/variant_effect_mutant_only.tres` | `Effect` | `mutant_only` | 1 | 现有分派已覆盖 |
| `res://items/characters/variant/variant_effect_mutate_end_of_wave.tres` | `Effect` | `effect_mutate_end_of_wave` | 1 | 现有分派已覆盖 |
| `res://items/characters/variant/variant_effect_mutate_on_equip.tres` | `Effect` | `mutate_item_on_equip_chance` | 25 | 现有分派已覆盖 |

## 70. `character_veteran`
源文件 `res://items/characters/veteran/veteran_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/veteran/veteran_effect_damage_missing_health.tres` | `GainStatForEveryStatEffect` | `stat_percent_damage` | 1 | 现有分派已覆盖 |
| `res://items/characters/veteran/veteran_effect_more_horde.tres` | `Effect` | `more_horde` | 1 | 现有分派已覆盖 |
| `res://items/characters/veteran/veteran_effect_no_cure_between_wave.tres` | `Effect` | `no_cure_between_wave` | 1 | 现有分派已覆盖 |
| `res://items/characters/veteran/veteran_effect_1.tres` | `Effect` | `stat_hp_regeneration` | -100 | 现有分派已覆盖 |
| `res://items/characters/veteran/veteran_effect_2.tres` | `Effect` | `stat_lifesteal` | -100 | 现有分派已覆盖 |
| `res://items/characters/veteran/veteran_effect_no_fruit_attracted.tres` | `Effect` | `no_fruit_attracted_end_of_wave` | 1 | 现有分派已覆盖 |

## 71. `character_well_rounded`
源文件 `res://items/characters/well_rounded/well_rounded_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/well_rounded/well_rounded_effect_1.tres` | `Effect` | `stat_max_hp` | 5 | 现有分派已覆盖 |
| `res://items/characters/well_rounded/well_rounded_effect_2.tres` | `Effect` | `stat_speed` | 5 | 现有分派已覆盖 |
| `res://items/characters/well_rounded/well_rounded_effect_3.tres` | `Effect` | `stat_harvesting` | 8 | 现有分派已覆盖 |

## 72. `character_wildling`
源文件 `res://items/characters/wildling/wildling_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/wildling/wildling_effect_1.tres` | `ClassBonusEffect` | `EFFECT_WEAPON_CLASS_BONUS` | 30 | 现有分派已覆盖 |
| `res://items/characters/wildling/wildling_effect_2.tres` | `Effect` | `extra_starting_weapon_choices` | 1 | 现有分派已覆盖 |
| `res://items/characters/wildling/wildling_effect_2b.tres` | `Effect` | `max_weapon_tier` | 1 | 现有分派已覆盖 |

## 73. `character_wounded`
源文件 `res://items/characters/wounded/wounded_data.tres`

| 效果源 | 类 | 键 | 值 | 分类 |
| --- | --- | --- | ---: | --- |
| `res://items/characters/wounded/wounded_effect_1.tres` | `Effect` | `die_in_one_hit` | 1 | 现有分派已覆盖 |
| `res://items/characters/wounded/wounded_effect_2.tres` | `Effect` | `item_tardigrade` | 1 | 现有分派已覆盖 |
| `res://items/characters/wounded/wounded_effect_3.tres` | `Effect` | `stat_speed` | 5 | 现有分派已覆盖 |
| `res://items/characters/wounded/wounded_effect_4.tres` | `Effect` | `stat_harvesting` | 8 | 现有分派已覆盖 |
| `res://items/characters/wounded/wounded_effect_5.tres` | `Effect` | `` | 0 | 现有分派已覆盖 |

## 第六批动态属性联动与属性成长修正实现登记

| 来源 | 运行时函数 | 行为测试 | 源码依据 |
| --- | --- | --- | --- |
| `crates_collected` | `bt_link_special_source`、`bt_loot_consumable_take` | `test_brotato_characters` 动态链接段 | `linked_stats.gd:29-68`、`main.gd:957-959` |
| `different_item`、`common_item`、`legendary_item`、`duplicate_item` | `bt_link_special_source` | `test_brotato_characters` 动态链接段 | `linked_stats.gd:53-64`、`run_data.gd:2317-2350` |
| `free_weapon_slots` | `bt_link_special_source` | `test_brotato_characters` 动态链接段 | `run_data.gd:1953-1955` |
| `item_bait` | `bt_link_special_source` | `test_brotato_characters` 动态链接段 | `linked_stats.gd:65-66`、`run_data.gd:2305-2314` |
| `pet`、`structure` | `bt_link_special_source` | `test_brotato_characters` 动态链接段 | `linked_stats.gd:34-39`、`run_data.gd:2275-2292` |
| `living_tree` | `bt_link_special_source` | `test_brotato_characters` 动态链接段 | `linked_stats.gd:46-48`、`main.gd:654`、`main.gd:1820` |
| `percent_player_missing_health` | `bt_link_special_source` | `test_brotato_characters` 动态链接段 | `linked_stats.gd:49-52`、`weapon_service.gd:540-544` |
| `stat_elemental_damage`、`structure_attack_speed`、`explosion_size` | `bt_recompute_links` | `test_brotato_characters` 动态链接段 | `linked_stats.gd:68-78` |
| `explosion_damage`、`piercing_damage`、`bounce_damage`、`damage_against_bosses` | `bt_character_apply_noncore_stat_gains`、`bt_explosion_damage`、`bt_weapon_stats`、`bt_temporal_target_damage_mult` | `test_brotato_characters` 动态链接段 | `stat_gains_modification_effect.gd:15-19`、`arms_dealer_effect_1b.tres` |
## 第七批生命与恢复机制登记

| key | 运行时函数 | 行为测试 | 源码依据 |
| --- | --- | --- | --- |
| `consumable_heal`、`consumable_heal_percent` | `bt_scalar_consumable_heal` | `test_brotato_characters` | `consumable_healing_effect.gd:5-14` |
| `lose_hp_per_second` | `bt_scalar_lose_hp_tick` | `test_brotato_characters` | `player.gd:125-126,833-839` |
| `no_heal` | `bt_scalar_heal` | `test_brotato_characters` | `player.gd:767-786` |
| `die_in_one_hit` | `bt_player_damage` | `test_brotato_characters` | `wounded_effect_1.tres`、`player.gd:411-535` |
| `dodge_cap` | `bt_apply_effect_row` | `test_brotato_characters` | `cryptid_effect_2b.tres`、`utils.gd:469-484` |
| `reload_when_pickup_gold` | `bt_weapon_gold_pickup_reload` | `test_brotato_characters` | `main.gd:817-834` |

本批其余 gap 保留，原因包括位置爆炸、燃烧效果、宠物系统、材料转生命、果实状态和武器专属效果尚未在角色运行时完成建模。
## 第七批剩余 18 个 key 复用道具侧实现登记

| key 组 | 复用函数或分派 | 测试 |
| --- | --- | --- |
| `explode_on_consumable`、`explode_on_consumable_burning`、`explode_on_overkill` | `bt_apply_effect_row`、`bt_item_expl_on_key`、`BT_ITEMSFX_PHASE` | `test_brotato_characters` |
| `fire_explosion`、`fire_puddle_on_burning_death`、`bonus_non_elemental_damage_against_burning_targets`、`burn_weapon`、`burn_weapon_give_primitive_bonus` | `bt_apply_effect_row`、`bt_set_burn_from_item` | `test_brotato_characters` |
| `convert_bonus_gold`、`crate_chance`、`increase_material_value`、`materials_as_health`、`no_cure_between_wave`、`no_fruit_attracted_end_of_wave`、`pacifist`、`percent_materials`、`poisoned_fruit`、`gold` | `bt_apply_effect_row`、`bt_scalar_gold_pickup`、`bt_progress_end_wave` | `test_brotato_characters` |

源码核对文件包括 `brotato_item_explosions.h`、`brotato_scalar_events.h`、`brotato_progression.h`、`brotato_core.h`、`weapon_service.gd`、`main.gd` 和对应角色 `.tres` 资源。


## 第八批 B 组爆炸类效果实现登记

| key | Godot 读取出处 | 模拟实现 | 行为测试与断言 |
| --- | --- | --- | --- |
| `explode_on_consumable` | `main.gd:968`, `singletons/run_data.gd:2439-2481` | `bt_apply_effect_row`, `bt_loot_consumable_take`, `bt_item_expl_on_consumable` | `explosive_character_effects` uses pickup entry and asserts offset position and area damage, with Bull control |
| `explode_on_consumable_burning` | `main.gd:969`, `singletons/run_data.gd:2439-2481`, `effects/items/item_exploding_and_burn_effect.gd:2-4` | `BT_ITEMEFF_ITEM_EXPLODING_AND_BURN` registration and explosion-pool burning data | `explosive_character_effects` asserts area damage and burning state from pickup entry |
| `explode_on_overkill` | `entities/units/enemies/enemy.gd:327-331` | `bt_apply_effect_row` registers the row and `bt_wfx_on_player_kill` applies `killing_blow >= max_health * value / 100` before `bt_item_expl_on_key` | `explosive_character_effects` covers Ogre's 200 percent threshold and death-position offset |
| `fire_explosion` | `projectiles/player_explosion.gd:42-50` | `bt_apply_effect_row` registers FireTrailEffect, explosion start emits a scaled `fire_pud_*` puddle, and the fire-puddle pool applies burning | `explosive_character_effects` advances the explosion frame and asserts puddle position, burning state, and burn damage |
