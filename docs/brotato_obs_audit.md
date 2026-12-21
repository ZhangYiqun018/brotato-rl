# Brotato 观测完整性审计（v6 -> v7，F4）

本审计对照 Brotato v1.2.0.7 反编译工程（`E:\brotato-work\game\v1.2.0.7\recovered`）中的全部玩家可见 UI 与战斗实体状态，逐项核对当前观测 v6（`BT_OBS_SIZE = 489`，见 `Pufferlib/ocean/brotato/brotato_state.h`、`brotato_core.h`、`brotato_weapon_observe.h` 与真机桥接 `rl_obs.gd`）的覆盖完整性。

## 一、审计汇总

- **审计信息项总数**：87 项（表 2.1–2.11 逐行统计；前版摘要曾误记为 76 项 / 中影响 22 项，本版已按实际表格行数校准）
  - **已在 v6 观测中（完整覆盖）**：40 项
  - **v6 缺失或存在信息截断（共 47 项）**：
    - **高影响（High）**：13 项（观测 v7 已全部实现 H1–H13）
    - **中影响（Medium）**：19 项（其中 P1 6 项 `W12`/`E10`/`T01`/`U05`/`U06`/`S10` 与 DLC2 机械化动作所需 4 项 `P12`/`SH11`/`W13`/`U07` 均已合入 v7 终版，共新增 **248 维**，最终冻结维度 `489 -> 737`；其余 9 项见第 4 节）
    - **低影响（Low）**：15 项

---

## 二、逐项观测完整性审计表

> 注：“是否在 v6 中”列标明 `是` / `部分` / `否`；已有项列出 v6 索引与归一化方式；缺失或部分项标明缺失时的决策影响等级（高/中/低）及理由。所有源码路径相对于 `v1.2.0.7/recovered`。

### 2.1 全部 Stat（当前值与上限）

| 编号 | 信息项 | Godot 来源（文件:行号） | 是否在 v6 中（索引与编码） | 缺失影响 | 理由 |
|---|---|---|---|---|---|
| S01 | `stat_max_hp`（最大生命当前值） | `ui/menus/shop/stats_container.tscn:94-101`, `stat_container.gd:36-40`, `singletons/run_data.gd:301` | 是：`obs[1] = max_hp / 64`（已按 `hp_cap` 截断） | — | 已完整观测 |
| S02 | `stat_hp_regeneration`（生命再生） | `ui/menus/shop/stats_container.tscn:103-110`, `stat_container.gd:36-40` | 是：`obs[2] = regen / 30` | — | 已完整观测 |
| S03 | `stat_armor`（护甲） | `ui/menus/shop/stats_container.tscn:193-200`, `stat_container.gd:36-40` | 是：`obs[3] = stat_armor / 20` | — | 已完整观测 |
| S04 | `stat_luck`（幸运） | `ui/menus/shop/stats_container.tscn:220-227`, `stat_container.gd:36-40` | 是：`obs[162] = luck / 100` | — | 已完整观测 |
| S05 | `stat_harvesting`（收获） | `ui/menus/shop/stats_container.tscn:229-236`, `stat_container.gd:36-40` | 是：`obs[161] = harvest / 100` | — | 已完整观测 |
| S06 | 其余 13 项一级主属性（`stat_speed`、`stat_dodge`、`stat_percent_damage`、`stat_melee_damage`、`stat_ranged_damage`、`stat_elemental_damage`、`stat_attack_speed`、`stat_crit_chance`、`stat_engineering`、`stat_lifesteal`、`stat_range`、`stat_curse`、`stat_evolution`） | `ui/menus/shop/stats_container.tscn:112-218`, `stats_container.gd:44-60`, `stat_container.gd:36-68`, `singletons/player_run_data.gd:444-462` | 否（仅武器槽间接暴露单武器 `crit_chance` 与 `max_range`，空手/无武器或非武器流派全盲） | **高（H1）** | 一级主属性直接决定全角色升级选卡、商店构建取舍、吸血/闪避/速度走位决策与 DLC1 诅咒/DLC2 进化阵营控制 |
| S07 | 主属性上限（`dodge_cap`、`hp_cap`、`speed_cap`） | `ui/menus/shop/stat_container.gd:44-57`, `singletons/utils.gd:520-536`, `singletons/player_run_data.gd:476-481` | 否 | **高（H2）** | `dodge_cap` 默认 60%（幽灵 90%），溢出浪费经济；手铐锁 `hp_cap`、镣铐锁 `speed_cap`，不知上限会反复购买无效升级/道具 |
| S08 | 其余主属性上限（`crit_chance_cap`、`curse_cap`） | `ui/menus/shop/stat_container.gd:58-64`, `singletons/player_run_data.gd:480-481` | 否 | 低 | `crit_chance_cap` 默认 `1e9` 且无常规生产者；`curse_cap` 恒为 0 下限，对常规决策影响小 |
| S09 | 隐藏核心属性（`stat_accuracy`、`stat_crit_damage`） | `brotato_upgrades.h:47-52`, `weapons/weapon_stats/weapon_stats.gd:6-8` | 否 | 低 | 不在主属性面板显示，玩家层无有效生产者 |
| S10 | 二级属性：战斗核心组（`pickup_range`、`explosion_damage`、`explosion_size`、`bounce`、`piercing`、`piercing_damage`、`damage_against_bosses`、`consumable_heal`、`knockback`） | `ui/menus/shop/stats_container.tscn:246-346`, `secondary_stat_container.gd:21-39` | 否（部分可由 294 道具持有数间接推断） | 中 | 爆炸/穿透/弹射/拾取范围/Boss 增伤影响流派配装与走位拾取半径，但大部分可从已观测道具数与角色 ID 近似推断 |
| S11 | 二级属性：经济与波次修正组（`xp_gain`、`heal_when_pickup_gold`、`items_price`、`reroll_price`、`chance_double_gold`、`free_rerolls`、`trees`、`number_of_enemies`、`enemy_speed` 及其下限 `-75`、`structure_attack_speed`、`structure_range`、`burning_cooldown_reduction`、`burning_spread`） | `ui/menus/shop/stats_container.tscn:251-390`, `secondary_stat_container.gd:26-36` | 否（`items_price`/`reroll_price`/`free_rerolls` 已反映在商店实际报价中） | 低 | 价格类已由商店实价体现，其余可通过持有道具数与角色 ID 推断，直接决策增益较低 |

### 2.2 玩家 HUD 与生存状态

