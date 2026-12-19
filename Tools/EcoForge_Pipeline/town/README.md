# EcoForge Town v4

在 UE「工具 → NPC Studio」中点击「校验并导入 UE」发布 NPC 四表。旧网页入口已退役。命令行和 Python 草稿只生成独立快照，不能把 `output/town_active` 或其子目录作为导出位置。

在 `Tools/EcoForge_Pipeline` 下运行。黄金包和校验命令全程离线。

```powershell
.\.venv\Scripts\python.exe cli_town.py build-golden
.\.venv\Scripts\python.exe cli_town.py validate --bundle output/town_golden
.\.venv\Scripts\python.exe -m pytest tests/test_town_pipeline.py -v
```

## 在黄金包上新增一名居民

```powershell
.\.venv\Scripts\python.exe cli_town.py generate --base output/town_golden --faction Town --request "增加一位傍晚散步的居民" --provider mock --fault ability --output output/town_demo
```

离线 Mock 按 ID 选取黄金角色模板，忽略自然语言。上例先给居民挂上需要战斗能力的守镇反应，校验会输出 `MISSING_REQUIRED_ABILITY`，第二次调用只恢复反应配置。换用 `--fault schedule` 可以演示一分钟重叠。多领域错误直接拒绝，第二次调用后仍有错误也会拒绝发布。

实际生成可使用以下命令。Codex 继承 v3 的执行参数，会绕过审批和沙箱，仅用于可信输入和环境。OpenAI 兼容服务可用 `--provider openai`，沿用 v3 的 `OPENAI_MODEL`、`OPENAI_API_KEY` 和 `OPENAI_BASE_URL`。

```powershell
.\.venv\Scripts\python.exe cli_town.py health
.\.venv\Scripts\python.exe cli_town.py generate --provider codex --base output/town_golden --npc-id 100009 --request "旅客小林，白天在酒馆喝酒，夜间在客房休息，使用 HomeBed 绑定，遇袭回房避险"
```

- `--faction Town` 和 `--faction Bandit` 共用 100009 起的六位编号，切换阵营保留原 ID。指定已有 `--npc-id` 会替换旧包中对应角色的分区。
- 省略 `--base` 时只带入黄金公共反应库，建立单角色包。指定旧包时先校验七个文件。自定义反应通过 `customReactions` 追加定义，再用 `reactionIds` 挂载。调整共享定义时请使用新 ID，旧定义会保留。
- 省略 `--output` 时生成到 `output/town/<随机版本号>`。发布前在同级临时目录回读验证。已有发布目录只接受逐字节相同的重建。请勿手工改动单张表或重新格式化 JSON。

## UE 数据约定

主表、身份、日程和反应分别从 100001、200001、300001 和 400001 开始，行键均为六位数字字符串。主表通过 IdentityRowId、按时间排列的 ScheduleRowIds 和按优先级排列的 ReactionRowIds 引用三张表。Reactions 中的启用状态按同一顺序绑定。模型返回的自定义反应编号仅作为草稿内的别名，合并前自动分配新号并改写挂载项。

默认资源根为 `/Game/EcoForge/DataTown/SlotA`。四张 `DT_*.json` 是行数组，`manifest.json` 记录结构名、路径、行数和 SHA-256，`bundle_state.json` 保存完整表快照，`validation_report.json` 记录发布候选包的最终检查结果。

UE 5.5.4 的 `DataTableFunctionLibrary.cpp` 将 JSON 交给导入工厂，`DataTableJSON.cpp` 对单个结构体和数组元素都可递归调用 `ReadStruct`。`GameplayTagContainer.h` 中的反射字段为 `FName TagName`。所有表统一导出 `{"TagName":"Ability.Combat"}` 形式，空值为 `{"TagName":""}`。语义输入中的颜色按 sRGB 转换为线性 RGB，Alpha 固定为 1。

日程使用左闭右开的整数分钟区间，跨日拆行。反应保留跨日窗口，全天用 0 到 1440。同一 NPC 挂载的所有反应都要求能力、阵营和归属匹配，只有启用的反应参加优先级遮蔽检查。

## 第三阶段的制作约定

