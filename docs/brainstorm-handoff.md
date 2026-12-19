# 土豆兄弟（Brotato）最新版本适配与全角色 RL 训练 — 前期调研与架构讨论纪要

本文档汇总了前期技术调研、本机 Steam 游戏包实测以及多轮方案讨论的核心结论，供项目初始化与后续技术决策参考。

---

## 1. 项目目标

1. 基于现有开源方案或重构底座，完成《土豆兄弟》（Brotato）最新版本（**v1.2.0.7 + 双 DLC**）的资产提取、无头仿真与真机桥接适配。
2. 扩展支持更多直至全部 **74 个角色**与完整游戏机制（含第二 DLC《史前惧兽》的进化系统与丛林地图）。
3. 设计并训练面向全角色的强化学习策略，充分利用已有的云端算力资源，最终在原版客户端闭环验收。

---

## 2. 现有开源方案调研结论

| 项目 | 路线 | 当前能力与评测表现 | 局限 |
| --- | --- | --- | --- |
| **[IlyaasK/brotato-rl](https://github.com/IlyaasK/brotato-rl)** | C/CUDA 无头模拟器 + PufferLib PPO + 原版 Godot 3.7 无头评估桥接 | 1000 亿步训练（单张 RTX 5070 耗时 8h23m，吞吐 3.3M–3.7M 步/秒，显存 7.8 GiB）。针对「恶魔 · 危险 5 · 无尽」：原版 Steam 客户端（Seeds 1–8）平均 22.63 波、第 11 波精英 100% 通过、第 20 波通关率 50%（最高约 35 波）；`brotato_fast` 平均 35.08 波、第 20 波通关率 84.4%（最高 75.08 波）。 | 对齐基线为 v1.1.14.6 + DLC 1；仅含 3 个角色（公牛、骑士、恶魔）；高速核做了大量针对恶魔流的硬编码裁剪。 |
| **[guenichone/brotatoai](https://github.com/guenichone/brotatoai)** | Godot ModLoader + Python SB3 PPO | 原版环境天然兼容全角色。 | 受客户端帧率限制，采样吞吐低；无量化通关数据。 |
| **[edgebay/brotato-ai-player](https://github.com/edgebay/brotato-ai-player)** | 截屏 + YOLO 分类 + RapidOCR + SB3 `CnnPolicy` PPO | 仅控制战斗移动，预训练权重针对「全能者 + 远程 + 难度 0 通关第 20 波」。 | 不含商店与升级决策，单环境实时采样仅约 24,576 步/小时。 |
| **[Niketw/brotato-rl](https://github.com/Niketw/brotato-rl)** | Unity 复刻 + ML-Agents PPO | 仅 5 个简化波次的走位与拾取训练。 | 不含原版角色、武器库与商店体系。 |
| **[boardengineer/botato](https://github.com/boardengineer/botato)**（非 RL 参照） | 启发式自动走位 Mod | 玩家管商店、脚本管走位时 v2.0 可全角色高难度（危险 5/6）通关。 | 非强化学习，高频刷怪场景易被逼入角落。 |

---

## 3. `IlyaasK/brotato-rl` 源码实测审计（关键架构发现）

直接审查该仓库核心文件后确认，项目包含两套无头体系（三个仿真/运行模块），实际维护了 **3 份独立玩法实现**（合计约 16,500 行 C/CUDA）：

1. **静态资产提取管线（`Pufferlib/ocean/brotato/extract_*.py`，共 8,259 行 Python）**
   - `extract_items.py`（2,091 行）、`extract_weapons.py`（1,465 行）、`extract_gameplay.py`（3,268 行）、`extract_physics.py`（783 行）、`extract_characters.py`（652 行）。
   - 解析反编译后的 `.tres`/`.tscn` 文本资源，生成约 1.5 万行 C 常量头文件；`brotato_item_effects.h` 已定义 44 类 `BT_ITEMEFF_*` 操作码（含 Paws & Claws 宠物）。
2. **原版 Godot 3.7 无头评估桥接（`Pufferlib/ocean/brotato/bridge/`）**
   - `build_mod_pck.py` 使用 `GDRE Tools --headless --pck-patch` 生成带 ModLoader 插件（`rlbridge-headlessrl`）与离线 Steam 补丁的副本 PCK（原包保持只读）。
   - `run_game.sh` 用匹配的 Godot 3.7-dev1 二进制配合 `--no-window`、`xvfb-run`、独立临时 `HOME` 与看门狗启动并发评测。
   - 动作通过 Godot 原生 `analog_move_*` 输入路径与游戏自身商店处理器注入；推理通过进程内 C++ GDNative 动态库（`libbtpolicy.so`）达到约 20× 实时倍速。
3. **位级对齐参考核（`ocean/brotato/brotato_core.h`，7,863 行 + `brotato_state.h` 2,143 行 + `brotato_physics.h` 1,881 行）**
   - 逐帧复刻 Godot 3 物理接触求解、RNG、刷怪队列与召唤物生命周期；执行 **33 种 `BT_ITEMEFF_*` 效果操作码**；有 74+ 项单测及真机轨迹回放（`replay_cpu.py`）。
4. **CPU/GPU 高速训练核（`brotato_fast_core.h` 4,138 行 + `brotato_fast_gpu.cuh` 4,575 行）**
   - **重要实测发现**：尽管加载了 247 道具表，`brotato_fast_core.h` **仅引用 1 种通用操作码（`BT_ITEMEFF_EFFECT` 基础属性叠加）**，其余仅硬编码了约 25 个恶魔无尽流核心道具（如 `Padding`、`Tardigrade`、`Spicy Sauce`、`Garden`、`Anvil`、`Sharp Bullet`、`Bandana`、`Giant Belt` 等）为 O(1) 计数器；炮台、宠物、燃烧链等 32 类复杂效果仅存在于 `brotato_core.h`。
   - `brotato_fast_gpu.cuh` 为独立重写的位打包 SoA CUDA 核（4 个 CUDA Graph 核函数 + 13 KB 共享内存空间哈希 + 直接 `__nv_bfloat16` 观测输出），状态结构与网络输入硬编码固定 6 武器槽与恶魔经济奖励塑形。

---

## 4. 本机最新 Steam 游戏包实测画像

本机安装目录：`F:\steams\steamapps\common\Brotato`（请保持只读，勿原地修改）

- **版本与引擎**：`Brotato.exe` **v1.2.0.7**（Steam BuildID `27439978`），引擎 **Godot 3.7.0**（与 `IlyaasK/brotato-rl` 所用 Godot 3.7-dev1 同代）。
- **打包与加密**：`GDPC` PackFormat `1`，**未加密（加密文件数 0）**。本体、DLC 1（`dlc_1` 深渊魔物）与 DLC 2（`dlc_2` 史前惧兽）全部合包在单一 `Brotato.pck`（282.8 MB，12,096 个文件）内。
- **资产与脚本统计**：
  - `.tres` 文本资源 **5,036 个**、`.tscn` 文本场景 **555 个**（包内均为明文）。
  - 角色总数：**74 个**（`dlc_1/characters/` 14 个 + `items/characters/` 60 个，含本体、免费更新与 DLC 2 全部角色）。
  - 武器品阶定义 `*_data.tres`：341 个；道具定义 `*_data.tres`：242+ 个；地图 3 张：`zone_1_crash`、`zone_2_abyss`、`zone_3_jungle`。
  - 脚本总计 **636 个**（`.gdc` 字节码 599 个 + `.gd` 明文 37 个）。剔除 `ui`（156）、`addons`（36）、`visual_effects`（10）、`particles`（3）后，核心玩法脚本约 **420 个**，其中效果系统高度模块化，集中在 `effects/`（80 个）与 `effect_behaviors/`（16 个），共 **96 个脚本**。

---

## 5. 最新版本（Update 1.2 + DLC 2《史前惧兽 / Primal Dread》）增量机制

- **进化系统（Evolution）**：双向互斥成长属性，拾取蓝色机械零件推进正向**机械化路线（Mecha）**（波间自选强化武器词条；敌人进化激光与减速油渍），拾取黄绿色异变原体推进负向**异变路线（Mutant）**（随机复制已有道具并剥离负面属性；敌人进化酸液与高侵略性集群）。
- **10 名新角色**：考古学家（Archaeologist）、纵火犯（Arsonist）、穴居人（Caveman）、机械体（Droid）、变异体（Variant）、疯狂科学家（Mad Scientist）、偷猎者（Poacher）、幸存者（Survivor，8 武器槽且商店禁买武器）、时间行者（Time Shifter）、老兵（Veteran）。
- **新增内容**：丛林地图 20 波敌人/精英/Boss、17 种新武器、40 件新道具（含 3 种新宠物）。
- **Update 1.2 规则变动**：新增物品套组（可独立开关诅咒/进化）、禁用次数改为每 4 波（至 20 波）获取且禁用锁定物品同步解锁、部分老角色初始自选 2 把武器、特定角色升级选项过滤无效属性、多款武器瞄准/弹跳/召唤机制重做。

---

## 6. 二次开发架构建议与成本评估

### 推荐架构方向（路线 B / C）

- **避免沿用三套仿真并存硬扩**（工作量约 6–9 人月，且每次官方补丁需同步维护三份代码）。
- **先收拢为单一设备无关 C/CUDA 仿真核**：以 `brotato_core.h`（已含 33 种操作码）或统一后的通用核作为单一真相源，放弃独立双写的 4,575 行手工位打包 GPU 核。即便吞吐从 370 万步/秒降至 80 万–150 万步/秒，在 Colab A100 上依然极快。
- **分阶段推进（路线 C，最低风险）**：
  - **阶段 1（1.5–2.5 人月）**：v1.2.0.7 解包与差异扫描 → 升级 `extract_*.py` 适配单包布局 → 修复 `bridge/` 真机评估 → 收拢单一仿真核 → 先覆盖 15–20 个代表流派角色（远程/近战/工程/元素/经济/进化）并验证多角色 RL 收敛。
  - **阶段 2（1.5–2.5 人月）**：补齐剩余角色与全部 96 类效果脚本，完成全 74 角色训练与真机验收。

### 全角色 RL 建模方向

- **单模型可行性**：底层战斗走位表征高度共享，引入「角色 ID 嵌入 + 结构化被动特征向量 + 地图 ID」并扩展武器槽观测/动作至支持 0–12 槽位（多面手 12 槽、公牛 0 槽、独臂 1 槽）后，单一模型完全可覆盖全 74 角色。
- **推荐模型结构**：
  - 主干扩容至 **5M–20M 参数**；共享底层战斗感知主干，中高层引入 **FiLM** 或 **轻量 MoE（8–16 专家）**按角色特征解耦经济与构筑梯度冲突。
  - 采用 **PopArt** 对各角色回报做独立归一化，移除恶魔专属奖励塑形，改以通用波次推进/存活/击杀/通关为主奖励。
  - 采用自适应难度采样（类似 **PLR**），提高弱势角色并行环境配额。
  - 若同时追求全角色无尽高波次极限表现，可在「单一通用主干」之上叠加「分角色轻量微调 / LoRA Adapter」。

---

## 7. 可用训练算力资源

- 用户持有 **Google AI Ultra** 订阅，每月赠送约 **1,000–2,000 Colab Compute Units（CU）**，未使用额度滚动保留 90 天，支持 **最长 24 小时后台持续运行**。
- **显卡选择**：优先使用 **NVIDIA A100（40/80 GB）** 或 **L4（24 GB）**、**H100（80 GB）**（原生支持 BF16）；**禁用 T4**（不支持硬件 BF16）。
- **算力余量**：A100 上单次 1000 亿步（原版 612.5K 规模）约需 5.5–8 小时、消耗 40–88 CU；1–2 个周期的赠送额度即可覆盖全 74 角色的联合预训练、分角色微调与多轮调参。需配置定时向 Google Drive 持久化 Checkpoint 以支持 24 小时断点续训。

---

## 8. 建议的首个验证步骤

1. 拉取或参考 `IlyaasK/brotato-rl` 源码作为基线。
2. 使用 GDRE Tools 将本机只读副本 `F:\steams\steamapps\common\Brotato\Brotato.pck` 解包至工作区外或 `.gitignore` 忽略的临时目录（注意：切勿将任何游戏原版 `.pck`、解包资产或反编译源码提交至 Git）。
3. 编写差异扫描脚本，产出三份精确清单：
   - v1.2.0.7 相对 `brotato-rl` 基线（v1.1.14.6）的核心 `.gd` 变更列表；
   - 全部 74 个角色引用的 `effects/` 与 `effect_behaviors/` 脚本中尚未覆盖的清单；
   - `rlbridge-headlessrl` 在 v1.2.0.7 下受影响的钩子与接口变更清单。