| 编号 | 信息项 | Godot 来源（文件:行号） | 是否在 v6 中（索引与编码） | 缺失影响 | 理由 |
|---|---|---|---|---|---|
| P01 | 当前血量比例 | `ui/hud/player_ui_elements.gd:46-54`, `singletons/run_data.gd:295-298` | 是：`obs[0] = hp / max_hp`（商店为 1.0） | — | 已完整观测 |
| P02 | 玩家坐标 `(px, py)` | `entities/units/player/player.gd`, `rl_obs.gd:1049-1051` | 是：`obs[4] = px / 2048`, `obs[5] = py / 1536` | — | 已完整观测 |
| P03 | 受击无敌帧状态（`iframe`） | `entities/units/player/player.gd:425-438`, `rl_obs.gd:1062-1066` | 是：`obs[6] = iframe > 0 ? 1 : 0` | — | 已完整观测 |
| P04 | 当前阶段（战斗/商店/升级） | `main.gd`, `ui/menus/shop/base_shop.gd`, `upgrades_ui.gd` | 是：`obs[7] = phase (0/1/2)` | — | 已完整观测 |
| P05 | 当前材料（金币） | `ui/hud/player_ui_elements.gd:59`, `singletons/run_data.gd` | 是：`obs[8] = materials / 100` | — | 已完整观测 |
| P06 | 玩家等级与当前经验进度 | `ui/hud/player_ui_elements.gd:57-58` | 是：`obs[9] = level / 20`, `obs[10] = xp / xp_need` | — | 已完整观测 |
| P07 | 角色身份与武器槽上限 | `ui/menus/shop/player_gear_container.gd`, `singletons/player_run_data.gd:492` | 是：`obs[139] = char_id + 1`, `obs[140] = slot_limit / 6` | — | 已完整观测 |
| P08 | 全部 294 种道具持有数量 | `ui/menus/shop/inventory_container.gd`, `singletons/run_data.gd` | 是：`obs[174..467] = owned / (owned + 4)` | — | 已完整观测 |
| P09 | 受击保护剩余次数（水熊虫 `hit_protection`） | `ui/hud/player_ui_elements.gd:55-64`, `ui/hud/ui_hit_protection.gd:12-13`, `entities/units/player/player.gd:32,110,305-308` | 否（仅 `item_owned[tardigrade]` 可见持有数，不知本波剩余层数） | **高（H3）** | 剩余护盾层数直接决定高波次能否硬抗拾取宝箱/果子与走位容错边界 |
| P10 | 待领奖金池（`bonus_gold` 钱袋） | `main.gd:100,212`, `ui/hud/ui_bonus_gold.gd:10-14` | 否 | 中 | 决定前期/中期是否更积极击杀刷双倍金币及评估下波实际资金 |
| P11 | 玩家酸液 DOT / 汽油减速状态 | `entities/gpe/acid_puddle/acid_puddle.gd:40-48`, `petrol_puddle.gd:36-43` | 否 | 中 | 仅 DLC2 进化波次触发，影响低血保命与拉扯速度判断 |
| P12 | 机械零件数（`meca_parts`）与待处理突变 | `ui/menus/shop/meca_parts_ui.gd:1-58`, `singletons/player_run_data.gd` | 否 | 中 | 决定 DLC2 武器机械化与拆解决策（当前导出工件中 DLC2 机械化动作尚未开放，开放时需升为高） |

### 2.3 武器（已装备 6 槽位）

| 编号 | 信息项 | Godot 来源（文件:行号） | 是否在 v6 中（索引与编码） | 缺失影响 | 理由 |
|---|---|---|---|---|---|
| W01 | 武器 ID（按稀有度唯一） | `weapons/weapon.gd`, `items/global/weapon_data.gd:1-15` | 是：`obs[79+8i]` (lo) + `obs[473+i]` (hi) | — | 已完整观测（嵌入查表） |
| W02 | 武器稀有度（tier） | `items/global/item_parent_data.gd:11` | 是：`obs[80+8i] = tier / 4` | — | 已完整观测 |
| W03 | 武器近战/远程类型（`WeaponData.Type`） | `items/global/weapon_data.gd:4,8` | 是：`obs[81+8i] = kind (0/1)` | — | 已完整观测 |
| W04 | 武器当前冷却进度比例 | `weapons/weapon.gd`, `weapons/weapon_stats/weapon_stats.gd:4` | 是：`obs[82+8i] = clamp(cd_left / cd, 0, 1)`（商店为 0） | — | 已完整观测 |
| W05 | 武器有效单次伤害 | `weapons/weapon_stats/weapon_stats.gd:5,127-166` | 是：`obs[83+8i] = damage * 0.1` | — | 已完整观测 |
| W06 | 武器有效最大射程 | `weapons/weapon_stats/weapon_stats.gd:10,111-124` | 是：`obs[84+8i] = max_range / 2048` | — | 已完整观测 |
| W07 | 武器有效暴击率 | `weapons/weapon_stats/weapon_stats.gd:7,69-71` | 是：`obs[85+8i] = crit_chance` | — | 已完整观测 |
| W08 | 武器诅咒标记 | `weapons/weapon.gd:36`, `items/global/item_parent_data.gd:20` | 是：`obs[86+8i] = is_cursed (0/1)` | — | 已完整观测 |
| W09 | 武器实际冷却周期时长（有效 `cooldown` ticks） | `weapons/weapon_stats/weapon_stats.gd:4,74-80` | 否（仅有剩余比例） | 中 | 结合攻速与武器 ID 可推算，但缺少显式数值增加商店比较 DPS 的难度 |
| W10 | 武器伤害缩放类型（`scaling_stats`）、投射物数、穿透/弹射/击退/吸血/暴击倍率、最小射程 | `weapons/weapon_stats/weapon_stats.gd:6-16,44-61,127-189`, `items/global/weapon_data.gd:48-61` | 否（静态属性隐含于 `wpn_emb`） | 中 | 武器 ID 已通过 `wpn_emb` 嵌入；若主属性（H1）补齐，动态缩放可由网络结合武器嵌入推断 |
| W11 | 武器套装羁绊计数（Weapon Sets） | `ui/menus/shop/synergy_container.gd:12-33`, `items/global/weapon_data.gd:9` | 否（可从 6 槽武器 ID 推导） | 中 | 显式计数有助于买装凑 2/4/6 羁绊，但可从已嵌入的 6 把武器 ID 学得 |
| W12 | 武器是否可继续合成升级（`upgrades_into != NONE && tier < max_weapon_tier`） | `items/global/weapon_data.gd:12`, `ui/menus/shop/item_popup.gd` | 否 | 中 | `export_policy.py` 中唯一剩余的未观测动作合法性条件，决定满级或受限武器合成是否空操作 |
| W13 | 武器机械化状态（`is_meca`, `meca_rank`, `meca_power`, 机械化预览双选项） | `items/global/weapon_data.gd:16-17`, `ui/menus/shop/item_popup.gd:417-435` | 否 | 中 | 仅 DLC2 机械化系统需要，需与机械化动作解禁同步开放 |

### 2.4 商店报价与交互状态

