# EcoForge 生产工具

当前小镇请使用 UE 的「工具 → NPC Studio」和「工具 → Ability Studio」，详见[小镇管线说明](town/README.md)。旧版 Streamlit 工作台已退役。

**[工作台的 Skill 与大模型接入](../../Docs/Studio-AI.md)** · [规则原文](town/skills/ecoforge/SKILL.md)

两个工作台的在线生成都可走 Codex CLI。NPC Studio 还可选 `openai`。下方历史原型的 `pipeline.py --mode api` 仅用于早期生态资产演示。

## Phase 1 生态资产原型

在 `D:\EcoForge\Tools\EcoForge_Pipeline` 中运行以下 PowerShell 命令。项目使用 Python 3.11，依赖版本见 `requirements.txt`。

## 历史原型的命令行演示

```powershell
# 完全离线，三条台词使用不同的提示音
.\.venv\Scripts\python.exe pipeline.py --mode mock --inject-defect --out output/offline

# 固定雨林配置和中文语音，覆盖同名演示产物
.\.venv\Scripts\python.exe pipeline.py --mode mock --inject-defect --audio edge --out output/rainforest_demo

# 单轮无缺陷演示
.\.venv\Scripts\python.exe pipeline.py --mode mock --no-inject-defect --out output/clean

.\.venv\Scripts\pytest.exe
```

Mock 首轮注入苔鹿的回退环、影豹重复 ID、阿青的悬空台词键。第二轮按校验反馈修复并重新验证。雨林中同时命中多个条件时，苔鹿逃离优先于避雨，避雨优先于觅食。影豹在暴风雨时优先避雨。阿青优先警戒，其次避雨，最后问候。各优先级间隔考虑了 C++ 性格加分。

## 历史原型接入兼容 API

在工具目录复制 `.env.example` 为 `.env`，填写 `OPENAI_API_KEY`、`OPENAI_BASE_URL` 和 `OPENAI_MODEL`。同名进程环境变量优先。端点须支持 Chat Completions 与严格的 JSON Schema。最多生成三轮，包含首次请求。API 模式下需求和修复反馈会发给配置端点。CLI 的 API 模式默认用 Edge TTS，指定 `--audio tone` 可关闭联网语音。

```powershell
.\.venv\Scripts\python.exe pipeline.py --mode api --request "生成两只湿地草食动物和一名巡护员" --audio tone --out output/wetland
```

Edge TTS 会将台词发送给语音服务。失败时逐条切换本地多音调 WAV。检查清单的 `provider` 和 `fallback_reason` 即可区分实际音源。图鉴在本机用 Pillow 绘制。远程图像、动作、模型生成仅预留接口。

## UE 5.5.4 入库

1. 检查本次 CLI 返回码为 0，`PipelineRunResult.json` 的 `success` 和 `AssetQAReport.json` 的 `passed` 均为 true。校验未通过时，旧的表文件可能仍在目录中。运行报告包含模型原始候选，分享之前请检查内容。
2. 以 `AssetManifest.json` 为准。每条 `file` 相对清单所在目录，`ue_path` 为目标对象。将 PNG 和 WAV 分别导入 `/Game/EcoForge/Generated/Textures` 和 `/Game/EcoForge/Generated/Audio`，保持文件基本名及大小写。
3. 早期生态原型使用 `DT_EcoEntities` 和 `FEcoEntityRow`。当前小镇使用独立的四表导入流程，历史原型的表格只用于离线样本核对。
4. UE 写出的样本把部分结构体序列化为文本。此管线按导入契约写嵌套 JSON 对象与数组，顶层每行的 `Name` 等于 `EntityId`。

如需对调整后的文件重新质检，可执行下列命令。它仅刷新质检报告。

```powershell
.\.venv\Scripts\python.exe -c "from asset_validator import run_asset_qa; r=run_asset_qa('output/rainforest_demo'); print(r.model_dump_json(indent=2)); raise SystemExit(int(not r.passed))"
```
