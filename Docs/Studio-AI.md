# EcoForge 的 Skill 与大模型接入

**只看双渡河实机，无需配置大模型。** 角色按已发布的数据和 UE 本地规则行动。模型用于制作阶段，玩家走进小镇不会触发请求。

| 我想做什么 | 入口 | 要准备什么 |
| --- | --- | --- |
| 离线体验人物工作台 | NPC Studio 选 `mock` | [准备 Python](#准备-python)。模板忽略自然语言，不做在线复评 |
| 离线体验能力编排 | Ability Studio 点「离线示例」 | 已编译的编辑器，可校验或模拟步骤 |
| 两个工作台都用 AI | NPC Studio 选 `codex`，Ability Studio 点「Codex 生成草稿」 | [接入 Codex CLI](#接入-codex-cli) |
| 用自己的 API 服务生成人物 | NPC Studio 选 `openai` | [接入兼容 API](#接入兼容-api) |
| 看生成和复评遵循哪些规则 | [共用 SKILL.md](../Tools/EcoForge_Pipeline/town/skills/ecoforge/SKILL.md) | [查看规则如何进入模型](#共用-skill-如何生效)，无需安装全局 Skill |

**首次配置**　两个在线入口都要先[准备 Python](#准备-python)，再选一种接入方式。想复现视频里的人物和能力生产流程，选 Codex CLI 即可。

Ability Studio 的 Python 层有兼容 API 适配器，但当前 UE 在线按钮固定传入 `codex`。在 NPC Studio 切换服务，不会改变能力工作台的后端。

## 准备 Python

先解压或克隆完整工程，保留 `Source`、`Plugins` 和 `Tools` 的相对位置。用 Windows PowerShell 在包含 `EcoForge.uproject` 的工程根目录执行第一条命令，后续命令都在工具目录运行。

```powershell
Set-Location .\Tools\EcoForge_Pipeline
```

第一次使用时，用 Python 3.11 创建虚拟环境。已有可用的 `.venv` 就跳过创建。

```powershell
py -3.11 -m venv .venv
```

如果没有 `py` 启动器，也可直接用 UE 5.5 自带的 Python 创建，下面的安装目录按本机修改。两种方式选一种。

```powershell
$ue = 'C:\Program Files\Epic Games\UE_5.5'
& "$ue\Engine\Binaries\ThirdParty\Python3\Win64\python.exe" -m venv .venv
```

安装依赖并核对随工程提供的正式数据与 Skill。安装依赖会访问软件包源，后两项检查不调用模型。

```powershell
.\.venv\Scripts\python.exe -m pip install -r requirements.txt
.\.venv\Scripts\python.exe -B -X utf8 cli_town.py validate --bundle output/town_active
.\.venv\Scripts\python.exe -B -X utf8 -c "from town.studio_skill import revision; print('Skill', revision())"
```

双渡河发布版应显示 `errors=0 warnings=0` 和八位规则编号。随皮皮发布的规则编号为 `042a48a8`。改动规则后以本机读到的编号为准。UE 默认启动上面的 `.venv\Scripts\python.exe`。如需使用另一套环境，将 `ECOFORGE_PYTHON` 指向其中安装了相同依赖的 `python.exe` 完整路径。

**先离线试一次**　UE 中打开「工具 → NPC Studio」，选中一个角色，选择 `mock`，输入一段非空描述并点「生成草稿」。看到离线模板提示，就说明 UE 能启动 Python 并读回草稿。不要点击「校验并导入 UE」。

## 接入 Codex CLI

1. 按 [Codex CLI 安装指南](https://developers.openai.com/codex/cli/) 选择 Windows 安装方式。工作台启动本机可执行文件，先确认能找到 **`codex.exe`**。
2. 若已登录，可直接做健康检查。首次使用需在终端按 [Codex 登录说明](https://developers.openai.com/codex/auth/) 完成授权。使用 ChatGPT 登录时，项目无需另填 `OPENAI_API_KEY`。
3. 在同一个 PowerShell 窗口里指定程序，确保登录和工作台使用同一份 CLI。

```powershell
$env:CODEX_EXE = (Get-Command codex.exe -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source
& $env:CODEX_EXE --version
& $env:CODEX_EXE login status
```

如果 `Get-Command codex` 只找到 `.cmd` 或 `.ps1` 启动脚本，请定位 Windows 的原生可执行文件。若第一行找不到程序，直接设置 `$env:CODEX_EXE = 'C:\你的安装目录\codex.exe'`，再执行后两行。若提示尚未登录，执行 `& $env:CODEX_EXE login`。随后检查项目能否识别登录状态。

```powershell
.\.venv\Scripts\python.exe -B -X utf8 cli_town.py health
```

看到 `"ok": true` 说明程序能启动，且 [登录状态](https://developers.openai.com/codex/cli/reference/) 可识别。这个命令只检查版本和登录，不验证具体模型权限、额度或生成结果。

| 进程环境变量 | 作用 |
| --- | --- |
| `CODEX_EXE` | Codex 可执行文件。留空时，项目会尝试开发机默认路径 `D:\codex\codex.exe`，不会自动搜索任意安装目录 |
| `CODEX_MODEL` | 两个工作台调用 Codex 时传给 `-m` 的模型 ID。当前代码默认 `gpt-6.3-astra`。若账号无权使用该模型，改用本机 CLI 已获授权且支持结构化输出的模型 |
| `ECOFORGE_PYTHON` | UE 启动外部 Python 的可选覆盖路径。默认使用项目虚拟环境 |

**让 UE 收到配置**　上述三项从进程环境读取，写入工具的 `.env` 不会设置它们。用 Windows「编辑账户的环境变量」设置需要覆盖的项后，重新启动编辑器及启动它的程序。若只想临时测试，可以在设置了 `$env:...` 的同一个 PowerShell 中启动已编译的工程。先保存工作并退出已有的同一工程窗口。

```powershell
# 仅在需要覆盖默认模型时，取消下一行注释并换成可用模型 ID
# $env:CODEX_MODEL = '你的模型ID'
$ue = 'C:\Program Files\Epic Games\UE_5.5'
& "$ue\Engine\Binaries\Win64\UnrealEditor.exe" (Resolve-Path ..\..\EcoForge.uproject).Path
```

在 UE 的「工具」菜单打开工作台。NPC Studio 保持 `codex`，Ability Studio 直接使用「Codex 生成草稿」。首次试用见[两个实测例子](#两个实测例子)。

## 接入兼容 API

适用于 **NPC Studio → openai**。使用 [OpenAI Python SDK 的 Chat Completions 严格结构化输出](https://developers.openai.com/api/docs/guides/structured-outputs?api-mode=chat)。服务和模型都要支持 `response_format.type=json_schema` 与 `strict=true`。只支持普通文本或 JSON 模式的接口可能会拒绝请求。

在 `Tools/EcoForge_Pipeline` 下从 [配置样例](../Tools/EcoForge_Pipeline/.env.example) 创建本地文件。已有文件时保留原内容。

```powershell
if (-not (Test-Path -LiteralPath .\.env)) { Copy-Item -LiteralPath .\.env.example -Destination .\.env }
```

在本地编辑 **`Tools/EcoForge_Pipeline/.env`**，按服务商提供的信息填写。请勿把实际密钥发到聊天、写进 Skill、提交到仓库或打包分发。

```dotenv
OPENAI_API_KEY=替换为本机使用的密钥
OPENAI_BASE_URL=https://api.openai.com/v1
OPENAI_MODEL=替换为服务已开放的模型ID
```

换用其他兼容服务时，填写其 API 根地址，不附加 `/chat/completions`。同名环境变量覆盖文件配置。项目根目录的 `.env` 不在这条读取路径里。每次任务会新建 Python 进程，仅修改这份文件后可以重新生成。

下面只检查本地适配器能否初始化，不会打印密钥，也不会发出模型请求。需要验证端点时，在 NPC Studio 选择 `openai` 试一份草稿。

```powershell
.\.venv\Scripts\python.exe -B -X utf8 -c "from town.providers import OpenAICompatibleProvider; OpenAICompatibleProvider(); print('API settings loaded')"
```

## 两个实测例子

**在线试用会占用订阅额度或产生 API 费用。** 生成和复评会向所选服务发送相关配置和部分源码，请先确认这些内容可以外发。验证接入只需看到候选和复评结果。请先保留自己的未发布草稿，试用时无需发布。

### NPC Studio · 皮皮关门

在左侧点「新建 NPC」，选在线服务，输入下列需求并点「生成草稿」。

> 生成一个捣蛋鬼，他每天一觉睡到中午，下午的时候去酒馆把酒馆大门关上，只执行一次，关门后闲逛。

对照已发布的 `100011 捣蛋鬼皮皮`，重点看**行为预览**。模型不必生成相同的姓名、编号和时刻。

| 验收点 | 已发布角色怎样实现 |
| --- | --- |
| 睡到中午 | `Ability.Interact` 使用 `Interact.Bed`。生成点的 `HomeBed` 指向铁匠铺的捣蛋鬼铺位 |
| 每天关一次门 | 13:00 开始，原生 `Ability.DoorControl` 执行关门，勾选「每时段只执行一次」。关门成功才记次。店主随后重新开门也不会重做 |
| 关好就走 | 勾选「提前执行下一段」，下一段是持续的 `Ability.Patrol`。关门成功后立即开始原定 15:00 的闲逛。若一直没关成，到了 15:00 仍按原时间表切换 |

如果只生成了定点移动，在下方「继续修改」里补充“闲逛参考居民阿花的多点巡逻，其余日程保持不变”。核对本轮差异和重新生成的复评。线上候选需人工采用，再点「校验并导入 UE」才发布。**绑定名只约定用途。** 皮皮的生成点将「偷偷关上酒馆大门」绑定到金穗酒馆的大门。见[关卡复验步骤](Town-Next.md)。

### Ability Studio · 到达后报时

> 走到调用方指定的目标后说“正午到了！”，挥手一次并结束。如果移动失败，直接退出，不报时、不挥手。

打开「工具 → Ability Studio」，输入以上需求并点「Codex 生成草稿」。核对动作顺序 `MoveTo → Say → PlayEmote → End`。采用到编辑区后，可用「模拟流程」检查正常分支，再把「模拟失败行」设为移动所在行，观察后续喊话和挥手是否被跳过。模拟只检查控制流，真实站位和动画要在关卡里验证。

已发布的阿禾 `100010` 用 `AnnounceNoon` 组合这些动作。正午触发、成功一次、等到 12:30 再巡游由人物日程配置。若 NPC Studio 提示缺少能力，选择对应缺口「带到能力工作台」，只交接该动作需求。新能力发布后，回原对话要求改用它。不要用测试草稿覆盖已发布的共享能力。

## 共用 Skill 如何生效

[SKILL.md](../Tools/EcoForge_Pipeline/town/skills/ecoforge/SKILL.md) 随仓库分发。[加载器](../Tools/EcoForge_Pipeline/town/studio_skill.py) 按固定路径读取它，把需要的段落、配置事实和执行依据放进本次请求。即使使用兼容 API，NPC Studio 也会提供同一份规则。无需把文件复制到用户目录，也不用手动粘贴到对话框。

| 内容 | 什么时候使用 |
| --- | --- |
| 通用、日程、目标与场所、组合动作 | 生成、单领域修复和复评共享判断标准 |
| 示例 | 生成端参考。复评不接收示例，也看不到生成方的自评 |
| `NPCAbility_*` 段落 | 描述原生能力的执行方式。例如门控本身包含寻路、开关和成功条件，组合步骤为空也能工作 |
| 能力定义和 C++ 证据 | 组合能力按实际步骤解释。Python 从[固定的文件和符号清单](../Tools/EcoForge_Pipeline/town/ability_sources.py)提取相关实现，模型不能指定任意文件路径 |

**维护规则**　用 UTF-8 保存，文件大小不超过 48,000 字节。保留现有 `##` 标题，标题不能重名，必需段落不能为空。已有规则修改后在下一次生成时生效。新增一个标题不会自动把内容发给模型，需在加载器中明确选用。一次任务中的各阶段使用同一份缓存，回复中的「共用 Skill」短编号可与本地检查对照。该编号反映规则段落，不涵盖 C++ 或数据表版本。

新增一种动作需要在 UE 实现并注册它，补齐简述和源码提取映射。只在 Markdown 里写“可以偷东西”，不会让角色获得背包结算能力。详见[原子动作手册](Town-Ability-Atoms.md)。

## 从 UE 按钮到模型

下图展示在线流程。点「继续修改」会以最近一次有配置的候选为基础，保留未被后续要求替换的条件。后续手工编辑不会自动并入这轮对话。

```mermaid
flowchart TD
    A["NPC Studio 或 Ability Studio"] --> B["写入 request.json，启动 Python"]
    S["共用 Skill、配置和允许读取的 C++ 片段"] --> C
    B --> C["组织本轮输入"]
    C --> D["Codex CLI 或兼容 API"]
    D --> E["解析结构化候选，检查字段与执行条件"]
    E -->|有可用候选| F["同一服务，全新会话独立复评"]
    E -->|无可用候选| G["说明缺口，保留原编辑"]
    F --> H["UE 对照自评、复评与本地行为预览"]
    H -->|仍有缺口| G
    G -->|继续修改| B
    H -->|允许采用| I["策划采用草稿，另行确认发布"]
```

1. **编辑器启动任务。** [NPC 面板](../Plugins/EcoForgeNPCStudio/Source/EcoForgeNPCStudio/Private/EcoForgeNPCStudio.cpp) 与 [能力面板](../Plugins/EcoForgeNPCStudio/Source/EcoForgeNPCStudio/Private/AbilityStudio.cpp) 分别在 `Saved/NPCStudio/<任务ID>`、`Saved/AbilityStudio/<任务ID>` 交换 `request.json` 和 `response.json`。UE 启动外部 Python 进程，轮询任务结果。有效的在线回复包含 `skillRevision`，进入复评时会有 `independentReview`。
2. **按任务组织输入。** [人物入口](../Tools/EcoForge_Pipeline/editor_studio.py) 带上人物配置、公共反应库和明确引用的角色。通常生成和复评各一次，单个可修复领域出错时最多再修一次。[能力入口](../Tools/EcoForge_Pipeline/ability_studio.py) 先按简述筛选原子动作，再提供所选动作和依赖的实现来编排，最后复评。每轮最多三次模型调用，没有可用候选时提前结束。
3. **发送结构化请求。** [小镇适配层](../Tools/EcoForge_Pipeline/town/providers.py) 复用 [Python 传输实现](../Tools/EcoForge_Pipeline/v3/providers.py)。Codex 通过 [`codex exec`](https://developers.openai.com/codex/noninteractive/) 在独立临时目录接收标准输入，使用只读沙箱、临时会话、`--ignore-user-config` 和 `--output-schema`，从 `-o` 文件读取 JSON。两个 Studio 额外禁用命令执行、应用、插件、子代理和网页搜索。兼容 API 则调用 `chat.completions.create`。单次请求的超时设置为 90 秒。
4. **复评和采用。** [独立复评](../Tools/EcoForge_Pipeline/town/independent_review.py) 根据策划原话、最终配置和执行依据逐项核对。[多轮对话](../Tools/EcoForge_Pipeline/town/studio_dialogue.py) 由工具维护，续改时复评可对照上一版纯配置，不继承旧结论。[UE 采用检查](../Plugins/EcoForgeNPCStudio/Source/EcoForgeNPCStudio/Private/StudioReview.cpp) 会阻止自评有缺口、复评不满足、无法确认或复评异常的候选。仅剩场景条件时显示「待实测」。模型不能自行发布。

**数据边界**　在线模式会向所选服务发送需求、相关配置、规则及必要的源码片段。续改还可能发送历史原话、上一版候选和给生成方的纠错摘要。只在允许发送这些资料时启用。错误任务可能在 `Saved` 留下请求或响应，分享日志前请检查并脱敏。运行时不需要这些文件。

## 排错与回归

| 现象 | 先查什么 |
| --- | --- |
| 提示 `No module named town` | PowerShell 应位于 `Tools/EcoForge_Pipeline`，该目录下能看到 `cli_town.py` 和 `town` 文件夹 |
| 工作台提示找不到 Python | 检查虚拟环境在 `Tools/EcoForge_Pipeline` 下，确认 `ECOFORGE_PYTHON` 指向文件。更改进程变量后重新启动 UE |
| 终端能用 Codex，面板却启动失败 | 比对 `health` 输出中的 `exe`。检查 UE 是否继承相同环境，尤其是仅设置了 PowerShell 临时变量的情况 |
| 登录检查通过，实际生成失败 | 看当前账号的模型权限、网络、额度与 CLI 参数支持。工作台显式指定模型并忽略用户 CLI 配置。执行 `& $env:CODEX_EXE exec --help` 核对参数 |
| 兼容 API 报错 | 排查环境变量覆盖、API 根地址、模型 ID、严格 JSON Schema 支持。确认当前使用的是 NPC Studio 的 `openai` |
| 缺少生产规则或找不到 C++ 函数 | 检查完整工程、Skill 标题及源码映射是否来自同一版本。函数重命名后也要更新提取清单 |
| 生成了草稿却不能采用 | 先看自评和独立复评，再看行为预览。用「继续修改」指定要改的部分，切换服务时开新对话 |

在工具目录运行下面的离线回归。测试使用模拟响应，检查规则注入、源码范围、复评拦截和多轮修改，不验证线上额度或模型质量。

```powershell
.\.venv\Scripts\python.exe -B -X utf8 -m pytest -q tests/test_studio_skill.py tests/test_ability_sources.py tests/test_independent_review.py tests/test_studio_dialogue.py
```

[小镇管线说明](../Tools/EcoForge_Pipeline/town/README.md)另有命令行示例。`cli_town.py generate` 可生成独立快照，不能代替两个工作台的交互、复评和发布验收。