| 编号 | 信息项 | Godot 来源（文件:行号） | 是否在 v6 中（索引与编码） | 缺失影响 | 理由 |
|---|---|---|---|---|---|
| SH01 | 商店报价种类（空/道具/武器）与唯一 ID | `ui/menus/shop/shop_item.gd:20,261`, `shop_items_container.gd` | 是：`obs[127+3i]` (kind), `obs[128+3i]` (id_lo), `obs[479+i]` (id_hi) | — | 已完整观测 |
| SH02 | 商店报价精确价格与货币类型（金币/HP） | `ui/menus/shop/shop_item.gd:22,179-184,263-271` | 是：`obs[141]` (currency_is_hp), `obs[142+4i]` (price), `obs[12+4i]` | — | 已完整观测 |
| SH03 | 商店报价可买性（资格/买得起/购买延迟） | `ui/menus/shop/shop_items_container.gd:56-135` | 是：`obs[143+4i]` (eligible), `obs[144+4i]` (affordable), `obs[145+4i]` (buyable) | — | 已完整观测 |
| SH04 | 商店报价诅咒标记 | `ui/menus/shop/item_description.gd:111`, `item_parent_data.gd:20` | 是：`obs[129+3i] = is_cursed` | — | 已完整观测 |
| SH05 | 商店报价是否锁定 | `ui/menus/shop/shop_item.gd:23,332-360` | 是：`obs[165..168] = shop_locked[0..3]` | — | 已完整观测 |
| SH06 | 商店偷窃次数与各槽被抓概率（Gangster） | `ui/menus/shop/base_shop.gd:57,698-729`, `shop_item.gd:302-312` | 是：`obs[484]` (steals), `obs[485..488]` (caught_chance) | — | 已完整观测 |
| SH07 | 商店刷新价格、免费刷新、可刷新标记 | `ui/menus/shop/base_shop.gd:400-410,479-483` | 是：`obs[158..160]` | — | 已完整观测 |
| SH08 | 禁用令牌（Ban Tokens）余量 | `ui/menus/shop/shop_item.gd:149-158` | 是：`obs[468] = ban_tokens / 8` | — | 已完整观测 |
| SH09 | 道具报价稀有度与主属性摘要 | `ui/menus/shop/item_description.gd:109`, `shop_item.gd:368-378` | 部分：`obs[11+4i]` (tier/4), `obs[13+4i]` (dom/10), `obs[14+4i]` (mag) 仅覆盖道具，武器槽回退空编码 | 低 | 武器与道具均有唯一 ID 嵌入（`wpn_emb`/`item_emb`），稀有度隐含在 per-tier 武器 ID 中 |
| SH10 | 商店报价标签（道具 `tags` / `PET` / `STRUCTURE` / `UNIQUE` / 武器套装标签） | `ui/menus/shop/item_description.gd:136-189`, `tags_container.gd:12-30`, `synergy_container.gd:12-33` | 否（静态属性隐含于 `item_emb`/`wpn_emb`） | 低 | 每件道具/武器标签为静态表属性，可由已有 ID 嵌入学习 |
| SH11 | 商店机械化报价、拆解价格与双 `EffectOption` 预览（DLC2） | `ui/menus/shop/shop_item.gd:160-258` | 否 | 中 | 需在 DLC2 机械化与拆解动作解禁时一并观测 |
| SH12 | 商店镜像复制数 / 限购余量提示 | `ui/menus/shop/shop_item.gd:273-295`, `item_description.gd:166-175` | 否 | 低 | 可从已有 `item_owned[294]` 与镜像持有数推导 |

### 2.5 升级选项与宝箱结算界面

| 编号 | 信息项 | Godot 来源（文件:行号） | 是否在 v6 中（索引与编码） | 缺失影响 | 理由 |
|---|---|---|---|---|---|
| U01 | 升级选项属性 ID 与存在标记 | `ui/menus/ingame/upgrades_ui_player_container.gd:74-90`, `singletons/item_service.gd:550-599` | 是：`obs[27+2i] = stat / 12`, `obs[469..472] = offer_present` | — | 已完整观测 |
| U02 | 升级刷新价格 | `ui/menus/ingame/upgrades_ui_player_container.gd:71-75,303-325` | 是：`obs[173] = lvl_reroll_price` | — | 已完整观测 |
| U03 | 宝箱报价（种类、ID、诅咒、就绪） | `ui/menus/ingame/upgrades_ui_player_container.gd:129-189` | 是：`obs[169..172]` + `obs[483]` (id_hi) | — | 已完整观测 |
| U04 | 升级选项稀有度（tier 1..4）与未截断数值 | `ui/menus/ingame/upgrades_ui_player_container.gd:82-86`, `brotato_upgrades.h:66-135` | 部分：`obs[28+2i] = clamp(v * 0.1, -1, 1)` 将所有 `v > 10` 截断为 `1.0` | **高（H4）** | 范围(+15/+30/+45/+60)、攻速(+10/+15/+20)、幸运(+10/+15/+20)、百分比伤害(+12/+16)、T4 生命/移速/闪避/收获(+12) 在 v6 中全被截断成 `1.0`，策略无法区分蓝/紫/金升级 |
| U05 | 待处理升级次数与待开宝箱数量 | `ui/menus/ingame/upgrades_ui_player_container.gd:268-274` | 否 | 中 | 影响升级阶段是否花钱刷新以及评估剩余成长空间 |
| U06 | 宝箱回收换钱价值（`recycling_value`） | `ui/menus/ingame/upgrades_ui_player_container.gd:142-144` | 否 | 中 | 决定拿取还是回收宝箱，但可由当前波次、报价稀有度与回收机器持有数近似推算 |
| U07 | 宝箱机械化武器双选项预览（DLC2） | `ui/menus/ingame/upgrades_ui_player_container.gd:159-182` | 否 | 中 | 需配合 `BT_ACT_CRATE_TAKE_OPT1` 动作解禁一并开放 |

### 2.6 敌人（外观与战斗状态）

