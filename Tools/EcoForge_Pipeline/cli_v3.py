"""EcoForge v3 command line. No model calls for build-golden or validate."""
import argparse
import json
import re
from pathlib import Path

from v3.compiler import validate_directory
from v3.contracts import ENTITY_PATTERN, ROLE_CODES, SLOT, DomainKey
from v3.pipeline import GOLDEN, build_golden_bundle, generate_or_update_entity, run_batch
from v3.providers import CodexCLIProvider, MockProvider, check_codex_health


def show_report(report):
    for issue in report.issues:
        print(f"[{issue.severity}] {issue.stage} {issue.code} {issue.path} {issue.message}")
    print(f"errors={len(report.errors)} warnings={len(report.issues) - len(report.errors)} "
          f"witnesses={len(report.witnesses)}")
    return 0 if report.valid else 1


def main(argv=None):
    parser = argparse.ArgumentParser(description="EcoForge v3 六表生成和验证")
    commands = parser.add_subparsers(dest="command", required=True)
    health = commands.add_parser("health")
    health.add_argument("--codex-exe")
    validate = commands.add_parser("validate")
    validate.add_argument("--bundle", type=Path, required=True)
    golden = commands.add_parser("build-golden")
    golden.add_argument("--output", type=Path, default=GOLDEN)
    golden.add_argument("--slot-root", default=SLOT)
    generate = commands.add_parser("generate")
    generate.add_argument("--entity-id", required=True)
    generate.add_argument("--request", required=True)
    generate.add_argument("--slots", nargs="*", choices=list(DomainKey))
    batch = commands.add_parser("batch")
    batch.add_argument("--input", type=Path, required=True)
    for cmd in (generate, batch):
        cmd.add_argument("--provider", choices=["mock", "codex", "openai"], default="mock")
        cmd.add_argument("--fault", choices=["danger", "schedule"])
        cmd.add_argument("--codex-exe")
        cmd.add_argument("--model", help="Codex model")
        cmd.add_argument("--base", type=Path, help="上一版整包。省略时建立独立新包")
        cmd.add_argument("--output", type=Path, help="新版本目录")
        cmd.add_argument("--slot-root")
    args = parser.parse_args(argv)
    if args.command == "health":
        status = check_codex_health(args.codex_exe)
        print(json.dumps(status, ensure_ascii=False, indent=2))
        return 0 if status["ok"] else 1
    if args.command == "validate":
        return show_report(validate_directory(args.bundle))
    if args.command == "build-golden":
        result = build_golden_bundle(args.output, slot_root=args.slot_root)
    else:
        provider = args.provider
        if args.fault and provider != "mock":
            parser.error("--fault 仅支持 mock")
        if provider == "mock":
            provider = MockProvider(args.fault)
        elif provider == "codex":
            provider = CodexCLIProvider(args.codex_exe, args.model)
            status = provider.check_codex_health()
            if not status["ok"]:
                parser.error(str(status))
        options = dict(provider=provider, base=args.base, output_dir=args.output,
                       slot_root=args.slot_root)
        if args.command == "generate":
            match = re.fullmatch(ENTITY_PATTERN, args.entity_id)
            if not match:
                parser.error("非法 EntityId")
            request = dict(entityId=args.entity_id, role=ROLE_CODES[match[1]], request=args.request)
            if args.slots is not None:
                request["slots"] = args.slots
            result = generate_or_update_entity(request, **options)
        else:
            result = run_batch(args.input, **options)
    for run in result.runs:
        print(f"{run['entityId']}  {run['source']}  calls={run['calls']}  "
              f"valid={run['valid']}  repair={run.get('repair', {}).get('domain', '-')}")
        if repair := run.get("repair"):
            for error in repair["errors"]:
                print(f"  {error['code']} {error['path']}  "
                      f"actual={error['actual']} expected={error['expected']}")
            for line in repair.get("diff", []):
                if line.startswith(("- ", "+ ")):
                    print(" ", line)
            if hashes := repair.get("unchanged_sha256"):
                print("  SHA-256 unchanged:", ", ".join(hashes))
    if result.published:
        print(f"batch={result.manifest.batch_id}  {result.output_dir}")
        for name, item in result.manifest.tables.items():
            print(f"{name:25} {item.row_count:4d}  {'present' if item.present else 'absent'}")
    else:
        print("发布已拒绝")
    return show_report(result.report)


if __name__ == "__main__":
    raise SystemExit(main())
