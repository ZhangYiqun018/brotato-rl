# Brotato 验证覆盖与版本更新

适用版本为 v1.2.0.7 双 DLC，Godot 3.7-dev1 提交 `0a9011743f8b62e5f4505fd17ca61fc3621394ef`。以 B 线 `d49fe08` 加本次改动为准。64 个系统中，32 项有确定性 oracle，26 项以行为测试为主，3 项由 R 线做分布对比，3 项缺直接验证。验收目标为单人、74 个角色、危险 6、无尽模式，仿真与真机波次差距不超过 15%。

## 统计方法

- 每行按主要方法计一次。确定性表示与 Godot 执行结果比较，含容差比较。行为测试使用仿真核、固定回归值、接口约束或跨后端一致性。分布表示比较多局统计量。无表示该行所述场景缺独立验证。
- 表中 `S`、`U`、`E` 分别代指 `singletons`、`entities/units`、`entities/units/enemies`。Godot 文件省略 `.gd`。仿真模块 `core` 对应 `Pufferlib/ocean/brotato/brotato_core.h`，其他头文件短名按此规则展开。`bridge/` 与 `policy/` 均在 `Pufferlib/ocean/brotato/` 下。
- 测试短名对应 `Pufferlib/tests/test_brotato_<短名>.py` 或 `.cpp`，有后缀的保留原后缀。方括号标识参数组或 C++ 文件内编号。Godot 探针在 `tests/oracle/` 和 `tests/brotato_weapon_oracle_project/`。
- “例”“组”按输入配置统计。字段比较数来自 `build/oracle/`，C++ 检查数来自 `build/accept/tests/status/*.tsv` 的整个文件，多个系统共享的用例只运行一次。玩家轨迹合计 89 组、9390 帧。配置数、帧数、检查数和独立局数分别计量。
- R 线依据 `lane/r-real-vs-sim` 的 `779a624`。固定配置为 Demon、幽灵权杖 1、区域 0、危险 6、无尽、脚本动作 3/5/7/1 每次保持 90 帧。`tests/brotato_distribution_game.jsonl` 保存种子 101～108 的 8 局数据。`bridge/compare_distribution.py` 默认 192 局、9999 次置换，实际局数以报告为准。R 线文件和 CUDA 结果单独验收。本轮只跑引擎门禁。

## 覆盖矩阵

### 开局、波次与地图

| 系统 | Godot 源码 | 仿真模块 | 方式 | 测试与范围 |
| --- | --- | --- | --- | --- |
| 角色初始属性与装备 | items/characters、ui/menus/run、S/run_data | characters、character_runtime | 确定性 | character_oracle，危险 6 双 DLC 全 74 人，比较属性、上限、首件武器、持有道具 |
| 道具叠加与效果数组 | items/all、effects、S/player_run_data | items、item_effects、effects | 确定性 | item_oracle，Bull、Well Rounded 各 498 例，含空背包、294 单件、200 组 3～6 件、3 组定向组合 |
| 角色跨波效果 | items/characters、S/run_data | character_runtime、progression | 行为 | characters 全文件 327 项检查，character_waves 另测永久迷雾和 16 个种子各 20 波的资源交换 |
| 难度与深波开局 | items/difficulties、S/run_data | core、waves | 行为 | d6_config 20 项，start_wave 25 项，覆盖难度参数、起波和重置 |
| 刷怪表与无尽组 | zones、zones/wave_manager | waves、core | 确定性 | enemy_oracle 的 test_wave_groups_match_engine，7 档难度 × 3 区，各 20 波静态表、21～60 波生成记录 |
| 精英计划与敌群 | S/run_data、S/zone_service | core 的 bt_elite_batch | 确定性 | schedule_oracle[elites] 900 组，含角色覆盖规则、无尽续排、重复批次、按波次排序，summons_oracle 另有 25 组洗牌 |
| 迷雾与弹幕事件计划 | S/run_data、main | core 的 bt_schedule_nightmare | 确定性 | schedule_oracle[nightmare] 900 组 × 39 波，difficulty 另测有洞波禁用弹幕 |
| 区域首领选择 | S/run_data、S/zone_service、items/difficulties | core 的 bt_schedule_bosses | 确定性 | schedule_oracle[bosses] 900 组，单首领、丛林固定首领、双首领无放回抽样，另比较两条随机数流的后继值 |
| 刷怪时机、重复与队列 | zones/wave_manager、global/entity_spawner | core、birth_audio | 行为 | wave_groups 28 项、birth_step 42 项，generation 另测开局树木关闭、0、5、5.01 秒 |
| 无尽缩放与循环 | S/run_data、zones/wave_manager | endless、progression | 行为 | endless 97 项，含 20→21、30、40 波、跨十波压缩与重复结算，enemy_oracle 另核对缩放后的属性 |
| 区域边界与禁区 | S/zone_service、entities/gpe/hole | terrain、physics | 行为 | terrain 63 项、wall_recovery 41 项，覆盖拒绝采样、越界恢复 |
| 挖掘与偷猎区 | entities/gpe/dig_site、entities/gpe/poacher_zone | core、terrain | 行为 | generation 共 17 项，比较第 4、5 波数量、挖掘完成、区域内外材料倍率 |