| 编号 | 信息项 | Godot 来源（文件:行号） | 是否在 v6 中（索引与编码） | 缺失影响 | 理由 |
|---|---|---|---|---|---|
| E01 | 最近 6 个敌人相对位置 `(dx, dy)` | `entities/units/enemies/enemy.gd`, `rl_obs.gd:546-589` | 是：`obs[35+5k] = dx / 2048`, `obs[36+5k] = dy / 1536` | — | 已完整观测 |
| E02 | 最近 6 个敌人血量比例与接触伤害 | `entities/units/unit/unit.gd:33-34,132-141` | 是：`obs[37+5k] = hp / max_hp`, `obs[38+5k] = dmg * 0.1` | — | 已完整观测 |
| E03 | 最近 6 个敌人精英标记（`is_elite`） | `entities/units/enemies/bosses/boss.gd:4`, `rl_obs.gd:570-572` | 是：`obs[39+5k] = is_elite (0/1)` | — | 已观测精英，但不含 Boss（见 E05） |
| E04 | 在场敌人总数 | `global/entity_spawner.gd:29-30`, `rl_obs.gd:1322` | 是：`obs[67] = enemy_count / 100` | — | 已完整观测 |
| E05 | 最近 6 个敌人扩展状态：Boss 标记（`is_boss`）、诅咒（紫色描边）、燃烧（火焰粒子）、进化阵营（机械/突变）、减速（`decaying_bonus_speed < 0`）、实时速度向量 `(vx, vy)` | `entities/units/enemies/bosses/boss.gd:4`, `effect_behaviors/enemies/curse_enemy_effect_behavior.gd:9-10`, `entities/units/unit/unit.gd:50,66,149,810`, `entities/units/enemies/enemy.gd:39-40` | 否（Boss 在 `obs[39+5k]` 为 0 与普通怪无异；诅咒/燃烧/进化/减速/速度全缺失） | **高（H5）** | Boss/诅咒怪/进化怪威胁度与掉落收益远高于普通怪；燃烧与减速影响集火与风筝；实时速度向量反映冲锋方向与逼近速率，解决槽位跳变导致跨帧无法估计速度的痛点 |
| E06 | 敌人具体类型/行为角色（冲锋/远程/奶妈/召唤师/宝藏怪 `is_loot`） | `entities/units/enemies/enemy.gd:9-10,30`, `brotato_waves.h` | 否 | **高（H12）** | 玩家优先击杀宝藏怪、奶妈、召唤师并防范冲锋怪；v7 以 `ekind + 1`（1..128）配合 `enemy_emb` 嵌入无损覆盖全部 128 种敌人 |
| E07 | 敌人生成红叉预警位置与倒计时（`EntityBirth`） | `entities/birth/entity_birth.gd:8`, `main.gd:91,2129` | 否 | **高（H11）** | 玩家凭地面红叉提前走位避开贴脸刷怪暴毙；v7 观测最近 4 个敌方出生预警位置与剩余秒数 |
| E08 | 最近 6 个敌人绝对血量（`ehp` / `emax`） | `entities/units/unit/unit.gd:33-34` | 否（仅有比例 `ehp / emax`） | 中 | 结合波次与精英/Boss 标记可近似估计，但显式绝对血量有助于评估斩杀阈值 |
| E09 | 敌人被魅惑状态（`_is_charmed`）与加速状态（Buffer `is_boosted`） | `entities/units/enemies/enemy.gd:43`, `entities/units/unit/unit.gd` | 否 | 低 | 仅特定道具/敌人触发，且魅惑怪不伤人，对主策略影响有限 |
| E10 | 最近 N>6 敌人或 360° 扇区威胁密度 | `global/entity_spawner.gd:29-30` | 否（仅有最近 6 个 + 总数） | 中 | 高密度/潮汐波次中最近 6 个常集中在单侧，扇区密度可辅助防包围走位 |

### 2.7 Boss 血量

| 编号 | 信息项 | Godot 来源（文件:行号） | 是否在 v6 中（索引与编码） | 缺失影响 | 理由 |
|---|---|---|---|---|---|
| B01 | 全局 Boss / 精英在场状态、类别（Boss vs 精英）、相对位置与剩余血量比例（支持双 Boss） | `entities/units/enemies/bosses/boss.gd:15,55-74,135-146`, `global/entity_spawner.gd:30` | 否（不在最近 6 敌时全不可见；在最近 6 敌时 Boss 也被标为非精英） | **高（H6）** | 屏幕顶部/头顶血条始终显示 Boss 血量；小怪密集时策略必须知道 Boss 方位、是否残血可强杀以及是否双 Boss 同场 |
| B02 | Boss 当前阶段状态（`_current_state`） | `entities/units/enemies/bosses/boss.gd:11,114-132` | 否 | 低 | Boss 切阶段主要由血量比例和经过时间决定，可从 B01 与波次时间推断 |

### 2.8 敌方弹幕

| 编号 | 信息项 | Godot 来源（文件:行号） | 是否在 v6 中（索引与编码） | 缺失影响 | 理由 |
|---|---|---|---|---|---|
| PR01 | 最近 3 发敌方弹幕相对位置与伤害（`d^2 < 70000`） | `projectiles/projectile.gd:15,127`, `main.gd`, `rl_obs.gd:602-631` | 是：`obs[68..76]` (3×3: `dx/2048, dy/1536, dmg*0.1`) | — | 已观测位置与伤害 |
| PR02 | 最近 3 发敌方弹幕速度向量 `(vx, vy)` | `projectiles/projectile.gd:15,58` | 否 | **高（H7）** | 躲弹幕的关键是判断飞行轨迹与是否迎面而来；仅坐标且槽位频繁重排，策略难以区分来袭弹与远去弹 |
| PR03 | 弹幕检测槽位数 > 3 / 检测半径 > 264px / 激光与旋转弹形态 | `projectiles/projectile.gd:10-14`, `brotato_state.h` (`prshape`) | 否（上限 3 发，半径 264.6px） | 中 | 弹幕波与 Boss 多弹齐射时 3 发偏少，但速度向量补齐后近身 3 发已覆盖最紧急躲避需求 |
| PR04 | 弹幕进化污染类型（落地留酸液/汽油） | `projectiles/projectile.gd:30-35,187-206` | 否 | 低 | 仅 DLC2 进化射手弹幕触发，落地后转化为地面潭 |

### 2.9 地形与障碍、宝箱与消耗品、地面材料

| 编号 | 信息项 | Godot 来源（文件:行号） | 是否在 v6 中（索引与编码） | 缺失影响 | 理由 |
|---|---|---|---|---|---|
| G01 | 最近 1 个消耗品相对位置 | `items/consumables/consumable.gd`, `main.gd:90` | 是：`obs[77..78] = dx/2048, dy/1536` | — | 已观测位置，但未区分种类（见 G03） |
| G02 | 地面材料（金币）最近位置、数量与总价值 | `items/materials/gold.gd:1-14`, `main.gd:23,33,980-1011` | 否 | **高（H8）** | 地面金币同时决定经济与升级经验，且上限 50 枚后合并；v6 完全看不到地面材料位置，严重削弱刷钱与走位吃经验能力 |
| G03 | 消耗品类型区分（水果/普通宝箱/传说宝箱/毒水果/进化果实）与最近宝箱独立定位 | `items/consumables/consumable.gd:1-19`, `items/consumables/*/*.tres`, `dlcs/dlc_1/consumables/poisoned_fruit_data.tres` | 否（水果、宝箱、毒水果混在 `obs[77..78]` 中） | **高（H9）** | 满血时水果可留存、宝箱必拾、毒水果低血必躲；不区分类型导致策略错失宝箱或误食毒水果 |
| G04 | 不可通行障碍洞（`Hole`）与地面有害潭（酸液潭 `AcidPuddle` / 汽油潭 `PetrolPuddle`） | `entities/gpe/hole/hole.gd:4-15`, `acid_puddle.gd:16-48`, `petrol_puddle.gd:16-43`, `global/gpe_spawner.gd:1-118` | 否 | **高（H13）** | 酸液潭持续扣血、汽油潭减速 50%、空洞卡位；在含洞地图与 DLC2 进化波次对走位安全有高影响；v7 统一观测最近 4 个地形危险区的位置、类型与半径 |
| G05 | 挖掘点（`DigSite`）位置与进度、偷猎区（`PoacherZone`）位置 | `entities/gpe/dig_site/dig_site.gd:17-62`, `poacher_zone.gd:19-39` | 否 | 中 | 仅特定地图（丛林）与角色（偷猎者）生效 |
| G06 | 友方火焰潭（`FirePuddle`）位置 | `entities/gpe/fire_puddle/fire_puddle.gd:1-55` | 否 | 低 | 可引怪进火潭灼烧，但持续仅 2 秒，决策权重低 |
| G07 | 地图实际尺寸（Explorer / Old 修正后的 `map_size`） | `singletons/player_run_data.gd:479`, `zones/zone_service.gd` | 否（固定按 `2048×1536` 归一化） | 低 | 可从角色 ID 与道具间接推断 |

