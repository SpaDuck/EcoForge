# EcoForge v3 · Phase 1

在 `Tools/EcoForge_Pipeline` 下执行。旧版单表和媒体流程与本入口独立。

```powershell
$py = ".\.venv\Scripts\python.exe"
& $py cli_v3.py build-golden
& $py cli_v3.py validate --bundle output/v3_golden
& $py cli_v3.py generate --entity-id ECO_CAMP_NPC_002 --request "观测苔鹿" --provider mock --fault danger --base output/v3_golden
& $py cli_v3.py batch --input golden/batch_example.json --provider mock --base output/v3_golden
& $py -m pytest tests/test_v3_pipeline.py -v
```

## 更新与发布

- 显式指定 `--base` 来更新已有完整快照。省略时从空库建包。默认输出在 `output/v3/<batch_id>/`。使用 `--output` 可以指定新目录。黄金样本默认在 `output/v3_golden/`，内容一致可重复构建。版本目录不可覆盖。
- 批量输入是受控任务的 JSON 数组。角色必须与 ID 匹配。可选 `allowedBaseActions` 必须是角色白名单的非空子集。生成器只接收语义约束，行名、表路径、插槽开关、排序和优先级由 Python 装配。
- 省略 `slots` 时继承该实体已启用的插槽顺序，新实体按角色使用黄金样本顺序。传 `--slots Weather Danger` 只挂两个领域。传空的 `--slots` 或 `"slots": []` 取消所有进阶。停用时从受控列表移除该领域并清空该实体的对应分区。每个挂载领域必须有行。
- `--slot-root` 默认使用 `/Game/EcoForge/DataV3/SlotA`，合并时继承基包的根路径。发布器先写同卷暂存目录，再校验并重命名。任何实体出错都拒绝整批发布。失败明细见 CLI 与 Python 返回的 `RunResult.report`、`RunResult.runs`。
- 只向 UE 导入清单中 `present=true` 的表，先业务表后主表。缺席表的 `sha256` 为 null，无对应导入 JSON。`bundle_state.json` 中的空分区仅用于内部复核。行名序号从 01 开始，表内优先级按 N 到 1。预期 C++ RowStruct 名见 `registry.py`，还需 UE 侧定义、导入和回读确认。

## 生成来源

`mock` 根据实体或角色选用固定样本，不解释自然语言。`--fault danger` 或 `--fault schedule` 会标记为 `fault_injected`。检查 `validation_report.json` 中的 `runs[].repair` 可看到局修前后片段、差异和未改部分的 SHA-256。每实体至多两次模型调用，传输重试也计入预算。结构越权、地点不存在、多个领域同时报错或确定遮蔽时直接拒绝。

真实 Codex 验收使用本机订阅登录。可通过 `CODEX_EXE`、`CODEX_MODEL` 或命令行 `--codex-exe`、`--model` 覆盖默认路径和模型。健康检查只执行版本和登录查询。

```powershell
& $py cli_v3.py health
& $py cli_v3.py generate --provider codex --entity-id ECO_CAMP_NPC_002 --request "阿青白天巡视，20点后休息，遇豹警戒，下雨避雨，熟人靠近聊苔鹿。" --base output/v3_golden
```

[共享传输层](providers.py) 通过 `codex exec` 在临时目录运行，传入 `--sandbox=read-only`、`--ephemeral`、`--ignore-user-config` 和输出结构约束。单次请求超时为 90 秒。`--provider openai` 读取 `Tools/EcoForge_Pipeline/.env` 的 `OPENAI_API_KEY`、`OPENAI_MODEL` 和 `OPENAI_BASE_URL`，同名环境变量优先。当前小镇的两个工作台另有[模型接入和共用 Skill 说明](../../../Docs/Studio-AI.md)。

## 校验边界

`shadow.py` 对时间门、天气、湿度、好感与三类独立目标的可见性和距离做离散划分。每条规则的进入条件用各维度取值集合的笛卡尔积表示，按插槽与优先级顺序扣除前序集合。胜出样例在报告的 `witnesses` 中。自身不可达报 `UNSAT`，完全覆盖报 `SHADOWED`。若进入条件被覆盖但退出半径更大，保持状态可能改变结果，报 `UNKNOWN` 警告。只有 error 阻断发布。

离线回放按每类刺激一个固定目标处理，时间由调用方传入。它可验证迟滞、目标分离、跨时段回退与规则切换。实际感知、冷却、寻路、语音播放和 LOD 时钟仍需在 PIE 中验收。