### 玩家、武器与战斗

| 系统 | Godot 源码 | 仿真模块 | 方式 | 测试与范围 |
| --- | --- | --- | --- | --- |
| 玩家移动 | U/player、U/movement_behaviors | core、physics | 确定性 | player_frames_oracle 中基础、加速、汽油减速各 80 帧 |
| 玩家受伤结算 | U/player/player、U/unit/unit | core 的 bt_player_take_damage | 确定性 | combat_oracle[player] 544 例，闪避、护盾、扣血、扣款、死亡、无敌时间，player_frames_oracle 另测 3 档伤害各 64 帧 |
| 恢复、吸血与食物 | U/player、items/consumables | core、loot | 确定性 | combat_oracle[healing] 522 例，间隔、冷却、恢复值 |
| 拾取半径与时机 | items/materials、items/consumables、U/player | loot、core | 确定性 | player_frames_oracle 的 test_player_pickup_frames，4 组材料、5 组水果，各 48 帧 |
| 武器属性与几何 | weapons、S/weapon_service | weapons、weapon_stats | 确定性 | weapon_godot_oracles 的 test_weapon_parity_matrix，320 个武器等级、2 条道具记录、7 组属性配置，另测 7 档后坐力冻结时长 |
| 伤害缩放 | weapons/weapon_stats、S/weapon_service | weapon_stats、combat | 确定性 | combat_oracle[weapon] 521 例，近战、远程和增伤 |
| 瞄准、冷却与姿态 | weapons/weapon、weapons/melee、weapons/ranged | weapon_melee、weapon_ranged、core | 确定性 | player_frames_oracle，18 种武器 67 个等级场景各 120 帧，另含边界 3、开局 2、分帧入区等距 2 |
| 近战命中窗口 | weapons/melee、overlap | weapon_melee | 确定性 | weapon_godot_oracles 测刺击、横扫、交替、回程开关，weapon_melee 192 项行为检查 |
| 投射物穿透与弹射 | projectiles/projectile、weapons/ranged | weapon_projectiles、weapon_ranged | 确定性 | weapon_godot_oracles 测穿透 2 次与弹射 1 次，player_frames_oracle 测 4 个武器系列的随机目标 |
| 套装、装备与合成 | items/sets、S/run_data | weapon_inventory、weapon_set_runtime | 行为 | weapon_inventory 333 项，含装备、移除和合成，weapon_shop 测铁砧一次性升级 |
| 特殊武器效果 | effects、weapons | weapon_effects、sticky_grenade、effect_projectiles | 行为 | player_weapon_effects 167 项，effect_consumers_v2 另测黏性手雷和陷阱 |
| 诅咒、机械化与变异 | dlcs、effects、ui/menus/shop | weapon_meca、mutation、weapon_shop | 行为 | curse_weapons 112 项、meca 3147 项、mutation 132 项，覆盖属性与选项处理 |
| 敌方受伤与护甲 | U/unit、E/enemy | core、combat | 确定性 | combat_oracle[enemy] 521 例，直接伤害、护甲与实扣 |
| 燃烧与传播 | U/unit、effects | burn_sources、core | 确定性 | combat_oracle[burn] 522 例，强度、持续、传播、剩余次数 |
| 爆炸 | S/weapon_service、effects | item_explosions、core | 确定性 | combat_oracle[explosion] 521 例，伤害、缩放和半径，item_explosions 157 项 |
| 击退与牵引 | U/unit、overlap | core、physics | 确定性 | combat_oracle[knockback] 521 例，穿透、拉力、速度与距离 |
| 接触、碰撞与无敌 | overlap、U/unit、U/player | physics、physics_math、core | 行为 | contact_solver 76 项、contact_timing 24 项、invulnerable 16 项，另有两组 Godot 碰撞诊断 |
| 同帧等距入区的目标顺序 | weapons/weapon、overlap | core、weapon_ranged | 无 | 0 组同帧顺序差分，分帧对照见瞄准行 |