### 2.10 树木、建筑与宠物

| 编号 | 信息项 | Godot 来源（文件:行号） | 是否在 v6 中（索引与编码） | 缺失影响 | 理由 |
|---|---|---|---|---|---|
| T01 | 树木（`Neutral`）最近位置与在场数量 | `entities/units/neutral/neutral.gd:1-40`, `global/entity_spawner.gd:31` | 否（`bt_core_observe` 显式跳过 `eneutral`） | 中 | 砍树掉回血果与宝箱，对普通角色为中影响（对探险家/伐木工/神秘生物等特定角色影响高） |
| T02 | 友方建筑（炮台/花园/地雷 `Structure`）最近位置与数量 | `entities/structures/structure.gd:1-80`, `global/entity_spawner.gd:32` | 否 | 中 | 工程流/炮台流绕炮台风筝拉怪、靠近花园吃果子 |
| T03 | 友方宠物（`Pet`）位置与数量 | `entities/units/pet/pet.gd:1-115`, `global/entity_spawner.gd:33` | 否 | 低 | 宠物自动索敌/拾取，无需玩家精细操控 |

### 2.11 波次时间、Horde 与精英预告、迷雾可见范围

| 编号 | 信息项 | Godot 来源（文件:行号） | 是否在 v6 中（索引与编码） | 缺失影响 | 理由 |
|---|---|---|---|---|---|
| WV01 | 当前波次号与无尽难度系数 | `singletons/run_data.gd:775-783` | 是：`obs[65] = wave / 20`, `obs[164] = wave / 50`, `obs[163] = ef / (1 + ef)` | — | 已完整观测 |
| WV02 | 波次剩余时间比例 | `ui/hud/ui_wave_timer.gd:10-12`, `wave_timer.gd:14-17` | 是：`obs[66] = time_left / wave_duration` | — | 已完整观测 |
| WV03 | 当前波次特性（潮汐 `is_horde_wave`、迷雾 `is_fog_wave`）与下一波精英 / 潮汐 / Boss 预告 | `ui/menus/shop/elite_container.gd:19-64`, `ui/hud/ui_timeline.gd:39-79`, `main.gd:57-59,246-301`, `singletons/run_data.gd:208-212` | 否 | **高（H10）** | 商店右上角与时间轴明确预告下一波精英/潮汐/Boss，玩家据此决定是否补生存/清怪或激进发育；潮汐波战斗密度与金币掉率显著变化 |
| WV04 | 波次绝对剩余秒数（`time_left`） | `ui/hud/ui_wave_timer.gd:12` | 否（有比例与波次号可推算） | 低 | 波次总时长由波次号确定，策略可从 `obs[65]` + `obs[66]` 推导绝对秒数 |
| WV05 | 下一波迷雾/弹幕波预告（危险 6 Nightmare 事件） | `ui/hud/ui_timeline.gd:56-64`, `singletons/run_data.gd:210-212` | 否 | 低 | 仅危险 6 特定波次触发，且仿真核不裁剪视野 |
| WV06 | 迷雾可见半径（`_wave_fog_scale` 与 `stat_fog_visibility`） | `visual_effects/fog_viewport.gd:49-60` | 否（且 `fog_of_war_permanent` 在核中尚未建模，`brotato_core.h:2550`） | 低 | 仿真核与桥接观测均直接读取实体全局坐标，不对迷雾外目标遮罩，实际决策仅需知晓是否为迷雾波（含于 H10） |

---

## 三、观测 v7 最终冻结布局（H1–H13 + P1 6 项 + DLC2 机械化 4 项，索引 `489..736`，+248 维）

本节给出观测 v7 最终冻结版本的完整落地规格：**全部 13 项高影响缺失项（H1–H13，+136 维）、6 项 P1 中影响项（W12/E10/T01/U05/U06/S10，+29 维）以及 4 项 DLC2 机械化与拆解动作所需项（P12/SH11/W13/U07，+83 维）**均已追加在 v6 向量末尾（索引 `489..736`，共新增 **248 维**，最终总维度 `489 -> 737`），保持 `0..488` 原索引零改动，并在 `export_policy.py` 中闭合全部 56 个动作的合法性掩码（`unobservable_conditions == ""`）。Sim 已补齐宝箱武器机械化滚动（`crate_meca`、`crate_mopt_stat`、`crate_mopt_val`，`BtState` +8 字节），真机桥接 `rl_progress.gd` 已补齐动作 `31..51` 的 UI 注入。

### 3.1 观测 v7 落地方案（索引 `489..736`，+248 维）

