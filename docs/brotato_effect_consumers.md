# 道具与武器效果消费者

审计基于 v1.2.0.7 和提交 4dc91ae 的 1493 行效果。行号用于定位初始快照。门禁按资源路径、效果类、键和出现次数匹配登记，路径相对于 Godot 工程根目录。键省略 BT_ISTR_ 前缀。相同资源在不同武器等级中出现时分别记录。

原清单的 96 行按完整资源路径展开。初始分支另有 10 行角色效果缺少直接引用。同步到 87daeda 后，角色线补齐的 11 行计入已有。排除空键 NONE 后又检出 27 行。无运行时读取指无仿真玩法读取，依据列列出界面、文本或元数据用途。角色效果由 B 线负责，已有表示对应入口存在，角色可选范围及依赖仍由 extract_characters 单独检查。

| 类别 | 已有 | 本次实现 | 无运行时读取 | 未实现 |
| --- | ---: | ---: | ---: | ---: |
| 道具 | 0 | 22 | 11 | 0 |
| 武器 | 11 | 36 | 0 | 0 |
| 角色 | 32 | 1 | 2 | 18 |

第一批实现 35 行，第二批实现 23 行。角色列记录 87daeda 的状态，后续合并由门禁重新扫描。扫描仪资源 lifeform_scanner.tres:27 的 max_nb 为 -1。仿真沿用 BT_MAX_PENDING 的容量并按取得顺序保存诅咒和击退值，每份 2 字节，队列满时置 curse_overflow。

检查器在仿真函数体内查找非通用效果类或非空键，排除注释、字符串、预处理指令和表格。直接引用只标识候选消费者。间接读取须登记函数和测试文件，未实现行保留缺口。测试文件位于 Pufferlib/tests。