### 敌人、召唤物与生态

| 系统 | Godot 源码 | 仿真模块 | 方式 | 测试与范围 |
| --- | --- | --- | --- | --- |
| 敌人出生属性与攻击参数 | E、U/neutral、S/entity_service | waves、attacks、enemy_modifiers | 确定性 | enemy_oracle，92 普通、30 精英、6 首领、3 中立，212 条攻击，131 × 40 + 3 = 5243 组，含危险 0、6 和第 1～60 波的 9 个取样点 |
| 敌人移动 | U/movement_behaviors、E | enemy_motion、core | 确定性 | enemy_motion_oracle，29 种场景主体，48 组共 8740 帧，46 组严格比较运动，另 2 组碰撞用末帧容差 |
| 攻击、冲锋与召敌 | E/attack_behaviors、E/bosses | attacks、core | 确定性 | 同上 48 组，5 类攻击脚本，核对事件帧、弹数、坐标、召敌种类和 RNG |
| 首领阶段与丛林特例 | E/bosses、E/jungle | core、enemy_motion | 行为 | jungle_enemies 244 项、brachio 63 项，含腕龙首帧 200 像素内的足部生成请求、玩家离开后的落点与伤害转发 |
| 敌人诅咒与进化阵营 | dlcs、S/run_data、S/zone_service | enemy_curse、enemy_evolution | 行为 | enemy_curse 243 项、evolution 79 项，含中立候选、机械与突变阵营 |
| 受击减益与生命周期 | effect_behaviors、E/enemy | enemy_hit_effects、enemy_lifecycle、enemy_pool | 行为 | enemy_hit_effects 905 项、enemy_pool 1214 项，含叠加、移除、回收复用 |
| 敌方弹道与地面伤害 | projectiles/bullet_enemy、projectiles/bullet_hells、entities/gpe | bullet_hell、puddles、core | 行为 | enemy_projectiles 49 项、bullet_hell 43 项、puddles 42 项，逐帧差分另查发射事件 |
| 中立单位与树木交互 | U/neutral、global/entity_spawner | neutral_events、core | 行为 | neutral_events 123 项、neutral_physics 60 项 |
| 召唤物解析与继承 | entities/structures、U/pet、S/pet_service | summon_stats、structures、pet_attacks | 确定性 | summons_oracle，41 个场景引用资源加 3 个特殊资源，53 行 × 10 组属性 + 10 组带武器配置 |
| 炮塔、地雷与结构池 | entities/structures、global/entity_spawner | structures、structure_pool | 行为 | item_structures 61 项、structure_pool 56 项，character_summons 另测炮塔数量上限 |
| 宠物碰撞、移动与攻击 | U/pet、U/target_behavior | pet_motion、pet_attacks、primal_pets | 行为 | pet_body 654 项、pet_motion 129 项，覆盖实体和移动，召唤物属性见上一组差分 |

### 经济与波间决策