| 项 | 索引范围 | 维数 | 字段与归一化方式 | CPU / GPU / 桥接逐位一致性 |
|---|---|---|---|---|
| **H1** 缺失 13 项一级主属性 | `489..501` | 13 | 依次为：`speed/100`, `dodge/100`, `dmg_pct/100`, `melee/20`, `ranged/20`, `elemental/20`, `crit_chance/100`, `curse/100`, `attack_speed/100`, `engineering/20`, `lifesteal/100`, `range/200`, `evolution/100` | **三端逐位一致**：CPU/GPU 读 `bt_core_stat_read(s, id) / div`；桥接读 `Utils.get_stat(key_hash, 0) / div`（统一浮点除法，避免乘倒数 ULP 偏差） |
| **H2** 核心主属性上限 | `502..505` | 4 | `[502] dodge_cap / 100.0`；`[503] hp_cap < 1e8 ? hp_cap / 64.0 : 0.0`；`[504] speed_cap < 1e8 ? 1.0 : 0.0`；`[505] speed_cap < 1e8 ? speed_cap / 100.0 : 0.0` | **三端逐位一致**：CPU/GPU 读 `bt_stat_cap(id, s->stat_cap[id])` 与 `BT_STAT_CAP_NONE`；桥接读 `RunData.get_player_effect(*_cap_hash, 0)` 与 `Utils.LARGE_NUMBER` |
| **H3** 受击保护层数 | `506` | 1 | `phase == 1` 读 `max(0, int(hit_protection_effect)) / 10.0`；其余阶段读实时 `hit_prot / 10.0` | **三端逐位一致**：CPU/GPU 读 `s->hit_prot` / `s->scalar_effect[BT_ISTR_HIT_PROTECTION]`；桥接读 `player._hit_protection` / `RunData.get_player_effect(Keys.hit_protection_hash, 0)` |
| **H4** 升级稀有度与未截断数值 | `507..514` | 8 | 4 槽 × 2：`[507+2i] tier / 4.0`（存在普通选项为 `1..4 / 4`，武器槽升级为 `0.0`，空槽为 `0.0`）；`[508+2i] value / 60.0`（按 `BT_UPGRADES` 最大值 60 归一化，无截断；空槽为 `0.0`） | **三端逐位一致**：CPU/GPU 读 `BT_UPGRADES[row].tier` 与 `bt_upgrade_offer_value`；桥接读 `int(data.tier) + 1` 与 `best_value / 60.0` |
| **H5** 最近 6 敌人扩展状态 | `515..556` | 42 | 复用 `obs[35..64]` 选出的同序 6 个敌人，每槽 7 维：`is_boss (0/1)`, `is_cursed (0/1)`, `is_burning (0/1)`, `evo_camp (+1 meca / -1 mutant / 0 none)`, `is_slowed (0/1)`, `vx / 500.0`, `vy / 500.0`；空槽全 0 | **CPU/GPU 逐位一致**（复用 `scr->ci[sl]`）；**桥接同语义逐位一致**（等距平局遵循既有文档化的容器顺序差异：`state_contract.json.known_divergences[0]`）。速度读取 `e_cmdvx/y`（死亡中读 `edvx/y`）对应 Godot `enemy._integrate_forces_velocity` |
| **H6** 全局 Boss / 精英追踪 | `557..566` | 10 | 最多 2 个存活且非死亡动画中的 Boss/精英，按 `(is_boss 优先于 is_elite, 平方距离升序, 索引升序)` 取前 2，每槽 5 维：`present (0/1)`, `is_boss (1=Boss/0=Elite)`, `dx / 2048.0`, `dy / 1536.0`, `hp / max_hp`；空槽全 0 | **CPU/GPU 逐位一致**（warp 归约确定性 `(prio, d2, idx)` 键）；**桥接逐位一致**（遍历 `EntitySpawner.bosses` 存活节点同规则排序） |
| **H7** 最近 3 发敌方弹幕速度 | `567..572` | 6 | 复用 `obs[68..76]` 选出的同序 3 发弹幕，每槽 2 维：`prvx / 500.0`, `prvy / 500.0`；空槽为 `0.0, 0.0` | **三端逐位一致**：CPU/GPU 读 `s->prvx/y[bpos]`；桥接读同序节点 `node.velocity.x/y / 500.0` |
| **H8** 地面材料位置与总量 | `573..576` | 4 | `[573] nearest_mat_dx / 2048.0`, `[574] nearest_mat_dy / 1536.0`（按最小平方距离与最小索引选最近存活材料，无则 0）, `[575] floor_mat_count / 50.0`, `[576] floor_mat_value / 100.0` | **CPU/GPU 逐位一致**（warp argmin + 计数/价值归约）；**桥接逐位一致**（遍历 `scene._active_golds`，等距平局同既有顺序差异） |
| **H9** 消耗品种类与最近宝箱 | `577..581` | 5 | `[577] nearest_cons_kind`（对应 `obs[77..78]` 最近消耗品：`0.0` 无、`1.0` 回血果、`2.0` 普通宝箱、`3.0` 传说宝箱、`-1.0` 毒水果、`0.5` 进化果实/零件）；`[578..581]` 最近未拾取宝箱（`conkind == 1 \|\| 2`）：`present (0/1)`, `dx / 2048.0`, `dy / 1536.0`, `is_legendary (0/1)` | **三端逐位一致**：CPU/GPU 读 `s->conkind[i]`；桥接映射 `consumable_data.my_id` 到同一编码 |
| **H10** 波次状态与下一波预告 | `582..586` | 5 | `[582] wave.is_horde`（非商店且当前潮汐波为 1）, `[583] wave.is_fog`（非商店且当前迷雾波为 1）, `[584] next_wave.is_elite`（下一波计划精英或待刷偷窃/糖果袋精英）, `[585] next_wave.is_horde`（下一波计划潮汐波）, `[586] next_wave.is_boss`（下一波为 20 波或无尽 10 的倍数波） | **三端逐位一致**：CPU/GPU 读 `is_horde_wave`, `wave_fog`, `elite_wave/oe_wave`, `pending_extra_elite`, `pending_steal_elite_count`, `wave`, `endless`；桥接读 `scene._is_horde_wave`, `scene._is_fog_wave`, `RunData.elites_spawn`, `extra_enemies_next_wave`, `current_wave`, `is_endless_run` |
| **H11** 出生红叉预警 | `587..602` | 16 | 最近 4 个敌方出生红叉（排除树、友方魅惑、建筑、宠物），按 `(d2 asc, idx asc)` 排序，每槽 4 维：`present (0/1)`, `dx / 2048.0`, `dy / 1536.0`, `max(0, rem_frames) / 60.0`；空槽全 0 | **CPU/GPU 逐位一致**（`s->births[]` 4 轮 warp argmin，不改写状态）；**桥接逐位一致**（遍历 `scene._births_container` 可见 `ENEMY`/`BOSS` 且 `charmed_by < 0` 节点，读 `_current_time_before_spawn / 60.0`） |
| **H12** 最近 6 敌人行为类型 | `603..608` | 6 | 复用 `obs[35..64]` 同序 6 个敌人，每槽 1 维：`ekind + 1`（整数编码 `1..128`，空槽 `0.0`，bf16 无损往返）；在 `brotato_net.cu` 中查 129×16 `enemy_emb` 嵌入表，无损覆盖全部 128 种敌人的移动/攻击模式 | **三端逐位一致**：CPU/GPU 读 `s->ekind[e] + 1`；`gen_obs_tables.py` 导出 128 项 `enemies`（`BT_KIND_SCENE` 全唯一），桥接按 `enemy.filename`（优先）与 `enemy.enemy_id`（兜底）映射至相同索引 |
| **H13** 地洞与有害地面区域 | `609..624` | 16 | 统一危险地形池（`Hole` / 活跃 `AcidPuddle` / 活跃 `PetrolPuddle`），按 `(d2 asc, idx asc)` 取最近 4 个，每槽 4 维：`type`（`0` 空、`1` Hole、`2` AcidPuddle、`3` PetrolPuddle）, `dx / 2048.0`, `dy / 1536.0`, `radius / 200.0`（Hole 70px -> `0.35`，Acid 40/80px -> `0.20/0.40`，Petrol 45/90px -> `0.225/0.45`） | **CPU/GPU 逐位一致**（160 槽位 4 轮 warp argmin）；**桥接逐位一致**（`ZoneService.forbidden_circles` 读 Hole 中心与固定物理半径 70px，`scene._gpe_container` 读活跃 `AcidPuddle`/`PetrolPuddle` 的 `base_r * _target_scale.x`，消除 tween 生长动画漂移） |
| **W12** 武器可合成标记（P1） | `625..630` | 6 | 6 武器槽每槽 1 维：`can_combine (0/1)`；同步用于 `export_policy.py` 的 `combine_weapon_slot` 动作掩码条件，闭合最后一个非 DLC2 未观测合法性条件 | **三端逐位一致**：CPU/GPU 调 `bt_weapon_can_combine(s, k)`；桥接调 `RunData.can_combine(owned[k], 0)` |
| **E10** 八扇区敌人威胁密度（P1） | `631..638` | 8 | 存活非中立敌人按纯代数八分象限 `(dy<0?4:0)\|(dx<0?2:0)\|(\|dy\|>\|dx\|?1:0)` 计数，每扇区 `count / 20.0` | **三端逐位一致**：无三角函数（零 `atan2` 跨平台偏差），GPU 32 线程 warp 整数归约与 CPU/桥接完全一致 |
| **T01** 树木最近位置与数量（P1） | `639..641` | 3 | 最近存活中立树 `dx / 2048.0`, `dy / 1536.0` 与存活树总数 `count / 20.0`（无树全 0） | **CPU/GPU 逐位一致**（扫描 `ealive && eneutral`）；**桥接逐位一致**（扫描 `EntitySpawner.neutrals` 非死亡节点） |
| **U05** 待处理升级与宝箱数（P1） | `642..643` | 2 | `[642] pending_upgrades / 5.0`；`[643] pending_items / 5.0` | **三端逐位一致**：CPU/GPU 读 `s->pending_upgrades` / `s->pending_items`；桥接读 `scene._upgrades_to_process[0].size()`（升级界面且未开宝箱时 `+1` 补偿 `pop_front`）与 `scene._consumables_to_process[0].size()` |
| **U06** 宝箱回收价值（P1） | `644` | 1 | 当前打开宝箱的回收换钱价值 `recycling_value / 100.0`（未开宝箱为 `0.0`） | **三端逐位一致**：CPU/GPU 调 `bt_obs_v7_crate_recycle_value(s)`；桥接调 `ItemService.get_item_box_recycling_value` / `get_recycling_value` |
| **S10** 战斗核心二级属性组（P1） | `645..653` | 9 | `pickup_range/200`, `explosion_damage/100`, `explosion_size/100`, `bounce/5`, `piercing/5`, `piercing_damage/100`, `damage_against_bosses/100`, `consumable_heal/20`, `knockback/20` | **三端逐位一致**：CPU/GPU 读 `scalar_effect * gain / div`；桥接读 `Utils.get_stat(Keys.*_hash, 0) / div`（与 `SecondaryStatContainer` 一致） |
| **P12** 机械零件与待处理突变（DLC2） | `654..655` | 2 | `[654] meca_parts / 10.0`, `[655] pending_mutations / 5.0` | **三端逐位一致**：CPU/GPU 读 `s->meca_parts` / `s->pending_mutations`；桥接读 `RunData.get_player_meca_parts(0)` / `RunData.players_data[0].pending_mutations` |
| **SH11** 商店机械化与拆解报价（DLC2） | `656..683` | 28 | 4 槽 × 7（非商店或非机械化武器全 0）：`is_meca (0/1)`, `dismantle_price / 100.0`, `can_dismantle (0/1)`, `mopt0_stat+1 / 20.0`, `mopt0_val / 20.0`, `mopt1_stat+1 / 20.0`, `mopt1_val / 20.0` | **三端逐位一致**：CPU/GPU 调 `bt_obs_v7_shop_meca`；桥接读 `ShopItem.get_dismantle_price()` 与 `item_data.effects` 中两个 `EffectOption`。同步驱动 `export_policy.py` 中 `31..34`（BUY_OPT1）与 `35..38`（DISMANTLE）动作掩码 |
| **W13** 武器机械化状态与预览（DLC2） | `684..731` | 48 | 6 槽 × 8：`is_meca (0/1)`, `meca_rank / 8.0`, `meca_power / 20.0`, `can_mechanize (0/1)`, `mopt0_stat+1 / 20.0`, `mopt0_val / 20.0`, `mopt1_stat+1 / 20.0`, `mopt1_val / 20.0`（后 4 项仅商店且预览就绪时非 0） | **CPU/GPU 逐位一致**（`bt_obs_v7_wpn_meca`）；**桥接无 RNG 副作用读取**（前 4 项读 `WeaponData` 与 `ItemService.can_weapon_be_mechanized` 逐位一致，后 4 项读 `_item_popup._upgrade_preview_cache` 避免观测消耗游戏 RNG）。同步驱动 `export_policy.py` 中 `39..50`（MECHANIZE）动作掩码 |
| **U07** 宝箱机械化武器选项（DLC2） | `732..736` | 5 | `[732] crate.can_take_opt1 (0/1)`（对应 `BT_ACT_CRATE_TAKE_OPT1` 合法性：打开机械化武器宝箱且 `can_take_weapon`）；`[733..736]` 宝箱机械化双选项 `(stat+1)/20, val/20` | **三端逐位一致**：Sim 通过 `bt_meca_crate_modify` 滚动 `crate_meca` 与双选项并在 `bt_obs_v7_crate_meca` 输出；桥接读 `item_data.is_meca`、`RunData.can_take_weapon` 与 `EffectOption`。同步驱动 `export_policy.py` 中 `51`（CRATE_TAKE_OPT1）动作掩码 |