- 日程主活动可带 `weight` 和 `alternatives`。每个候选只含活动、能力、目标、绑定、共享组开关和权重。候选继承整个时段，不嵌套、不单列日程 ID。正整数 7 和 3 等同于 70 和 30。原单活动默认权重 1。
- 日程默认持续执行。勾选「每时段只执行一次」会将草稿 `oncePerSlot` 写入日程表的 `bOncePerSlot`。任一候选成功完成后，本时段剩余时间待命，仍可响应事件。未到时间的单次时段不会被提前借用。执行失败或被打断可重试。持续占用、等待和无限循环的能力仍按自身流程运行，开关只限制完成后的重启。
- DT 在原行增加 `Weight` 和 `Alternatives`。跨午夜的概率或单次时段在次日凌晨行标记 `bContinuesPreviousDay`，编辑时还原为一个时段。每个 NPC 实例独立记录逻辑时段和起始游戏日。跨午夜沿用选择与完成记录，次日进入新时段重新执行。记录只保留到该 NPC 卸载。旧数据缺少开关时默认关闭。
- 反应保持 `triggerType`、对象条件和时间窗。新增 `extraCondition` 和 `extraValue`。默认 `Always` 配空串，DT 使用 `ExtraValue=None`。区域、状态、能力按各自标签列表选择，无参数条件如 `Safe` 使用空串。选项见 `contracts.CONDITIONS`。天气触发器 `Raining` 包含暴雨，`Storm` 只在暴雨触发。
- 真实阵营保存在 `Faction`。在「专属能力」勾选「阵营伪装 · 被动」才会显示「伪装阵营」。真同伴和伪装阵营都把此人当友方，自己仍按真实阵营感知和校验反应。暂不支持动态识破、暴露身份或临时解除。
- 灰雀的正式示例为 `Bandit` 伪装 `Town`。仅挂载 400012，全天 `BanditRaidActive` 加 `OutsideArea` 和 `Area.Town`，用 `Ability.Move` 返回 `HomeTown` 范围的 `World.Camp.Bandit`。镇内不抢占，跨界会重评。详见[展示图验收](../../../Docs/Town-Next.md)。
- 区域依据角色当前坐标持续判定。`Town Area` 的 `Area Tags` 支持重叠，区域未知时跳过。选择实例绑定后仍需在生成点填入目标。配置校验无法保证地图已铺设区域、交互物或导航。
- NPC Studio 的「复制调整」为当前角色创建新定义，保留原优先级和启用状态。处理共享反应时请核对其他挂载者。
- AI 请求与定向修复都带完整字段约束。日程和反应示例见[第三阶段验收](../../../Docs/Town-Next.md#第三阶段怎样验收)。
- 原生 NPC Studio 的在线生成支持「参考居民阿花的散步」和「参考 100004 的日程」。按当前发布批次匹配全名、唯一短名或编号，向模型附加命中角色的编号、名称、日程及已启用反应编号。重名时建议指定编号。参考数据仅用于生成，不建立运行时依赖。
- 多点散步采用 `Ability.Patrol` 与 `World.WalkPoint.Town`。单点到达并停留采用 `Ability.Move`。生成端可以在待审核草稿中纠正明确的单点误配，并在回复中列出变化。手动编辑、已发布数据和明确指定单点的安排保持原意。

## 原生共享定义

UE 的 `Content/EcoForge/DataTown/Definitions/` 目录保存四张 DataTable。能力、状态、外观与动画集由原生表管理，运行时直接加载。保存原生表后，编辑器插件会同步导出到 `Tools/EcoForge_Pipeline/definitions/`，供 Python 与 AI 读取。NPC Studio 载入和生成前会重新同步。若提示表未保存，先在 UE 保存，避免导出未确认的内容。不要手工修改镜像。`Tools/UE_Scripts/ue_bootstrap_definitions.py` 仅用于从镜像恢复缺失的表，保留所有已有表。

- `DT_AbilityDefinitions` 登记能力标签、实现类、默认授予、整项能力需要的功能及组合步骤。新增组合能力请使用 Ability Studio。手工增加 C++ 能力时需注册标签并提供实现类。
- `DT_StateDefinitions` 定义状态限制。`bBlockAll` 禁用所有主动能力，`BlockedFunctions` 针对功能名生效。内置功能包括 `Move`、`Weapon`、`Interact`、`Wait`、`Pose`、`Speech`、`Query`、`Time`、`State`、`Event` 和 `Flow`。状态按并集生效。正在执行的功能被禁用时会打断并清理。`Wait` 是原生待命能力的依赖，`Time` 用于组合流程中的计时动作。
- `DT_NPCVisuals` 和 `DT_NPCAnimationSets` 见下文。共享表独立于 NPC 四表，切换 A/B 槽不会回滚这些表。新增状态、物品或归属标签时也需同步 `town_tags.json` 和 UE 标签配置。

## 实例绑定

### 日常铺设

在 NPC Studio 的每个时段选择「执行能力」「目标类型」和「匹配方式」。执行能力显示中文名、Tag 和用途，悬停可查看组合步骤和限制。去一个点停留可选「定点移动」，在同类点之间散步可选「多点巡逻」。目标类型沿用场景中的 Tag。

点击「添加时段」后，按活动选择目标类型和匹配方式。日程和反应中，自行取得目标或无需物件的组合能力可省略执行目标。物件触发条件仍要指定条件交互物。其他活动缺少目标时校验会提示时段与活动名称。出生位置由 NPC Spawner 决定。旧快照的 `SpawnObjectTag` 在导入时忽略，新生成和编辑发布的身份表不再写入。直接备份旧快照时原批次号保持不变。

### 示例 · 每天中午找铁匠表演一次

1. 在 Ability Studio 编排 `FindNPC(100001) → MoveTo → FaceTarget → AttackOnce → Say(你这个负心汉！) → End`。编号对应多个已加载实例时选最近的一个。目标缺失、并非其他 NPC 或距离超过 210 厘米，攻击步骤按失败处理。
2. `AttackOnce` 不填参数，秒数为 0。动作播放完再执行下一步，不造成伤害、不改变敌我关系。共享动画角色播放一次攻击片段，使用动画蓝图的角色沿用战斗挥击姿势。
3. 发布能力后，在 NPC Studio 授予阿花这项专属能力。将原有日程拆出 720–750 分钟的时段，选择此能力，勾选「每时段只执行一次」。时间窗可自行调整，留够走路和表演时间。成功后调试器显示「本时段已完成」。

「共享组（选填）」给「同组筛选」和显式指定 `SelfOwner` 的查找步骤使用。需要多名工人在同一场所内从一组工位中找空位时，可以给他们和这批工位设置相同的 `OwnerTag`。私人床铺或固定工位使用实例绑定即可。

同一个 NPC 的日程、候选活动和反应可以共用绑定。表里只保存用途，具体物件在关卡中的 NPC Spawner 指定。

| 匹配方式 | 配置 | 示例 |
|---|---|---|
| 能力默认或指定范围 | 在相应范围内查找同类可用物件 | 酒馆喝酒 |
| 同组筛选 | 绑定留空，要求 NPC 和物件有相同且非空的 OwnerTag | 商会成员共用柜台 |
| 实例绑定 | TargetBinding 填稳定的逻辑名，关闭同归属过滤。Spawner 必须选择物件 | 自己的床、固定工位 |

1. 在「铁匠铺睡觉」选择 `Interact.Bed`、`Ability.Interact` 和「实例绑定」。第一张床默认使用 `HomeBed`。在「绑定名称」输入「午休床」并回车，当前活动会显示「独立绑定」。通过「改用其他绑定」选择已有名称，或填入同类型已有名称，即可合并。共用时会显示引用数量和对应活动。名称长度为 1 至 64，支持中文、字母、数字、下划线、短横线和点。英文不区分大小写。不能使用物件类型、实例 ID 或 `None`。改活动名和调整时段保留绑定名，切换目标类型会解除该项的旧绑定。
2. 点击「校验并导入 UE」。检查包括同一 NPC 内绑定类型是否一致、是否误填地图 ID、是否同时勾选同归属。只检查定义时可以尚未制作地图。公共反应「回屋避险」使用 `HomeBed`，会与日程共用。巡逻路线和以事件物件为目标的反应不配置实例。
3. 在关卡中选择 NPC Spawner。展开「交互目标」，按绑定名、活动和时段核对必填项。新名称需在各生成点指定实际物件。下拉列表支持多关键词搜索，也可用吸管点选已加载的同类型物件。绑定在当前生成点保存，只记录 InstanceId，不持有跨层 Actor 引用。选择后保存关卡及对应外部 Actor。
4. 切换 NPC 或修改日程后，旧的无关绑定保留供核对，可手动移除。清除必填项后该活动会等待并报告缺失，不会改用其他物件。想恢复自动查找，请在 NPC Studio 修改匹配方式并重新发布。
5. 大量铺设时，只有需要固定实例的活动才会生成必填项。同一 NPC 配置的多个生成点可各选不同的床。实例绑定决定活动去哪里，不会阻止其他 NPC 通过独立的活动使用该物件。共享组标签不授予抢占权。被临时反应占用的单人工位可以由已绑定该工位的日程使用者接回。

### 能力授予参数

灰雀的专属能力包含巡逻和伪装。伪装通过 `Ability.Disguise` 的 `TargetFaction` 选择阵营。取消勾选会一并移除参数。改动真实阵营后若两者相同，重新选择有效的伪装目标，或取消伪装。

1. 在原生 `DT_AbilityDefinitions` 定义能力，需逐人填写的能力关闭 `bDefaultGranted`。勾选 `bPassive` 表示授予后常驻，不能配置执行步骤或执行门槛，也不能填入日程、候选和反应的执行能力。拥有能力条件仍可查询被动能力。
2. 在 `GrantParameters` 为每项填写唯一的 `Key`、策划看到的 `Label` 和 `Type`。只有枚举和标签填写 `Options`。保存后重新载入 NPC Studio。修改已发布能力的必填参数时，同步迁移使用者。
3. 勾选专属能力后按定义填写，每项恰好一次。未授予、漏填、重复、类型错误或选项越界都会拒绝发布。运行时通过当前能力实例的 `Parameters.Find<T>(Key)` 读取。参数与某次执行的目标、日程范围及组合动作的固定 `Arg` 各自独立。参数的实际效果由能力实现读取，声明本身不改变已有组合步骤。

| Type | 面板 | 合法值举例 | C++ 类型 |
|---|---|---|---|
| Boolean | 勾选框 | true、false | bool |
| Integer | 整数输入 | 3 | int32 |
| Float | 数字输入 | 1.25 | float |
| Enum | 选项下拉 | Town | FString |
| GameplayTag | 已登记标签下拉 | Interact.Bed | FGameplayTag |

AI 草稿以 `specialAbilities` 记录标签列表，`abilityParameters` 中的每项包含 `ability`、`key`、`value` 三个字符串。未使用参数时传空数组。示例为 `{"ability":"Ability.Disguise","key":"TargetFaction","value":"Town"}`。发布源仍兼容没有参数的 `TagName` 旧行。导入 UE 时转成 `GrantedAbilities` 中的 `AbilityTag` 和 `Parameters`，逐项回读校验。旧 JSON 的 `DisguiseFaction` 仅用于兼容读取，灰雀的新发布源已移除此字段。旧版二进制身份表需要通过发布源重新导入。

### 能力与旧数据

组合能力可用 `GetBinding(Interact.Bed) → MoveTo → Interact → Wait → ReleaseObject`。同类型查找沿用当前日程或反应的目标，兼容旧写法 `GetBinding(Bed)`。需要显式限定同组的查询可使用 `FindObject(Interact.Bed,SelfOwner)`。私人床位只用实例绑定。旧的自定义能力地址仍可读取。

示例关卡中五个居民的床已配置在各自生成点，老铁匠还绑定了 `WorkForge`。另一个地图需要为当地的生成点选物件。旧数据里的具体 GUID 必须改成逻辑名并迁移到对应 Spawner，旧的按类型覆盖不再改变自动匹配。保留的历史归属标签可供组内共享查询使用。

### 索引与加载

- 每个子关卡独立保存场所与物件。编辑器按完整关卡路径，在 `/Game/EcoForge/DataTown/WorldObjects/` 下生成配套 DataAsset。普通保存只处理本次写盘的层，单开子关卡与在主图中编辑共用同一份索引。无关层无需保存。世界分区地图应一并保存相关外部 Actor。提交地图时也提交对应索引。
- 持久关卡通过现有流送引用汇总数据，只保存自身内容。跨层归属在汇总后推导。PIE 优先使用编辑器中的实时改动，未加载层读取已保存索引。文件头版本不匹配的普通隐藏关卡会给出警告并跳过旧记录。缺失的层需先同步地图和索引，或打开地图后用 `unreal.TownCatalogBuilder.rebuild_object_catalog()` 回填已加载并已保存的各层。详见[双渡河制作与验收](../../../Docs/Town-Events.md)。
- 索引记录 ID、类型、归属、位置、站位和容量。运行时按 ID、类型和归属查询，实际占用跟随交互槽位更新。单独卸载交互物保留记录，销毁时移除。临时生成系统可以先用 `DeclareObject` 登记目标，在生成 Actor 前赋予同一个 InstanceId，放弃生成时调用 `ForgetObject`。
- 远处仅有记录时，支持移动的日程先走向登记站位。到附近等待目标生成，加载后重新检查归属、站位、占用和状态。无完整路径时允许部分路径并限频重试，不会以到达导航边界代替交互。没有登记坐标的目标无法提前导航。该阶段不强制加载关卡。Spawner 卸载仍会回收 NPC，离线日程和跨未加载区域的抽象寻路留待后续阶段。
- UE 自动化 `EcoForge.Town.Showcase.RemoteBedPIE` 在 PIE 副本中移除铁匠的床，按索引导航，在铁匠到达后生成同 ID 的床并检查睡眠。`EcoForge.Town.LogicalTargets` 验证 10001 个逻辑物件中的归属筛选、两公里目标、打断、覆盖、删除及释放。`EcoForge.Studio.ObjectPicker` 验证地图列表和搜索。`EcoForge.Studio.SpawnerTargets` 用临时生成点检验连续更换、移除、拒绝无关类型和切换角色后的面板内容。

## 在线草稿的独立复评

NPC Studio 与 Ability Studio 在得到可用候选后，自动启动一次新的只读模型会话。它使用同一服务、独立上下文，不读取生成方的自评。界面并排显示「生成自评」和「独立复评」，左侧保留本地行为预览。复评与行为预览仅供编辑器使用，均不写入游戏表。

| 结果 | 采用规则 |
|---|---|
| 全部符合 | 无自评缺口且通过本地校验后可以采用 |
| 待实测 | 配置符合，仍需检查场景条件，例如 Spawner 绑定、目标可达性或动画资源。仅有这类条件时可以采用 |
| 不满足或无法确认 | 保留原编辑与候选预览，禁止采用。查看引用的时段、反应或步骤，调整需求后重新生成 |
| 复评超时、漏评、重复编号、引用无效或缺少复评 | 禁止采用，不回退到生成自评 |
| 自评明确报告缺项 | 即使另一方认可也禁止采用。可以继续将缺失能力带到能力工作台 |

NPC 复评使用自动修复与散步纠正后的候选，包含反应顺序、停用状态、相关能力与参考配置。能力复评使用最终步骤、目标范围、涉及的动作说明和只读 C++ 片段。工具检查每段需求均有一份结论、引用的配置键存在。引用是否足以证明行为仍需策划核对。手工编辑、离线模板和无可用候选的失败回复不调用复评。采用后的手工修改不会获得先前 AI 的复评结论。

## Ability Studio 验收

NPC Studio 顶部的「能力工作台」只负责打开面板，保留已有的能力描述。要交接需求，请在 AI 回复的「缺少的能力」中选择一项，点击旁边的「带到能力工作台」。这会用该项的名称和动作要求替换能力描述，保留现有步骤。请复核目标、顺序和时长后再生成。切回 NPC Studio 仍可查看原回复。缺项解决后需重新生成并复评。

例如，小偷在老铁匠回店后打晕他再去酒馆。判断铁匠何时回店属于反应触发条件，留在 NPC Studio 说明。可以单独交给能力工作台评估的动作是「使老铁匠眩晕 5 秒，随后由施放者前往酒馆入座喝酒」。能力工作台仍需检查现有原子动作能否实现。交接本身不会调用模型或发布数据。

模型在同一次 NPC 生成中用 `reply.missingAbilities` 返回各项能力的 `name` 和 `requirement`，仅用于编辑器。没有能力缺口时不显示交接按钮，也不会改用整段人物描述或错误信息。查看上次回复时，交接内容以上次分析为准。

组合能力可填写三项信息。只有英文标识用于生成行名，新建时也用它登记 GameplayTag。修改已有能力的中文文本时保留英文标识即可。

| 面板字段 | 示例 | 用途 |
|---|---|---|
| 英文标识 | `ReturnToBed` | 发布时必填，修改标识可另存为新能力。已有行保留原来的 AbilityTag。 |
| 中文名称 | 回家睡觉 | 选填，保存到 `DisplayName`。两个工作台优先显示该名称。 |
| 中文注释 | 实际占床睡眠 30 秒后释放。 | 选填，保存到 `Description`。支持换行，NPC Studio 下拉菜单显示首行摘要，悬停查看全文与步骤。 |

从左侧库打开一行可以修改或清空中文文本。新建草稿使用已有标识发布时，留空的中文字段沿用已有值。注释和中文名称只用于展示，填写「占床」不会自动添加交互步骤。工作台也可通过 UE 的工具页签打开。

1. 先点「离线示例 → 回床睡觉 → 采用到编辑区」。流程为 `GetBinding(Interact.Bed) → MoveTo → Interact → Wait(30) → ReleaseObject`。另有向玩家问候、雨天收工、等铁匠回店、跟随再返回和等待指定座位。详见[原子动作手册](../../../Docs/Town-Ability-Atoms.md)。选择左侧 Patrol 或 ServeCustomer 可查看已迁移的实际流程。标记 C++ 的条目由原生类执行。
2. 点击右侧动作追加，使用箭头调整顺序。参数提示在每行标题和动作悬停提示中。行号从 1 开始。移动或删除步骤后应重新检查数字引用。「失败行」填 0 表示终止，其他值需指向后续行，最多重试 5 次。`Jump` 跳到后续行，`Loop` 的参数是回到哪一行，次数为 1 到 256。`Chance` 使用 0 到 1 的成功概率。`WaitUntil` 等待状态出现并要求超时。每个流程最多 64 步，每次激活最多执行 4096 步。
3. 「校验」检查动作、参数和控制流。「模拟流程」默认假设每一步成功，可以指定始终失败的步骤，查看重试、分支和退出。模拟不访问实际世界，路径、绑定、服务、动画与状态打断需在 PIE 中检查。
4. 「Codex 生成草稿」最多调用三次在线服务，依次筛选动作、参考选定的 C++ 片段生成、独立复评最终步骤。回复列出本次提供了实现的动作。通过校验和复评才可采用。改变原始描述后须重新生成或恢复描述。采用会清空能力名，避免覆盖旧能力。发布要求确认，新增的英文名如 `ReturnHome` 注册为 `Ability.ReturnHome`。同名更新会影响所有使用该能力的 NPC。
5. 从 NPC Studio 打开时，发布会将新能力加入可选列表。单独打开两个工具时，可在 NPC Studio 重新载入。勾选专属能力，再在日程中选用，最后校验并导入 NPC。工作台发布能力本身不会发布 NPC。进入 PIE，调试器可查看最近步骤结果。

### AI 阅读与组合权限

- 第一次请求发送需求和工作台注册的原子动作简述。工具提示和初筛共用 `AbilityStudio::Hint`。如果没有可用动作，直接说明缺口，不再发送源码。
- 第二次请求发送需求、所选动作及其简述、项目标签、流程规则和只读 C++ 片段。例如选择 `Interact` 时，本地会提取 `UNPCAbility_Program::Run` 的对应分支、`BeginInteraction` 和占位相关函数。共享分支可能包含其他动作名称，最终步骤仍只允许使用本次选中的动作。
- `town/ability_sources.py` 仅从固定的游戏源码目录按清单提取代码。模型不能提供路径或函数名。提取的内容来自磁盘，调整 C++ 后应重新编译，使运行模块与磁盘源码保持一致。发布工程时，生成工具需要能读取这些源文件。
- Codex 运行在临时目录和只读沙箱中，禁用命令行工具、外部应用、插件与联网搜索。模型通过标准输入接收参考片段，只返回结构化数据。本地程序先检查返回字段和动作范围，UE 再校验步骤与控制流。生成不写入 DT，采用和发布仍由策划操作。
- 新增原子动作时，同步更新 `FTownProgram::Actions`、执行分支、简述和 `DEPENDENCIES`。如果缺少源码、函数改名或分派结构变化导致无法识别，生成会停止。运行 `tests/test_ability_sources.py` 检查注册表覆盖和读取边界。

组合能力发布或直接编辑 DT 后，`RequiredFunctions` 按动作顺序汇总步骤用到的功能并去重。`ActivationFunctions` 只填整个流程始终依赖的功能。其余功能在具体步骤检查，步骤受阻时可以走失败分支。原生能力仍用 `RequiredFunctions` 判断全程限制。更新已有行保留原 `AbilityTag`，在 NPC Studio 中以标签为准。

`PlayAnimation(Sleep)` 只播放睡眠姿势。需要占床时，到达床边后用 `Interact → Wait → ReleaseObject`，床会提供对应姿势。

流程初始目标由当前日程或反应提供。`UseTarget` 恢复该目标，`GetBinding` 可切换到绑定物，`RememberTarget` 和 `RecallTarget` 保存与找回同一实例，`NextGuest` 从原始座位选取顾客。`PlayAnimation` 使用已有姿势，配合等待维持。`PlayEmote` 等待兼容的单次动画播完。临时状态与持有槽位退出时会清理。`RemoveState` 只移除本次添加的状态，`SendEvent` 通知调度器重评。`TargetInArea` 与 `WaitForTargetArea` 可检查实际区域。背包、采集产出和攻击伤害尚无对应原子动作。

`visualPreset` 在模型输出中必填，枚举来自 `DT_NPCVisuals`，编译后保存为身份表的 `VisualPreset`。旧快照缺少该字段时按预设表的旧编号映射和默认行解析，保持原始文件的校验和。旧行没有改动外观时仍可保留旧格式，选用其他外观后写入显式预设。导入器回读核对每个预设。

若已有旧版黄金包，使用 `cli_town.py build-golden --output output/town_golden_v2` 生成新样例，避免覆盖已有快照。

## 外观生产流程

1. 在 UE 中将角色导入为骨骼网格，保存到 `/Game/EcoForge/Models/Characters/<角色名>/`。建议每个角色单独建目录。`SharedAnimations` 专供动画资源使用，扫描会跳过该目录下的样板网格。
2. 打开 NPC Studio 的「身份 → 外观预设」。再次打开图库也会扫描，保留正在编辑的草稿。按名称搜索，可查看可用、新增和待适配数量。工作台载入与生成草稿前也会同步。首次匹配成功会写入共享外观表，已登记的网格保留原名称和参数。移动或删除已登记的资产前，先检查外观表及 NPC 引用，扫描不会自动删除旧记录。
3. 选择外观后，通过「校验并导入 UE」更新 NPC。只打开图库不会发布 NPC 或修改关卡。重新进入 PIE 验证角色在关卡中的站姿和交互位置。

### 动画和缩放

`Content/EcoForge/DataTown/Definitions/DT_NPCVisuals` 每个预设有固定的 `Name`、网格路径 `Mesh` 和统一缩放 `Scale`。扫描按网格包围盒高度估算 180 厘米的初始缩放，限制在 0.1 到 3，保留两位小数。帽子、角和装备会影响估算。需要调整时修改表中的 `Scale`，重新载入并进入 PIE。已被使用的预设应保持行名稳定。

`DT_NPCAnimationSets` 定义待机、行走、跑步、战斗、交互、坐下、睡眠和工作八个动作。裸名称相对于网格所在目录解析，完整资源路径用于共享动画。

- `Local` 使用角色目录下自带的动画，工作与战斗复用同一片段。
- `Medium` 直接引用公共动画包。不同骨架资产需要通过骨骼名称、父子关系和参考姿势检查。
- `Large` 共用 `SharedAnimations/Rig_Large/Rig_Large_Town` 中的八个派生片段。导入时以 Barbarian_Large 骨架为基准修正大型角色头部偏移，并将中型角色的交互、坐下、睡眠、工作动作转到大型骨架。原始动画包保留。
- 未匹配的网格标记为「待适配动画」，仅供预览。可在动画集表增加兼容的完整动作集后重开图库，或手工在外观表登记兼容的 `AnimBlueprint` 生成类路径并将 `AnimationSet` 设为 `None`。单节点预设则填写动画集，`AnimBlueprint` 设为 `None`。

### KayKit 批量导入

在 UE 中执行 `Tools/UE_Scripts/ue_import_characters.py`。源目录为 `Tools/EcoForge_Pipeline/assets_3d/kaykit/`，旧版角色放在根目录，新版角色和动画包分别放在 `v2_characters/` 和 `v2_animations/`。脚本默认跳过已导入项、补齐缺少的大型动作并同步外观表，报告见 `Saved/Logs/ue_character_import_report.json`。已有派生片段不会自动覆盖。更换源动画后需单独检查并更新对应的派生片段。工作台本身只扫描 UE 资产，不导入硬盘上的源文件。

项目将角色目录以及 Quinn 的网格与动画目录加入烘焙范围。若在其他目录手工配置资源，需确保这些资源也被打包。