| 系统 | Godot 源码 | 仿真模块 | 方式 | 测试与范围 |
| --- | --- | --- | --- | --- |
| 材料、消耗品与箱子掉率 | main、S/item_service、S/run_data | loot、scalar_events | 确定性 | economy_oracle[loot] 7 波次 × 4 配置，168 次字段比较，含负幸运、敌群、箱子数和拾取倍率 |
| 收获、经验与升级门槛 | main、S/run_data | progression、core | 确定性 | combat_oracle[economy] 521 例，progression 另测第 40 帧和 20→21 波收获变化 |
| 商店稀有度与升级等级 | S/item_service、items/upgrades | loot、progression、weapon_shop、upgrades | 确定性 | economy_oracle[tiers] 4 人 × 16 波次 × 4 配置，2304 次字段比较 |
| 商店候选池与偏好 | S/item_service、items/characters | weapon_shop、loot、progression | 确定性 | economy_oracle[pools] 95 组，3135 次比较，含禁用内容、进化和偏好 |
| 价格、回收与刷新费 | S/item_service、ui/menus/shop、S/run_data | progression、weapon_shop | 确定性 | economy_oracle[prices] 5 人 × 9 波次 × 4 配置，111060 次字段比较 |
| 禁售令牌 | ui/menus/shop/shop_item | progression | 确定性 | economy_oracle[tokens] 3 人 × 2 种状态，12 次比较 |
| 购买、锁定、合成与回收 | ui/menus/shop/base_shop、S/run_data | weapon_shop、progression | 行为 | shop_lock 43 项，weapon_shop 含 Bull、Knight、Demon、满槽自动合成和价格冻结 |
| 宝箱选择、回收与机械武器 | main、items/consumables、dlcs | progression、loot、weapon_meca | 行为 | loot 测普通、物品箱和稀有层，characters[14] 测 Survivor 的动作 29、51，progression 测回收 |
| 波末转换、升级与进店 | main、ui/menus/shop | progression、character_runtime | 行为 | progression 测延迟结算，economy 的 3 组用例含升级重抽，weapon_shop 测 Demon 金钱换生命 |
| Gangster 偷窃与额外精英 | dlcs/dlc_1/characters/gangster、ui/menus/shop | progression、state | 无 | 本分支 0 个偷窃动作，角色提取和效果消费各报告 2 行，合并 F 线后复核 |

### 随机数、训练接口与整局

| 系统 | Godot 源码 | 仿真模块 | 方式 | 测试与范围 |
| --- | --- | --- | --- | --- |
| 随机数流与取样 | S/utils、Godot 全局随机数 | rng、rng_f64、rng_jump | 确定性 | rng 15 例，含两条流各 5 个整数和浮点种子配置，rng_jump 1061 项，rng_coverage 扫描站点登记 |
| 粒子与动画回调 | U/player、particles | player_visual | 确定性 | player_visual 35 例，2 种区域粒子各 10 组、5 种动画 × 3 档播放速率 |
| 音效随机数消耗 | S/sound_service、U/unit、weapons | birth_audio、combat_audio、weapon_audio | 行为 | audio_rng 25 项，另有 birth_audio、combat_audio、weapon_audio 三个专项文件 |
| 动态效果与触发器 | effects、effect_behaviors | scalar_events、temporal_events | 行为 | scalar_events 113 项、temporal_events 90 项，effect_consumers 和 effect_consumers_v2 验证具体效果 |
| 状态容量与池溢出 | global/entity_spawner、projectiles | state、capacity、enemy_pool | 行为 | capacity 20 项，core 含满弹池、精英槽压力，accept 限制 BtState 字节数 |
| 观测编码与动作掩码 | 桥接 rl_obs.gd、rl_run.gd | core、weapon_observe、state | 行为 | bridge_obs_parity 4 例，含 Knight 商店高编号探针，weapon_observe 141 项，policy_export 核对动作映射和掩码 |
| 策略前向计算 | policy/brotato_policy.gd | bridge、策略导出器 | 确定性 | policy_export 的 test_godot_forward_matches_the_reference，1 组导出模型，比较 logits、价值、掩码与动作 |
| 终止、奖励与自动重置 | main、S/run_data、训练环境 | reward、core | 行为 | reward 19 项、multi_char 54 项，另查角色和波次奖励开关 |
| CPU 与 GPU 一致性 | 共用仿真核 | core、cuda_layout、state | 行为 | cuda.cu 默认 800 万次数学采样、轨迹步数参数 20000，另有 gpu_combat、gpu_physics、gpu_spawn 等，本轮未运行 |
| 生存波次与战斗时长 | main、桥接 eval_game.py | R 线 distribution_sim.cpp | 分布 | distribution.py 的 test_real_core_against_recording，8 条已有真机记录，分析到达波次、时长和死亡 |
| 材料、掉落与商店构成 | main、S/item_service | R 线 distribution_stats.py | 分布 | 同一批 8 条记录，比较材料、消耗品、箱子和商店等级，含 16 个道具报价样本 |
| 逐波兵种与弹幕密度 | zones/wave_manager、global/entity_spawner | R 线 wave_distribution.py | 分布 | compare_distribution.py 的 --until-wave 模式，15 项指标，distribution.py 另以 2 个仿真种子检查到第 30 波的统计处理 |
| 全角色策略真机验收 | main、桥接 rl_run.gd | bridge/eval_game.py、core | 无 | 本分支 0 份同一策略覆盖 74 人、危险 6、无尽模式的验收结果 |