### 3.2 DLC2 拆解与机械化动作合法性核查结论

1. **Sim 现状**：`s->evo_active` 在 `brotato_core.h:3421` 与 `brotato.h:850` 中默认开启（`1`），`bt_action_legal` 已完整开放 `BT_ACT_BUY_OPT1_0..3`（31..34）、`BT_ACT_DISMANTLE0..3`（35..38）、`BT_ACT_MECHANIZE0..11`（39..50）与 `BT_ACT_CRATE_TAKE_OPT1`（51），条件与 DLC2 `primal_dread` 源码（`shop_items_container.gd:57-89`、`item_popup.gd:349-358`、`base_shop.gd:612-630,901-935`、`upgrades_ui_player_container.gd:189,340-354`）一致。
2. **原有盲区**：训练时 `31..51` 已可被策略选中，但观测缺乏 `P12`/`SH11`/`W13`/`U07` 导致策略盲选 EffectOption 0/1 与拆解/机械化，且 `export_policy.py` 因缺观测将 `31..51` 硬屏蔽（`phase == -1`），造成训练与导出掩码不一致。
3. **本版闭环**：补齐 `P12`/`SH11`/`W13`/`U07` 并将 `export_policy.py` 的 `31..51` 掩码条件切换为真实观测位，全部 56 动作的合法性条件均已可观测（`unobservable_conditions == ""`）；Sim 已补齐宝箱武器机械化滚动、双选项拿取（含满槽自动合成）与回收返还零件，真机桥接 `rl_progress.gd` 已补齐动作 `31..51` 的完整 UI 注入。

---

## 四、中影响项优先级排序与深度训练前准入建议

经逐行核对，第 2 节中影响项共 **19 项**（前版摘要误记为 22 项）。按**对深度训练策略上限的边际收益、是否涉及动作合法性、是否可由现有嵌入表隐式推断、以及实现/维度成本**排出优先级，分为三个梯队：

- **P1（已在 v7 终版合入，共 6 项，+29 维，索引 `625..653`）**：直接补齐剩余动作合法性盲区、防包围空间视野与高通用性核心机制，维度增量小且无需新增嵌入表。
- **P2（视训练瓶颈或 DLC2 动作解禁再加入，共 8 项）**：其中 4 项与 DLC2 机械化动作强绑定（当前动作未开放），其余 4 项仅对特定流派或高弹幕场景产生增益。
- **P3（不建议在深度训练前加入，共 5 项）**：均可从现有 `wpn_emb` / `enemy_emb` / H1 主属性隐式推断，或仅影响极少数特定地图与角色。

