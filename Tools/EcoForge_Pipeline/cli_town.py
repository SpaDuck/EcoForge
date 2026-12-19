"""EcoForge Town v4 CLI. Only explicit live providers make model requests."""
import argparse
import json
from pathlib import Path

from town.compiler import validate_directory
from town.contracts import NPC_PATTERN, SLOT, NPCFaction
from town.pipeline import GOLDEN, build_golden_town, generate_or_update_npc
from town.providers import CodexCLIProvider, MockTownProvider, OpenAICompatibleProvider, check_codex_health


def show_report(report):
    for issue in report.issues:
        print(f"[{issue.severity}] {issue.code} {issue.path} {issue.message} actual={issue.actual}")
    print(f"errors={len(report.errors)} warnings={len(report.warnings)}")
    return 0 if report.valid else 1


def main(argv=None):
    parser = argparse.ArgumentParser(description="EcoForge Town v4")
    commands = parser.add_subparsers(dest="command", required=True)
    health = commands.add_parser("health")
    health.add_argument("--codex-exe")
    validate = commands.add_parser("validate")
    validate.add_argument("--bundle", type=Path, required=True)
    golden = commands.add_parser("build-golden")
    golden.add_argument("--output", type=Path, default=GOLDEN)
    golden.add_argument("--slot-root", default=SLOT)
    gen = commands.add_parser("generate")
    ids = gen.add_mutually_exclusive_group(required=True)
    ids.add_argument("--npc-id", help=NPC_PATTERN)
    ids.add_argument("--faction", choices=list(NPCFaction), help="自动分配 100009 起的六位 NPC ID")
    gen.add_argument("--request", required=True)
    gen.add_argument("--provider", choices=["mock", "codex", "openai"], default="mock")
    gen.add_argument("--fault", choices=["ability", "schedule"])
    gen.add_argument("--codex-exe")
    gen.add_argument("--model")
    gen.add_argument("--base", type=Path, help="要合并的完整旧包，省略则独立建包")
    gen.add_argument("--output", type=Path)
    gen.add_argument("--slot-root")
    args = parser.parse_args(argv)
    if args.command == "health":
        status = check_codex_health(args.codex_exe)
        print(json.dumps(status, ensure_ascii=False, indent=2))
        return 0 if status["ok"] else 1
    if args.command == "validate":
        return show_report(validate_directory(args.bundle))
    if args.command == "build-golden":
        result = build_golden_town(args.output, slot_root=args.slot_root)
    else:
        if args.fault and args.provider != "mock":
            parser.error("--fault 仅支持 mock")
        try:
            request = dict(request=args.request)
            if args.npc_id:
                request["npcId"] = args.npc_id
            else:
                request["faction"] = args.faction
            if args.provider == "mock":
                provider = MockTownProvider(args.fault)
            elif args.provider == "codex":
                provider = CodexCLIProvider(args.codex_exe, args.model)
            else:
                provider = OpenAICompatibleProvider(model=args.model)
        except (ValueError, OSError) as exc:
            parser.error(str(exc))
        result = generate_or_update_npc(
            request, provider=provider, base=args.base,
            output_dir=args.output, slot_root=args.slot_root)
    for run in result.runs:
        print(f"{run['npcId']}  {run['source']}  calls={run['calls']}")
        if repair := run.get("repair"):
            for error in repair["errors"]:
                print(f"  repair={repair['domain']} {error['code']} {error['path']} "
                      f"expected={error['expected']}")
    if result.published:
        print(result.output_dir)
        for name, meta in result.manifest.tables.items():
            print(f"{name:24} {meta.row_count:4d}")
    else:
        print("发布已拒绝")
    return show_report(result.report)


if __name__ == "__main__":
    raise SystemExit(main())