## 验证缺口与处理顺序

本轮优先补测会改变所有角色战斗分布、且可直接在 Godot 中复现的三项规则。精英计划决定哪些波次可以安排梦魇事件。两者都会消耗后续首领抽取所用的全局随机数。原有用例使用旧版种子或仅验证数量、候选区间与互斥关系。

| 顺序 | 本轮补测 | 新增验证和修复 |
| --- | --- | --- |
| 1 | 精英与敌群 | 依照 `run_data.gd:1126–1225` 先判类型，再从空闲波次用全局流选取，最后抽精英并移除。恢复 Jack、Gangster 禁敌群、Ogre 前两次强制敌群、第三次强制精英，以及 Veteran 的无尽额外敌群和排序。 |
| 2 | 危险 6 迷雾与弹幕 | 对照 `run_data.gd:1067–1123` 实际使用的两个波次数组，逐波比较排除精英与敌群后的选择。修正上游计划后，事件抽取逻辑通过。 |
| 3 | 首领组合 | 按 `run_data.gd:895,957,1030–1054` 和 `difficulty_selection.gd:97–120` 先走默认难度重置，再应用难度资源。修复丛林固定单首领额外消耗随机数的问题。 |

`test_brotato_schedule_oracle.py::test_schedule_matches_engine` 的输入为 Well Rounded、Jack、Gangster、Ogre、Veteran × 区域 0～2 × 危险 1、2、4、5、6 × 弹幕设置 0～2 × 种子 1、17、29、4711。每组先生成战役计划，再按 `main.gd:1243–1245` 生成基准波 20、20、30，重复调用检查幂等性。比较精英与首领场景路径、类型、顺序、事件掩码，最后比较全局流和 Utils 流各自下一次整数抽样。单独的 Bull 开局回归保留在 `core[45]`。

### 剩余问题

按对训练决策和最终验收的影响排序。前两项分别需要验收策略和跨分支接口。

| 优先级 | 范围 | 影响与下一项验证 |
| --- | --- | --- |
| 1 | 全角色危险 6 无尽策略 | 现有 R 线脚本集中在单一角色和区域。固定同一 checkpoint、解锁状态、首武、难度与区域，逐角色记录配对种子数、到达波次、死亡率、波次相对差和置信区间。单列超时和未结束局，按 15% 目标检查。 |
| 2 | Gangster 偷窃 | 当前动作表缺偷窃，训练无法选择该操作。合并 F 线后核对成功、失败、次数耗尽、锁定商品、额外精英及下一波观测，再收紧四行基线。 |
| 3 | 深层无尽与实体容量 | 新计划只差分到 39 波，生成表到 60 波。`oe_wave` 是单字节，超过 255 的事件会被截断到 255。高密度时有实体和弹幕容量上限。补测 250～260 波跨界调度，逐波统计 oe_overflow、elite_slot_pressure、pr_dropped 和队列丢弃数。 |
| 4 | 同帧入区、密集碰撞与死亡顺序 | 等距敌人同帧进入攻击范围可能改变目标、击杀归属和掉落。补采同帧交换创建顺序、接触加投射物同时致死、多个敌人贴墙的轨迹。 |
| 5 | 多宠物、复合效果与商店序列 | 召唤物差分以属性为主，组合道具只覆盖两名角色。增加多宠物抢同一目标、触发器叠加、连续锁定刷新和跨波回收的逐帧对照。 |

### 已知近似