| 优先级 | 排序 | 编号 | 信息项 | 预计维数 | 深度训练前加入建议 | 理由 |
|---|---|---|---|---|---|---|
| **P1** | 1 | W12 | 武器是否可继续合成升级（`upgrades_into != NONE && tier < max_weapon_tier`） | +6 | **已合入 v7 终版** | 当前 `export_policy.py` 中唯一剩余的未观测动作合法性条件；合入后闭合 `combine_weapon_slot` 掩码盲区 |
| **P1** | 2 | E10 | 360° 扇区敌人威胁密度（8 扇区存活敌人数 / 20） | +8 | **已合入 v7 终版** | 潮汐波与无尽高密度波次中，最近 6 个敌人常挤在单侧，扇区密度直接解决被背面/侧面合围的走位盲区 |
| **P1** | 3 | T01 | 树木（`Neutral`）最近位置与在场数量（`dx/W, dy/H, count/20`） | +3 | **已合入 v7 终版** | 砍树是全角色通用的回血果与宝箱来源（对探险家/伐木工/神秘生物等收益极高） |
| **P1** | 4 | U05 | 待处理升级次数与待开宝箱数量（`pending_lvl/5, pending_crate/5`） | +2 | **已合入 v7 终版** | 决定升级阶段是否值得花金币刷新，以及评估进店前的属性与经济预期，维度成本极低 |
| **P1** | 5 | U06 | 宝箱回收换钱价值（`recycling_value / 100`） | +1 | **已合入 v7 终版** | 宝箱二选一（拿取 vs 回收）的直接经济依据，仅 1 维且三端逐位一致 |
| **P1** | 6 | S10 | 二级属性：战斗核心组（`pickup_range`, `explosion_damage`, `explosion_size`, `bounce`, `piercing`, `piercing_damage`, `damage_against_bosses`, `consumable_heal`, `knockback`） | +9 | **已合入 v7 终版** | 爆炸流、穿透/弹射流、Boss 增伤与拾取半径直接影响流派配装与走位拾取范围，显式汇总避免网络从 294 道具数反推线性求和 |
| **P2** | 7 | T02 | 友方建筑（炮台/花园/地雷）最近位置与数量 | +3 | 视工程流表现加入 | 工程流/炮台流绕炮台风筝与靠近花园吃果子有收益，对非工程流角色影响较小 |
| **P2** | 8 | P10 | 待领奖金池（`bonus_gold` 钱袋） | +1 | 视经济策略表现加入 | 辅助评估中期刷双倍金币价值与下波预算，优先级低于即时动作合法性与战斗生存 |
| **P2** | 9 | PR03 | 弹幕槽位扩展（>3 发）/ 检测半径扩大 / 激光与旋转弹形态 | +12~24 | 视 Boss 弹幕回放加入 | H7 已补齐近身 3 发速度向量，若后期评估显示多弹齐射波存在明显漏检再扩容 |
| **P2** | 10 | P11 | 玩家酸液 DOT / 汽油减速实时状态 | +2 | 可延后 | H13 已观测酸液/汽油潭坐标与半径，踩中状态可结合玩家位置近似推断 |
| **P2** | 11 | P12 | 机械零件数（`meca_parts`）与待处理突变 | +2 | **已合入 v7 终版** | Sim 默认 `evo_active=1` 已启用机械化动作，实为高影响动作必备状态 |
| **P2** | 12 | SH11 | 商店机械化报价、拆解价格与双 `EffectOption` 预览（DLC2） | +28 | **已合入 v7 终版** | 驱动 `BT_ACT_BUY_OPT1_0..3` 与 `BT_ACT_DISMANTLE0..3` 掩码与双选项决策 |
| **P2** | 13 | W13 | 武器机械化状态（`is_meca`, `meca_rank`, `meca_power`, 双选项预览） | +48 | **已合入 v7 终版** | 驱动 `BT_ACT_MECHANIZE0..11` 掩码与双选项决策 |
| **P2** | 14 | U07 | 宝箱机械化武器双选项预览（DLC2） | +5 | **已合入 v7 终版** | 驱动 `BT_ACT_CRATE_TAKE_OPT1` 掩码与宝箱机械化双选项决策（Sim `crate_meca` 与桥接均已完整实现） |
| **P3** | 15 | W09 | 武器实际冷却周期时长（有效 `cooldown` ticks） | +6 | 不建议 | 可由 `wpn_emb` + `stat_attack_speed`（H1）+ 冷却比例推导 |
| **P3** | 16 | W10 | 武器伤害缩放类型与静态二级属性（投射物数、穿透、最小射程等） | +24~36 | 不建议 | 静态属性已隐含于 `wpn_emb`，动态缩放输入已由 H1 全部补齐 |
| **P3** | 17 | W11 | 武器套装羁绊计数（Weapon Sets） | +16~24 | 不建议 | 可由 6 槽 `wpn_emb` 组合直接学得 |
| **P3** | 18 | E08 | 最近 6 个敌人绝对血量（`ehp` / `emax`） | +6 | 不建议 | H12（`enemy_emb`）+ 波次 + 精英/Boss/诅咒/进化标记 + 血量比例已能高精度估计绝对血量 |
| **P3** | 19 | G05 | 挖掘点（`DigSite`）与偷猎区（`PoacherZone`）位置与进度 | +6 | 不建议 | 仅丛林地图与偷猎者角色生效，全局泛化性价比低 |

---

## 五、对编码器、导出与下游训练（E 线）的影响

- **观测维度变化**：`BT_OBS_SIZE_PINNED` 最终冻结为 **`737`**（v6 `489` + v7 `248`：242 维连续/二值特征 + 6 维离散敌人类型 ID 列）。
- **自定义编码器（`brotato_net.cu`）**：
  - 4 张嵌入表：`char_emb` (75×16)、`wpn_emb` (321×16)、`item_emb` (295×16)、`enemy_emb` (129×16，第 0 行恒 0，均 8 对齐)
  - `BT_ENC_NCAT_SLOTS`：`18`（1 角色 + 6 武器 + 4 商店 + 1 宝箱 + 6 敌人）
  - `BT_ENC_NRAW_ID_COLS`：`29`（跳过 `79+8k`、`128+3i`、`139`、`170`、`473..483`、`603..608`）
  - `BT_ENC_CONT_D`：`737 - 29 = 708`
  - `BT_ENC_EMB_TOTAL`：`18 × 16 = 288`
  - `BT_ENC_PACKED_RAW`：`708 + 288 = 996`
  - `BT_ENC_PACKED_D`：`1000`（保持 8 对齐）
  - `proj_w` 形状：`[hidden, 1000]`。
- **对 E 线 checkpoint 的影响**：**不兼容旧 v6（489 维）与 v7 中间版（587 / 625 / 654 维）checkpoint**。E 线基于此最终冻结版 v7（`737` 维，全部 56 动作合法性条件闭合）启动深度训练。
