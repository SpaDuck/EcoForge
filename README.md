# EcoForge · 氛围 NPC 的生产与调度

Unreal Engine 5.5.4 技术策划个人原型。在双渡河的三座小镇里，同一份 NPC 配置能复用不同的床和工位。下雨时铁匠离岗，学徒可以接手。换成玩家占住锻造炉，学徒就留在原位。

**[观看或下载演示视频 · 1080p](https://github.com/SpaDuck/EcoForge/releases/download/v1.0.0/EcoForge-Noon-Editor-Cut.mp4)**　|　[720p 小文件](https://github.com/SpaDuck/EcoForge/releases/download/v1.0.0/EcoForge-Noon-Editor-Cut-720p.mp4)　|　[在线阅读 7 页面试作品集](output/pdf/EcoForge-NPC-Case-Study.pdf)　|　[PDF 下载](https://github.com/SpaDuck/EcoForge/releases/download/v1.0.0/EcoForge-NPC-Case-Study.pdf)　|　[工程 ZIP](https://github.com/SpaDuck/EcoForge/archive/refs/tags/v1.0.0.zip)

## 琥珀镇的新居民

在双渡河关卡中播放，按 **I** 查找 **100011 捣蛋鬼皮皮**。皮皮从 23:00 睡到次日中午，13:00 去关金穗酒馆的大门。一关上门，皮皮就开始原定 15:00 的闲逛。即使老板重新开门，皮皮当天也不会再去关门。详见[实机检查清单](Docs/Town-Next.md)。

## 工作台与大模型

**[工作台接入大模型](Docs/Studio-AI.md)** · [共用 Skill 原文](Tools/EcoForge_Pipeline/town/skills/ecoforge/SKILL.md) · [皮皮与阿禾的生成示例](Docs/Studio-AI.md#两个实测例子)

双渡河实机无需联网调用模型。两个工作台都可以通过本机 Codex CLI 生成草稿。NPC Studio 还支持兼容 API 和离线模板，Ability Studio 可用「离线示例」体验动作编排。共用 Skill 随工程加载，无需另行安装。

生成后可对照自评、独立复评和本地行为预览，继续修改同一份草稿。只有策划采用并手动发布后，配置才会进入正式数据。

## 四分钟实机演示

视频记录了[阿禾版本](https://github.com/SpaDuck/EcoForge/tree/eca654a768a17459f4c77f93616955b9e035a017)的演示。新版作品集第 6、7 页补充了皮皮的复评案例，并对照两种单次日程。阿禾报时后在广场等到半点，皮皮关门后立即去闲逛。

| 时间 | 观察点 |
| --- | --- |
| 00:17 | NPC Studio 首次生成的报时员只能走到广场，复评拦截缺少报时与挥手的草稿 |
| 00:38 | Ability Studio 组合移动、喊话、挥手和结束，模拟移动失败，发布新能力 |
| 01:42 | 在琥珀镇生成点指定报时广场，再进入 UE 播放 |
| 02:21 | 阿禾每天中午报时一次，12:30 恢复巡游，次日复验 |
| 02:44 | 同一座锻造炉，比较雨天离岗与模拟玩家抢占 |
| 03:07 | 两镇同场对照，仅对琥珀镇发起攻城 |
| 03:20 | 人物、能力、工位与场所的分工 |

## 打开工程

1. 下载并解压工程 ZIP，或执行 `git clone --branch v1.0.0 https://github.com/SpaDuck/EcoForge.git`。建议使用较短的本地路径。
2. 在 Windows 安装 UE 5.5.4 和适用的 Visual Studio 2022 C++ 游戏开发工具链。右键 `EcoForge.uproject` 生成项目文件，以 **Development Editor / Win64** 编译 EcoForgeEditor。开发辅助插件 UnrealMCP 标为可选。
3. 打开项目，直接在默认关卡 `/Game/EcoForge/Maps/L_EcoForge_Twinford` 播放。按 **G** 打开 GM 控制台，按 **I** 打开 NPC 调试器。实机行为由本地日程与反应驱动，无需在线模型。

## 制作与验证

以下命令从工程根目录运行，使用 Python 3.11。已有可用虚拟环境时跳过创建步骤。没有 `py` 启动器时可用 [UE 自带的 Python](Docs/Studio-AI.md#准备-python)。

```powershell
Set-Location .\Tools\EcoForge_Pipeline
py -3.11 -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r requirements.txt
.\.venv\Scripts\python.exe cli_town.py validate --bundle output/town_active
```

UE 菜单「工具」下的 NPC Studio 编辑人物、日程与反应，Ability Studio 组合已有动作。在线生成与复评会消耗额度，并向所选服务发送需求、相关配置和部分源码。详见 [Codex CLI 配置](Docs/Studio-AI.md#接入-codex-cli) 和 [兼容 API 配置](Docs/Studio-AI.md#接入兼容-api)。

- [人物生产与校验](Tools/EcoForge_Pipeline/town/README.md)
- [67 个原子动作的用法](Docs/Town-Ability-Atoms.md)
- [场所、事件盒与关卡流送](Docs/Town-Events.md)
- [实机检查清单](Docs/Town-Next.md)

## 项目范围

11 份人物定义、30 个生成点、94 个交互物、3 座小镇。个人负责系统设计、制作流程与场景验收，AI 辅助方案推演和工程实现。项目使用了 KayKit 角色与动画以及 UE 示例资源。演示规模仅代表本次原型的验证范围。

本仓库提供发布快照，包含 C++ 源码、编辑器插件、UE 资产、地图、Python 工具及正式 NPC 数据。缓存、虚拟环境、账号配置和个人开发记录均不包含在内。