- `weapons/weapon.gd:267` 的等距目标依赖入区回调顺序。Godot 物理服务器的碰撞对顺序会随构建和场景创建次序变化，仿真用槽位打破同帧平局。现有 tie 场景把入区分开到两帧。重建游戏包后应重采原包的帧级参考轨迹，见 `bridge/state_contract.json`。
- 碰撞求解的接触顺序会累积位置偏差。敌人差分中 chaser_pair 和 chaser_wall 保留最大坐标偏差，门禁比较末帧间距或横坐标差小于 2 像素。其他运动场景的绝对坐标容差为 4 × 2⁻¹² 像素，玩家为 2 × 2⁻¹² 像素，覆盖单精度运算和序列化舍入。
- 商店、掉率、刷怪等模块分别比对概率、候选和受控抽样。整局的物理和音效回调会改变后续取样次序，整局验收用分布对比。CPU/GPU 逐位一致验证相同仿真规则的实现，游戏规则依据来自 Godot。
- 固定数组限制每个环境的内存。检查容量标记后再统计波次分布，区分源码的普通敌人数量限制和仿真池满导致的丢弃。物理、容量和整局偏差都需单独复核，即使提取器没有新增 gap。

## 游戏更新或新 DLC 时的步骤

### 1. 保存版本与重新解包

记录游戏和两份 DLC 的版本、启用列表、包 SHA256、Godot 构建、GDRE 版本及旧代码提交。保留旧目录和旧轨迹。使用有读取权限的发行包，在仓库外的空目录恢复资源。以下命令从仓库根目录的 Linux 登录 shell 执行，`PACK`、`GDRE`、`VERSION` 由本次发行包决定。

```bash
export BROTATO_GAME_ROOT="$HOME/game/$VERSION/recovered"
python3 Pufferlib/ocean/brotato/recover_game.py \
  --pack "$PACK" --gdre "$GDRE" --output "$BROTATO_GAME_ROOT"
python3 Pufferlib/ocean/brotato/recover_game.py \
  --pack "$PACK" --output "$BROTATO_GAME_ROOT" --reuse
```

当前版本使用单包。若新版拆成独立 DLC 包，可加 `--dlc-pack` 与 `--dlc-output` 单独校验。提取器和 Godot 探针都读取同一个 `BROTATO_GAME_ROOT`，需先按实际资源挂载路径准备包含 DLC 的完整工程。核对 `project.godot`、`gdre_export.log`、`singletons/item_service.tscn`、区域和 DLC 清单。保留解包目录只读，发行包、反编译工程和素材均留在仓库外。

### 2. 重新提取并定位差异

在干净的工作区运行下列命令。需要 Python 3、uv、g++ 和可运行的 Godot 3.7-dev1，无图形会话时使用 xvfb-run。脚本默认读取 `$HOME/game/v1.2.0.7/recovered` 和 `$HOME/tools/bin/godot-3.7-dev1`。

```bash
BROTATO_GAME_ROOT="$BROTATO_GAME_ROOT" BROTATO_GODOT="$HOME/tools/bin/godot-3.7-dev1" \
  bash tools/brotato_absorb_check.sh
```

脚本复用 `Pufferlib/tests/accept/accept.py` 的 EXTRACTORS，依次执行 items（含 item_sets、weapons）、gameplay、physics、upgrades、characters、curse、movement、hit、audio、bullet_hell、evolution。physics 读取 gameplay 输出的波次表。脚本还会重建 `tests/brotato_state_fields.inc`，比较生成前后的文件摘要，检查消费者、gap、RNG 和全部 Godot 差分，输出各组通过数。脚本直接写入工作区的生成文件，保留现有基线。与 accept 共用生成文件和 `build/oracle`，按顺序运行。

- `regen` 失败时先看 `Pufferlib/build/absorb/regen_*.log` 和生成文件差异。新内容首次生成通常有差异。核对新增、删除、重命名、数组顺序、默认值和 ID 映射，修提取器后重跑到逐字节一致。若提取中断，先排除该错误再解释后续结果。
- `<tool>: gap: unmodeled ...` 标出未知的资源、字段、效果键或脚本。检查 `tests/accept/baseline/gaps.txt` 中的新增和关闭记录，按源码分支实现逻辑与边界测试。更新表头只通过提取器完成。
- `effect_consumers: gap: unmodeled ... key=... (res://... #次数)` 表示某效果行在运行时函数中缺少对应操作码或键，且缺少有效登记。扫描范围为当前 1493 行。逐项检查 [效果消费者表](brotato_effect_consumers.md) 的路径、类、键、出现次数、消费函数与测试。仅界面用途需要写出源码位置与读取范围。静态引用仍需用真实道具触发行为验证。
- 新随机调用按 `bridge/check_rng_coverage.py` 的结果核对 `bridge/rng_site_coverage.json`。影响伤害、位置、掉落、生成或商店的调用登记为 MODELLED，给出仿真入口和源码依据。未覆盖文件数基线为 0。
- 汇总表中任一项失败、oracle 缺失结果或跳过时返回非零。明细见 `build/absorb/oracle.log`、`oracle.xml` 和 `build/oracle/`。当前基线共 4 行 gap，其中 2 行是消费者记录，合并计算时去重。