| 行 | 资源 | 效果类 | 键 | Godot 位置及依据 | 状态 | 仿真函数 | 测试文件 |
| ---: | --- | --- | --- | --- | --- | --- | --- |
| 91 | items/all/00_base_game/campfire/campfire_effect_4.tres | Effect | FOG_VISIBILITY | fog_viewport.gd:60 仅读取为玩家光源缩放，渲染之外没有玩法读取 | 无运行时读取 | — | — |
| 96 | items/all/00_base_game/candle/candle_effect_5.tres | Effect | FOG_VISIBILITY | fog_viewport.gd:60 仅读取为玩家光源缩放，渲染之外没有玩法读取 | 无运行时读取 | — | — |
| 204 | items/all/00_base_game/greek_fire/effects/greek_fire_effect_1.tres | Effect | FOG_VISIBILITY | fog_viewport.gd:60 仅读取为玩家光源缩放，渲染之外没有玩法读取 | 无运行时读取 | — | — |
| 495 | dlcs/dlc_1/items/crystal/effects/crystal_effect_0b.tres | Effect | NONE | effect.gd:70 空键直接返回，数值为零，仅提供说明文本 | 无运行时读取 | — | — |
| 503 | dlcs/dlc_1/items/fish_hook/effects/fish_hook_effect_0.tres | Effect | CURSE_LOCKED_ITEMS | base_shop.gd:1092 | 本次实现 | bt_progress_curse_locks | test_brotato_effect_consumers.cpp |
| 521 | dlcs/dlc_1/items/lantern/effects/lantern_effect_2.tres | Effect | FOG_VISIBILITY | fog_viewport.gd:60 仅读取为玩家光源缩放，渲染之外没有玩法读取 | 无运行时读取 | — | — |
| 524 | dlcs/dlc_1/items/lighthouse/effects/lighthouse_effect_2.tres | Effect | FOG_VISIBILITY | fog_viewport.gd:60 仅读取为玩家光源缩放，渲染之外没有玩法读取 | 无运行时读取 | — | — |
| 548 | dlcs/dlc_1/items/whistle/effects/whistle_effect_0.tres | Effect | LOOT_ALIEN_CHANCE | wave_manager.gd:41 | 本次实现 | bt_spawn_group | test_brotato_effect_consumers.cpp |
| 549 | dlcs/dlc_1/items/whistle/effects/whistle_effect_1.tres | Effect | LOOT_ALIEN_SPEED | enemy.gd:301 | 本次实现 | bt_enemy_slot_speed | test_brotato_effect_consumers.cpp |
| 550 | dlcs/dlc_1/items/whistle/effects/whistle_effect_2.tres | Effect | NONE | effect.gd:70 空键直接返回，数值为零，仅提供说明文本 | 无运行时读取 | — | — |
| 551 | dlcs/dlc_1/items/broken_mirror/effects/broken_mirror_effect_0.tres | Effect | NONE | effect.gd:70 空键直接返回，数值为零，仅提供说明文本 | 无运行时读取 | — | — |
| 557 | dlcs/dlc_1/items/goldfish_used/effects/goldfish_used_effect_0.tres | Effect | NONE | effect.gd:70 空键直接返回，数值为零，仅提供说明文本 | 无运行时读取 | — | — |
| 581 | items/all/02_new_dawn/hourglass/broken_hourglass_effect_1.tres | Effect | NONE | effect.gd:70 空键直接返回，数值为零，仅提供说明文本 | 无运行时读取 | — | — |
| 600 | items/all/04_primal_dread/lifeform_scanner/lifeform_scanner_effect_2.tres | Effect | ITEM_LIFEFORM_SCANNER | base_shop.gd:427 / run_data.gd:2869 | 本次实现 | bt_progress_use_scanners | test_brotato_effect_consumers.cpp |
| 602 | items/all/04_primal_dread/lifeform_scanner/used_lifeform_scanner_effect_2.tres | Effect | NONE | effect.gd:70 空键直接返回，数值为零，仅提供说明文本 | 无运行时读取 | — | — |
| 607 | items/all/04_primal_dread/fossil_left_arm/fossil_left_arm_effect_3.tres | Effect | FOSSIL_COUNT | linked_stats.gd:67 化石部件的 stat_scaled 指向 fossil_count | 本次实现 | bt_recompute_links | test_brotato_effect_consumers.cpp |
| 611 | items/all/04_primal_dread/fossil_right_arm/fossil_right_arm_effect_3.tres | Effect | FOSSIL_COUNT | linked_stats.gd:67 化石部件的 stat_scaled 指向 fossil_count | 本次实现 | bt_recompute_links | test_brotato_effect_consumers.cpp |
| 615 | items/all/04_primal_dread/fossil_left_leg/fossil_left_leg_effect_3.tres | Effect | FOSSIL_COUNT | linked_stats.gd:67 化石部件的 stat_scaled 指向 fossil_count | 本次实现 | bt_recompute_links | test_brotato_effect_consumers.cpp |
| 619 | items/all/04_primal_dread/fossil_right_leg/fossil_right_leg_effect_3.tres | Effect | FOSSIL_COUNT | linked_stats.gd:67 化石部件的 stat_scaled 指向 fossil_count | 本次实现 | bt_recompute_links | test_brotato_effect_consumers.cpp |
| 623 | items/all/04_primal_dread/fossil_tail/fossil_tail_effect_3.tres | Effect | FOSSIL_COUNT | linked_stats.gd:67 化石部件的 stat_scaled 指向 fossil_count | 本次实现 | bt_recompute_links | test_brotato_effect_consumers.cpp |
| 629 | items/all/04_primal_dread/fossil_skull/fossil_skull_effect_3.tres | Effect | FOSSIL_COUNT | linked_stats.gd:67 化石部件的 stat_scaled 指向 fossil_count | 本次实现 | bt_recompute_links | test_brotato_effect_consumers.cpp |
| 633 | items/all/04_primal_dread/fossil_spin/fossil_spine_effect_3.tres | Effect | FOSSIL_COUNT | linked_stats.gd:67 化石部件的 stat_scaled 指向 fossil_count | 本次实现 | bt_recompute_links | test_brotato_effect_consumers.cpp |
| 637 | items/all/04_primal_dread/fossil_jaw/fossil_jaw_effect_3.tres | Effect | FOSSIL_COUNT | linked_stats.gd:67 化石部件的 stat_scaled 指向 fossil_count | 本次实现 | bt_recompute_links | test_brotato_effect_consumers.cpp |
| 645 | items/all/04_primal_dread/dart_trap/dart_trap_effect_0.tres | DartTrapEffect | NONE | structure_effect.gd:31 / dart_trap.gd:20-52、72 | 本次实现 | bt_dart_trap_step | test_brotato_effect_consumers_v2.cpp |
| 649 | items/all/04_primal_dread/raptor_eye/raptor_eye_effect_0.tres | Effect | BONUS_CRIT_DAMAGE | weapon_service.gd:270 | 本次实现 | bt_ws_resolve_core | test_brotato_effect_consumers.cpp |
| 651 | items/all/04_primal_dread/pyromaniac/pyromaniac_effect_0.tres | Effect | BURNING_STACKS | unit.gd:786-797、824-842、894-900 | 本次实现 | bt_apply_burn_from | test_brotato_effect_consumers_v2.cpp |
| 655 | items/all/04_primal_dread/infected_skin/infected_skin_effect_2.tres | SpinesOnHitEffect | SPINES_ON_HIT | player.gd:918 | 本次实现 | bt_release_spines | test_brotato_effect_consumers.cpp |
| 659 | items/all/04_primal_dread/mosquitor/mosquitor_effect_0.tres | MosquitorEffect | NONE | mosquitor.gd:35、64-97 / percent_damage_taken_enemy_effect_behavior.gd:46 | 本次实现 | bt_eproj_phase | test_brotato_effect_consumers_v2.cpp |
| 668 | items/all/04_primal_dread/hungry_hungry_dinosaur/hungry_hungry_dinosaur_effect_0.tres | HungryHungryDinosaurEffect | NONE | hungry_hungry_dinosaur.gd:36-50、109-119、217-230、282-288 | 本次实现 | bt_dinosaur_attack | test_brotato_effect_consumers_v2.cpp |
| 669 | items/all/04_primal_dread/fossil_tooth/fossil_tooth_effect_0.tres | Effect | FOSSIL_COUNT | linked_stats.gd:67 化石部件的 stat_scaled 指向 fossil_count | 本次实现 | bt_recompute_links | test_brotato_effect_consumers.cpp |
| 673 | items/all/04_primal_dread/pocket_watch/pocket_watch_effect_0.tres | SlowTimeWhenBelowHpEffect | SLOW_TIME_WHEN_BELOW_HP | player.gd:597 | 本次实现 | bt_trigger_low_hp_slow | test_brotato_effect_consumers.cpp |
| 686 | items/all/04_primal_dread/failsafe_core/failsafe_core_effect_0.tres | Effect | DAMAGE_TAKEN_ON_MATERIALS | player.gd:494、631 | 本次实现 | bt_player_damage | test_brotato_effect_consumers.cpp |
| 697 | items/all/04_primal_dread/wildfire_mutation/wildfire_mutation_effect_0.tres | Effect | MUTATE_INTO_BETTER_TIER_CHANCE | run_data.gd:337-374、504-530 / dlc_2_data.gd:651-672 | 本次实现 | bt_mut_mutate_copy | test_brotato_effect_consumers_v2.cpp |
| 707 | items/characters/brawler/brawler_effect_2.tres | Effect | EXTRA_STARTING_WEAPON_CHOICES | weapon_selection.gd:185 | 已有 | bt_character_start_required_count | test_brotato_characters.cpp |
| 713 | items/characters/crazy/crazy_effect_3.tres | Effect | EXTRA_STARTING_WEAPON_CHOICES | weapon_selection.gd:185 | 已有 | bt_character_start_required_count | test_brotato_characters.cpp |
| 718 | items/characters/ranger/ranger_effect_3.tres | Effect | EXTRA_STARTING_WEAPON_CHOICES | weapon_selection.gd:185 | 已有 | bt_character_start_required_count | test_brotato_characters.cpp |
| 723 | items/characters/mage/mage_effect_3.tres | Effect | ITEM_SNAKE | run_data.gd:2382 | 已有 | bt_character_starting_apply | test_brotato_characters.cpp |
| 724 | items/characters/mage/mage_effect_3b.tres | Effect | ITEM_SCARED_SAUSAGE | run_data.gd:2382 | 已有 | bt_character_starting_apply | test_brotato_characters.cpp |
| 745 | items/characters/mutant/mutant_effect_1.tres | Effect | NEXT_LEVEL_XP_NEEDED | run_data.gd:1389 | 已有 | bt_character_next_level_xp_pct | test_brotato_characters.cpp |
| 758 | items/characters/wildling/wildling_effect_2.tres | Effect | EXTRA_STARTING_WEAPON_CHOICES | weapon_selection.gd:185 | 已有 | bt_character_start_required_count | test_brotato_characters.cpp |
| 761 | items/characters/pacifist/pacifist_effect_3.tres | Effect | ITEM_LUMBERJACK_SHIRT | run_data.gd:2382 | 已有 | bt_character_starting_apply | test_brotato_characters.cpp |
| 771 | items/characters/saver/saver_effect_3.tres | Effect | ITEM_PIGGY_BANK | run_data.gd:2382 | 已有 | bt_character_starting_apply | test_brotato_characters.cpp |
| 781 | items/characters/farmer/farmer_effect_start_with_garden.tres | Effect | ITEM_GARDEN | run_data.gd:2382 | 已有 | bt_character_starting_apply | test_brotato_characters.cpp |
| 797 | items/characters/engineer/engineer_effect_2.tres | Effect | EXTRA_STARTING_WEAPON_CHOICES | weapon_selection.gd:185 | 已有 | bt_character_start_required_count | test_brotato_characters.cpp |
| 798 | items/characters/engineer/engineer_effect_3.tres | Effect | GROUP_STRUCTURES | entity_spawner.gd:635 | 未实现 | — | — |
| 801 | items/characters/explorer/explorer_effect_1b.tres | Effect | ITEM_LUMBERJACK_SHIRT | run_data.gd:2382 | 已有 | bt_character_starting_apply | test_brotato_characters.cpp |
| 829 | items/characters/arms_dealer/arms_dealer_effect_1c.tres | Effect | ITEM_DANGEROUS_BUNNY | run_data.gd:2382 | 已有 | bt_character_starting_apply | test_brotato_characters.cpp |
| 831 | items/characters/arms_dealer/arms_dealer_effect_3.tres | Effect | DESTROY_WEAPONS | base_shop.gd:65 | 未实现 | — | — |
| 839 | items/characters/cyborg/cyborg_effect_0b.tres | Effect | WEAPON_MINIGUN_3 | run_data.gd:2389 | 已有 | bt_character_starting_apply | test_brotato_characters.cpp |
| 865 | items/characters/cryptid/cryptid_effect_1.tres | Effect | CRYPTID | main.gd:1612 | 未实现 | — | — |
| 877 | items/characters/fisherman/fisherman_effect_4a.tres | Effect | UPGRADED_BAITS | zone_service.gd:162 | 未实现 | — | — |
| 933 | items/characters/baby/effects/baby_effect_4.tres | Effect | NEXT_LEVEL_XP_NEEDED | run_data.gd:1389 | 已有 | bt_character_next_level_xp_pct | test_brotato_characters.cpp |
| 940 | items/characters/technomage/effects/technomage_effect_0.tres | Effect | ITEM_TURRET | run_data.gd:2382 | 已有 | bt_character_starting_apply | test_brotato_characters.cpp |
| 943 | items/characters/technomage/effects/technomage_effect_2.tres | Effect | NEXT_LEVEL_XP_NEEDED | run_data.gd:1389 | 已有 | bt_character_next_level_xp_pct | test_brotato_characters.cpp |
| 953 | items/characters/beast_master/beast_master_effect_4.tres | Effect | ITEM_LOOTWORM | run_data.gd:2382 | 已有 | bt_character_starting_apply | test_brotato_characters.cpp |
| 956 | items/characters/beast_master/beast_master_effect_6.tres | Effect | BEAST_MASTER_EFFECT | weapon_service.gd:674 | 未实现 | — | — |
| 958 | items/characters/beast_master/beast_master_effect_8.tres | Effect | BOOSTED_WANTED_ITEM_TAG | item_service.gd:595 | 已有 | bt_progress_roll_shop | test_brotato_weapon_shop.cpp |
| 959 | items/characters/beast_master/beastmaster_effect_start_with_rat.tres | Effect | ITEM_RATZILLA | run_data.gd:2382 | 已有 | bt_character_starting_apply | test_brotato_characters.cpp |
| 961 | items/characters/wounded/wounded_effect_2.tres | Effect | ITEM_TARDIGRADE | run_data.gd:2382 | 已有 | bt_character_starting_apply | test_brotato_characters.cpp |
| 964 | items/characters/wounded/wounded_effect_5.tres | Effect | NONE | effect.gd:70 空键直接返回，数值为零，仅提供说明文本 | 无运行时读取 | — | — |
| 965 | dlcs/dlc_1/characters/sailor/effects/sailor_effect_1.tres | Effect | WEAPON_CLASS_NAVAL | curse_enemy_effect_behavior.gd:14 | 未实现 | — | — |
| 971 | dlcs/dlc_1/characters/curious/effects/curious_effect_0.tres | Effect | ITEM_SPYGLASS | run_data.gd:2382 | 已有 | bt_character_starting_apply | test_brotato_characters.cpp |
| 972 | dlcs/dlc_1/characters/curious/effects/curious_effect_0b.tres | Effect | EXTRA_LOOT_ALIENS | wave_manager.gd:58 | 未实现 | — | — |
| 973 | dlcs/dlc_1/characters/curious/effects/curious_effect_1.tres | Effect | STRONGER_LOOT_ALIENS_ON_KILL | enemy.gd:75 | 未实现 | — | — |
| 977 | dlcs/dlc_1/characters/builder/effects/builder_effect_0a.tres | Effect | ITEM_BUILDER_TURRET_0 | run_data.gd:2382 | 已有 | bt_character_starting_apply | test_brotato_characters.cpp |
| 978 | dlcs/dlc_1/characters/builder/effects/builder_effect_0b.tres | Effect | MAX_TURRET_COUNT | entity_spawner.gd:618 | 未实现 | — | — |
| 989 | dlcs/dlc_1/characters/captain/effects/captain_effect_4.tres | Effect | NEXT_LEVEL_XP_NEEDED | run_data.gd:1389 | 已有 | bt_character_next_level_xp_pct | test_brotato_characters.cpp |
| 993 | dlcs/dlc_1/characters/creature/effects/creature_effect_2a.tres | Effect | ITEM_FISH_HOOK | run_data.gd:2397 | 已有 | bt_character_starting_apply | test_brotato_characters.cpp |
| 1000 | dlcs/dlc_1/characters/chef/effects/chef_effect_2c.tres | Effect | ITEM_SCARED_SAUSAGE | run_data.gd:2382 | 已有 | bt_character_starting_apply | test_brotato_characters.cpp |
| 1007 | dlcs/dlc_1/characters/druid/effects/druid_effect_3.tres | Effect | POISONED_FRUIT | dlc_1_data.gd:31 | 已有 | bt_loot_consumable_for_tier | test_brotato_characters.cpp |
| 1017 | dlcs/dlc_1/characters/gangster/effects/gangster_effect_0.tres | Effect | ITEM_STEALS | base_shop.gd:57 | 未实现 | — | — |
| 1018 | dlcs/dlc_1/characters/gangster/effects/gangster_effect_0b.tres | Effect | ITEM_STEALS_SPAWNS_RANDOM_ELITE | shop_item.gd:314 | 未实现 | — | — |
| 1019 | dlcs/dlc_1/characters/gangster/effects/gangster_effect_1.tres | Effect | STRONGER_ELITES_ON_KILL | boss.gd:38 | 未实现 | — | — |
| 1021 | dlcs/dlc_1/characters/gangster/effects/gangster_effect_5.tres | Effect | DISABLE_ITEM_LOCKING | shop_item.gd:131 | 已有 | bt_wshop_toggle_lock | test_brotato_weapon_shop.cpp |
| 1022 | dlcs/dlc_1/characters/gangster/effects/gangster_effect_0c.tres | Effect | LOCK | item_service.gd:620 通过 remove_shop_items 读取 | 已有 | bt_loot_item_removed_from_shop | test_brotato_weapon_shop.cpp |
| 1023 | dlcs/dlc_1/characters/diver/effects/diver_effect_0.tres | Effect | WEAPON_HARPOON_GUN_2 | run_data.gd:2389 | 已有 | bt_character_starting_apply | test_brotato_characters.cpp |
| 1024 | dlcs/dlc_1/characters/diver/effects/diver_effect_1.tres | Effect | WEAPON_HARPOON_GUN | item_service.gd:1083 | 未实现 | — | — |
| 1050 | items/characters/veteran/veteran_effect_more_horde.tres | Effect | MORE_HORDE | run_data.gd:1190 | 未实现 | — | — |
| 1056 | items/characters/archaeologist/archaeologist_effect_crate_recycling.tres | Effect | ITEM_BOX_RECYCLING_GAINS | item_service.gd:1125 | 已有 | bt_progress_crate_recycle | test_brotato_progression.cpp |
| 1062 | items/characters/droid/droid_effect_meca_parts_on_level_up.tres | Effect | MECA_PARTS_ON_LEVEL_UP | main.gd:1156 | 未实现 | — | — |
| 1064 | items/characters/droid/droid_effect_no_level_upgrades.tres | Effect | NO_LEVEL_UPGRADES | main.gd:1145 | 未实现 | — | — |
| 1066 | items/characters/time_shifter/time_shifter_effect_5.tres | Effect | TIME_SHIFT_ON_HIT | player.gd:575,607-608,1317-1326，player.tscn:1402-1404，entity_service.gd:13-33 | 本次实现 | bt_player_damage | test_brotato_time_shift.cpp |
| 1067 | items/characters/time_shifter/time_shifter_effect_7.tres | Effect | EFFECT_MIXING_UP_WAVE | zone_service.gd:130 | 未实现 | — | — |
| 1077 | items/characters/caveman/caveman_effect_1.tres | Effect | FOG_OF_WAR_PERMANENT | main.gd:252 / run_data.gd:2044 | 未实现 | — | — |
| 1078 | items/characters/caveman/caveman_effect_5.tres | Effect | BURN_WEAPON | dlc_2_data.gd:77 仅在变异排除表列出，run_data.gd:2044 的武器回收读取 fog_of_war_permanent | 无运行时读取 | — | — |
| 1099 | items/characters/survivor/survivor_effect_extra_starting_weapon.tres | Effect | EXTRA_STARTING_WEAPON_CHOICES | weapon_selection.gd:185 | 已有 | bt_character_start_required_count | test_brotato_characters.cpp |
| 1176 | weapons/ranged/taser/taser_effect_1.tres | SlowInZoneEffect | EFFECT_SLOW_IN_ZONE | slow_in_zone_effect.gd:2 标记继承 NullEffect，减速来自投射物 SlowHitbox | 已有 | bt_wproj_slow | test_brotato_weapon_ranged.cpp |
| 1179 | weapons/ranged/taser/taser_effect_1.tres | SlowInZoneEffect | EFFECT_SLOW_IN_ZONE | slow_in_zone_effect.gd:2 标记继承 NullEffect，减速来自投射物 SlowHitbox | 已有 | bt_wproj_slow | test_brotato_weapon_ranged.cpp |
| 1180 | weapons/ranged/taser/taser_effect_1.tres | SlowInZoneEffect | EFFECT_SLOW_IN_ZONE | slow_in_zone_effect.gd:2 标记继承 NullEffect，减速来自投射物 SlowHitbox | 已有 | bt_wproj_slow | test_brotato_weapon_ranged.cpp |
| 1267 | weapons/ranged/taser/taser_effect_1.tres | SlowInZoneEffect | EFFECT_SLOW_IN_ZONE | slow_in_zone_effect.gd:2 标记继承 NullEffect，减速来自投射物 SlowHitbox | 已有 | bt_wproj_slow | test_brotato_weapon_ranged.cpp |
| 1343 | weapons/ranged/rail_gun/1/rail_gun_1_effect.tres | PlayerNoHitEffect | EFFECT_NO_HIT_BOOST | railgun.gd:74、86 | 本次实现 | bt_ws_resolve_core | test_brotato_effect_consumers.cpp |
| 1344 | weapons/ranged/rail_gun/2/rail_gun_2_effect.tres | PlayerNoHitEffect | EFFECT_NO_HIT_BOOST | railgun.gd:74、86 | 本次实现 | bt_ws_resolve_core | test_brotato_effect_consumers.cpp |
| 1345 | weapons/ranged/rail_gun/3/rail_gun_3_effect.tres | PlayerNoHitEffect | EFFECT_NO_HIT_BOOST | railgun.gd:74、86 | 本次实现 | bt_ws_resolve_core | test_brotato_effect_consumers.cpp |
| 1346 | weapons/ranged/rail_gun/4/rail_gun_4_effect.tres | PlayerNoHitEffect | EFFECT_NO_HIT_BOOST | railgun.gd:74、86 | 本次实现 | bt_ws_resolve_core | test_brotato_effect_consumers.cpp |
| 1392 | dlcs/dlc_1/weapons/ranged/flute/1/flute_effect_0.tres | NullCharmEffect | NONE | charm_enemy_effect_behavior.gd:59 通过 custom_key 读取 | 已有 | bt_wfx_charm_roll | test_brotato_player_weapon_effects.cpp |
| 1393 | dlcs/dlc_1/weapons/ranged/flute/2/flute_2_effect_0.tres | NullCharmEffect | NONE | charm_enemy_effect_behavior.gd:59 通过 custom_key 读取 | 已有 | bt_wfx_charm_roll | test_brotato_player_weapon_effects.cpp |
| 1394 | dlcs/dlc_1/weapons/ranged/flute/3/flute_3_effect_0.tres | NullCharmEffect | NONE | charm_enemy_effect_behavior.gd:59 通过 custom_key 读取 | 已有 | bt_wfx_charm_roll | test_brotato_player_weapon_effects.cpp |
| 1395 | dlcs/dlc_1/weapons/ranged/flute/4/flute_4_effect_0.tres | NullCharmEffect | NONE | charm_enemy_effect_behavior.gd:59 通过 custom_key 读取 | 已有 | bt_wfx_charm_roll | test_brotato_player_weapon_effects.cpp |
| 1407 | dlcs/dlc_1/weapons/ranged/harpoon_gun/harpoon_gun_effect.tres | SlowInZoneEffect | EFFECT_SLOW_IN_ZONE | slow_in_zone_effect.gd:2 标记继承 NullEffect，减速来自投射物 SlowHitbox | 已有 | bt_wproj_slow | test_brotato_weapon_ranged.cpp |
| 1408 | dlcs/dlc_1/weapons/ranged/harpoon_gun/harpoon_gun_effect.tres | SlowInZoneEffect | EFFECT_SLOW_IN_ZONE | slow_in_zone_effect.gd:2 标记继承 NullEffect，减速来自投射物 SlowHitbox | 已有 | bt_wproj_slow | test_brotato_weapon_ranged.cpp |
| 1409 | dlcs/dlc_1/weapons/ranged/harpoon_gun/harpoon_gun_effect.tres | SlowInZoneEffect | EFFECT_SLOW_IN_ZONE | slow_in_zone_effect.gd:2 标记继承 NullEffect，减速来自投射物 SlowHitbox | 已有 | bt_wproj_slow | test_brotato_weapon_ranged.cpp |
| 1417 | weapons/ranged/sticky_grenade/1/sticky_grenade_effect_0.tres | DelayedExplodingEffect | EFFECT_EXPLODE | grenade_mine_projectile.gd:22-104、126-204、214-238 | 本次实现 | bt_grenade_step | test_brotato_effect_consumers_v2.cpp |
| 1418 | weapons/ranged/sticky_grenade/2/sticky_grenade_2_effect_0.tres | DelayedExplodingEffect | EFFECT_EXPLODE | grenade_mine_projectile.gd:22-104、126-204、214-238 | 本次实现 | bt_grenade_step | test_brotato_effect_consumers_v2.cpp |
| 1419 | weapons/ranged/sticky_grenade/3/sticky_grenade_3_effect_0.tres | DelayedExplodingEffect | EFFECT_EXPLODE | grenade_mine_projectile.gd:22-104、126-204、214-238 | 本次实现 | bt_grenade_step | test_brotato_effect_consumers_v2.cpp |
| 1420 | weapons/ranged/sticky_grenade/4/sticky_grenade_4_effect_0.tres | DelayedExplodingEffect | EFFECT_EXPLODE | grenade_mine_projectile.gd:22-104、126-204、214-238 | 本次实现 | bt_grenade_step | test_brotato_effect_consumers_v2.cpp |
| 1421 | weapons/ranged/molotov/1/molotov_effect_0.tres | FirePuddleOnHitEffect | FIRE_PUDDLE_ON_HIT | molotov_projectile.gd:28 | 本次实现 | bt_wproj_fire_puddle | test_brotato_effect_consumers.cpp |
| 1423 | weapons/ranged/molotov/2/molotov_2_effect_0.tres | FirePuddleOnHitEffect | FIRE_PUDDLE_ON_HIT | molotov_projectile.gd:28 | 本次实现 | bt_wproj_fire_puddle | test_brotato_effect_consumers.cpp |
| 1425 | weapons/ranged/molotov/3/molotov_3_effect_0.tres | FirePuddleOnHitEffect | FIRE_PUDDLE_ON_HIT | molotov_projectile.gd:28 | 本次实现 | bt_wproj_fire_puddle | test_brotato_effect_consumers.cpp |
| 1427 | weapons/ranged/molotov/4/molotov_4_effect_0.tres | FirePuddleOnHitEffect | FIRE_PUDDLE_ON_HIT | molotov_projectile.gd:28 | 本次实现 | bt_wproj_fire_puddle | test_brotato_effect_consumers.cpp |
| 1433 | weapons/ranged/tranq_rifle/2/tranq_rifle_2_effect_0.tres | SlowAreaOnHitEffect | SLOW_AREA_ON_HIT | enemy.gd:379 | 本次实现 | bt_weapon_slow_on_hit | test_brotato_effect_consumers.cpp |
| 1434 | weapons/ranged/tranq_rifle/3/tranq_rifle_3_effect_0.tres | SlowAreaOnHitEffect | SLOW_AREA_ON_HIT | enemy.gd:379 | 本次实现 | bt_weapon_slow_on_hit | test_brotato_effect_consumers.cpp |
| 1435 | weapons/ranged/tranq_rifle/4/tranq_rifle_4_effect_0.tres | SlowAreaOnHitEffect | SLOW_AREA_ON_HIT | enemy.gd:379 | 本次实现 | bt_weapon_slow_on_hit | test_brotato_effect_consumers.cpp |
| 1436 | weapons/melee/whip/1/whip_1_effect_slow.tres | WeaponTimedSlowOnHitEffect | TIMED_SLOW_ON_HIT | enemy.gd:381 | 本次实现 | bt_weapon_slow_on_hit | test_brotato_effect_consumers.cpp |
| 1437 | weapons/melee/cestus/2/cestus_2_effect_0.tres | WeaponDamageMultiplierIfStatEffect | NONE | weapon_service.gd:204 | 本次实现 | bt_ws_resolve_core | test_brotato_effect_consumers.cpp |
| 1438 | weapons/melee/cestus/3/cestus_3_effect_0.tres | WeaponDamageMultiplierIfStatEffect | NONE | weapon_service.gd:204 | 本次实现 | bt_ws_resolve_core | test_brotato_effect_consumers.cpp |
| 1439 | weapons/melee/cestus/4/cestus_4_effect_0.tres | WeaponDamageMultiplierIfStatEffect | NONE | weapon_service.gd:204 | 本次实现 | bt_ws_resolve_core | test_brotato_effect_consumers.cpp |
| 1440 | weapons/melee/whip/2/whip_2_effect_slow.tres | WeaponTimedSlowOnHitEffect | TIMED_SLOW_ON_HIT | enemy.gd:381 | 本次实现 | bt_weapon_slow_on_hit | test_brotato_effect_consumers.cpp |
| 1441 | weapons/melee/whip/3/whip_3_effect_slow.tres | WeaponTimedSlowOnHitEffect | TIMED_SLOW_ON_HIT | enemy.gd:381 | 本次实现 | bt_weapon_slow_on_hit | test_brotato_effect_consumers.cpp |
| 1442 | weapons/melee/whip/4/whip_4_effect_slow.tres | WeaponTimedSlowOnHitEffect | TIMED_SLOW_ON_HIT | enemy.gd:381 | 本次实现 | bt_weapon_slow_on_hit | test_brotato_effect_consumers.cpp |
| 1443 | weapons/melee/crowbar/1/crowbar_effect_0.tres | SpawnStructureEveryKilledEnemiesEffect | SPAWN_STRUCTURE_EVERY_KILLED_ENEMIES | weapon.gd:234-243 | 本次实现 | bt_melee_hit_enemy | test_brotato_effect_consumers_v2.cpp |
| 1446 | weapons/melee/crowbar/2/crowbar_2_effect_0.tres | SpawnStructureEveryKilledEnemiesEffect | SPAWN_STRUCTURE_EVERY_KILLED_ENEMIES | weapon.gd:234-243 | 本次实现 | bt_melee_hit_enemy | test_brotato_effect_consumers_v2.cpp |
| 1449 | weapons/melee/crowbar/3/crowbar_3_effect_0.tres | SpawnStructureEveryKilledEnemiesEffect | SPAWN_STRUCTURE_EVERY_KILLED_ENEMIES | weapon.gd:234-243 | 本次实现 | bt_melee_hit_enemy | test_brotato_effect_consumers_v2.cpp |
| 1452 | weapons/melee/crowbar/4/crowbar_4_effect_0.tres | SpawnStructureEveryKilledEnemiesEffect | SPAWN_STRUCTURE_EVERY_KILLED_ENEMIES | weapon.gd:234-243 | 本次实现 | bt_melee_hit_enemy | test_brotato_effect_consumers_v2.cpp |
| 1455 | weapons/melee/awl/1/awl_effect_0.tres | DartTrapEffect | NONE | structure_effect.gd:31 / dart_trap.gd:20-52、72 | 本次实现 | bt_dart_trap_step | test_brotato_effect_consumers_v2.cpp |
| 1456 | weapons/melee/awl/2/awl_2_effect_0.tres | DartTrapEffect | NONE | structure_effect.gd:31 / dart_trap.gd:20-52、72 | 本次实现 | bt_dart_trap_step | test_brotato_effect_consumers_v2.cpp |
| 1457 | weapons/melee/awl/3/awl_3_effect_0.tres | DartTrapEffect | NONE | structure_effect.gd:31 / dart_trap.gd:20-52、72 | 本次实现 | bt_dart_trap_step | test_brotato_effect_consumers_v2.cpp |
| 1458 | weapons/melee/awl/4/awl_4_effect_0.tres | DartTrapEffect | NONE | structure_effect.gd:31 / dart_trap.gd:20-52、72 | 本次实现 | bt_dart_trap_step | test_brotato_effect_consumers_v2.cpp |
| 1459 | weapons/melee/light_saber/3/light_saber_3_effect_0.tres | DeflectProjectilesEffect | NONE | light_saber.gd:16、44-54、95-136 | 本次实现 | bt_saber_deflect | test_brotato_effect_consumers_v2.cpp |
| 1460 | weapons/melee/light_saber/4/light_saber_4_effect_0.tres | DeflectProjectilesEffect | NONE | light_saber.gd:16、44-54、95-136 | 本次实现 | bt_saber_deflect | test_brotato_effect_consumers_v2.cpp |
| 1485 | weapons/melee/shovel/1/shovel_1_effect_dig.tres | CrateDigChanceEffect | NONE | shovel.gd:5-14 / crate_dig_chance_effect.gd:10-11 / main.gd:719-760 | 本次实现 | bt_melee_hit_enemy | test_brotato_effect_consumers_v2.cpp |
| 1486 | weapons/melee/shovel/2/shovel_2_effect_dig.tres | CrateDigChanceEffect | NONE | shovel.gd:5-14 / crate_dig_chance_effect.gd:10-11 / main.gd:719-760 | 本次实现 | bt_melee_hit_enemy | test_brotato_effect_consumers_v2.cpp |
| 1487 | weapons/melee/shovel/3/shovel_3_effect_dig.tres | CrateDigChanceEffect | NONE | shovel.gd:5-14 / crate_dig_chance_effect.gd:10-11 / main.gd:719-760 | 本次实现 | bt_melee_hit_enemy | test_brotato_effect_consumers_v2.cpp |
| 1488 | weapons/melee/shovel/4/shovel_4_effect_dig.tres | CrateDigChanceEffect | NONE | shovel.gd:5-14 / crate_dig_chance_effect.gd:10-11 / main.gd:719-760 | 本次实现 | bt_melee_hit_enemy | test_brotato_effect_consumers_v2.cpp |
