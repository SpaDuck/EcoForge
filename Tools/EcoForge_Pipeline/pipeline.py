"""EcoForge Phase 1 CLI entry point."""
import argparse
from pathlib import Path
from tempfile import TemporaryDirectory

from aigc_media_pipe import EdgeTTSAudioProvider, SyntheticToneAudioProvider, generate_media
from asset_validator import run_asset_qa
from config_agent import DEFAULT_REQUEST, ConfigAgent
from schemas import PipelineRunResult
from validator_and_id import export_ue_datatable_json

TABLE = "DT_EcoEntities.json"


def run_pipeline(request: str = DEFAULT_REQUEST, *, mode="mock", inject_demo_defect=True,
                 out: str | Path = "output/rainforest_demo", audio: str | None = None) -> PipelineRunResult:
    directory = Path(out)
    directory.mkdir(parents=True, exist_ok=True)
    agent = ConfigAgent(mode, inject_demo_defect)
    result = PipelineRunResult(mode=mode)
    audio = audio or ("tone" if mode == "mock" else "edge")
    try:
        if audio not in {"tone", "edge"}:
            raise ValueError("音频模式必须是 tone 或 edge")
        provider = EdgeTTSAudioProvider() if audio == "edge" else SyntheticToneAudioProvider()
        result.entities = agent.generate(request)
        # Finish QA in isolation so a failed generation never overwrites a good DataTable.
        with TemporaryDirectory(dir=directory) as temp:
            stage = Path(temp)
            result.manifest = generate_media(result.entities, stage, provider)
            export_ue_datatable_json(result.entities, stage / TABLE)
            result.qa = run_asset_qa(stage)
            if not result.qa.passed:
                result.qa.save(directory / "AssetQAReport.json")
                raise ValueError("LookDev 质检未通过，本轮未发布资产与 DataTable")
            for name in [a.file for a in result.manifest.assets] + [
                "AssetManifest.json", "AssetQAReport.json", TABLE
            ]:
                target = directory / name
                target.parent.mkdir(parents=True, exist_ok=True)
                (stage / name).replace(target)
        result.success = True
    except Exception as exc:
        result.error = f"{type(exc).__name__}: {exc}"
    result.attempts = agent.attempts
    result.save(directory / "PipelineRunResult.json")
    return result


def main():
    parser = argparse.ArgumentParser(description="EcoForge · UE 5.5.4 生态资产管线")
    parser.add_argument("--mode", choices=["mock", "api"], default="mock")
    parser.add_argument("--inject-defect", action=argparse.BooleanOptionalAction, default=True,
                        help="Mock 第一轮注入三项缺陷")
    parser.add_argument("--request", default=DEFAULT_REQUEST, help="API 模式需求")
    parser.add_argument("--audio", choices=["tone", "edge"], help="Mock 默认 tone，API 默认 edge，联网失败自动降级")
    parser.add_argument("--out", type=Path, default=Path("output/rainforest_demo"))
    args = parser.parse_args()
    result = run_pipeline(args.request, mode=args.mode, inject_demo_defect=args.inject_defect,
                          out=args.out, audio=args.audio)
    for attempt in result.attempts:
        status = "PASS" if attempt.passed else "REJECT"
        print(f"Round {attempt.round} {status}")
        for issue in attempt.issues:
            print(f"  {issue.path} [{issue.code}] {issue.message}")
    if result.qa:
        qa = result.qa
        print(f"LookDev: {qa.textures} PNG / {qa.audio} WAV / {qa.references} refs / {len(qa.issues)} issues")
    for asset in result.manifest.assets:
        if asset.kind == "Audio":
            print(f"  {asset.file} {asset.provider} {asset.fallback_reason}")
    if not result.success:
        print(result.error)
        return 1
    print(f"PASS: {(args.out / TABLE).resolve()}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