### 3. 更新验证样本并重跑

脚本发现所有 `tests/test_brotato_*oracle*.py`，并追加随机数、玩家视觉回调、观测桥接、Godot 策略前向。当前共 14 组。每次版本更新重跑全部组，按以下依赖定位失败。

| 变化 | 重点检查 |
| --- | --- |
| 角色、DLC、道具、效果与套装 | character、item、weapon_godot、summons、economy，核对 DLC ID、角色数、道具数和全部武器等级 |
| 区域、难度、精英与敌人资源 | enemy、schedule、enemy_motion，核对敌人场景清单、阵营、事件、刷怪表和深波生成 |
| 战斗、物理、召唤物、动画 | combat、summons、enemy_motion、player_frames、weapon_godot、rng、player_visual，保留阈值、互斥分支与随机数后继值 |
| 价格、掉落、升级与波间转换 | economy、combat、item，再运行 shop_lock、weapon_shop、progression 行为测试 |
| 引擎、桥接或策略布局 | 全部 oracle、bridge_obs_parity、policy_export、train_meta 和真机桥接测试 |

更新固定数量、场景路径、探针引用的源码片段和版本断言时，用解包清单或 Godot 输出确定期望。新增机制至少保留一例阈值、上限或互斥条件，禁止用生成表构造独立期望。新增差分文件采用上述自动发现规则。

### 4. 处理观测、动作与 checkpoint

本分支的 `bridge/state_contract.json` 版本为 6，观测 484 个浮点数，动作 52 个。合并后重新读取实际布局。改变字段位置、缩放、物品 ID 语义、动作含义或掩码时同步更新 `brotato_state.h`、`bt_core_observe`、`bt_action_legal`、桥接的 `rl_obs.gd` 与动作处理、状态契约版本、策略导出器和训练配置。在 `Pufferlib/` 下执行以下命令。

```bash
python3 ocean/brotato/bridge/gen_obs_tables.py --output build/brotato_obs_tables.json
python3 tools/brotato_train_meta.py layout
python3 tools/brotato_train_meta.py verify-checkpoint --checkpoint "$CKPT" --require-state
```

分别保存新旧布局、`layout_hash`、模型和训练状态。本次布局哈希为 `8a09bb5c41c0667b778acad41572d17991857f51c09e2617bca026fdeebe5675`。WSL 读取 Windows 工作树时，若 `base_commit` 显示 `unknown`，在 Windows 侧用 `git rev-parse HEAD` 记录实际提交。哈希覆盖字段描述、动作映射和契约版本，另需比对资源 ID 语义和合法动作掩码。

校验通过且语义一致才原样续训。布局不兼容时从新模型开始，或按显式映射迁移输入列和输出行，初始化新增参数，重建不兼容的优化器状态，另存新模型和元数据。用固定观测重新验证前向、合法动作、序列化与短程续训，重新采集对应版本的轨迹。

### 5. 引擎门禁与最终验收

在 `Pufferlib/` 的登录 shell 中执行。以下基线提交用于本次 B18，后续版本替换为更新前已经验收的提交。

```bash
BROTATO_TEST_JOBS=4 bash tests/accept/accept.sh --engine --base d49fe08
```

检查 `build/accept/tests/status` 和 `tests.log`，核实实际执行与跳过原因。确认 gap、失败名单和 RNG 覆盖只收紧、角色下限只提高、状态大小符合预算，再加 `--update-baseline` 更新并审查差异。本次角色下限为 74，状态大小为 1561336 字节。另行使用具备发行包和 GDRE 的环境运行 `BROTATO_RUN_LIVE_TESTS=1` 的 live_bridge 7 项，合并时执行 CPU/GPU 一致性检查。R 线先复核脚本分布，再按相同模型和实际客户端配置做策略验收，保存分角色结果、有效局数和版本信息。
