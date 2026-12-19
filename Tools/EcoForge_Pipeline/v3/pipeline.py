"""Budgeted generation, isolated repair and one publication per batch."""
import json
import subprocess
from copy import deepcopy
from dataclasses import dataclass, field
from difflib import unified_diff
from pathlib import Path
from uuid import uuid4

from openai import OpenAIError

from .compiler import (
    Rejected, compile_entity, digest, encode, merge_partition, publish_bundle, read_bundle,
    require_valid,
)
from .contracts import (
    MASTER, ROOT, SEED, SLOT, EntityRequest, EntitySemanticDraft, Report, V3BundleManifest,
    repair_model,
)
from .providers import (
    CodexCLIProvider, MockProvider, OpenAICompatibleProvider,
)
from .registry import DOMAIN_REGISTRY, ue_path
from .validator import validate_draft, validate_request

GOLDEN = ROOT / "output" / "v3_golden"
PROVIDERS = {"mock": MockProvider, "codex": CodexCLIProvider, "openai": OpenAICompatibleProvider}
HARD_FAILURES = {"UNKNOWN_LOCATION", "ORPHAN_DOMAIN", "EMPTY_SLOT"}


@dataclass
class RunResult:
    report: Report = field(default_factory=Report)
    runs: list[dict] = field(default_factory=list)
    manifest: V3BundleManifest | None = None
    output_dir: Path | None = None

    @property
    def published(self):
        return self.manifest is not None


def _generate(req, provider, run):
    while True:
        run["calls"] += 1
        try:
            raw = provider.generate(req)
            break
        except (subprocess.TimeoutExpired, TimeoutError, ConnectionError):
            if run["calls"] >= 2:
                raise
            run["transport_retry"] = True
    draft = EntitySemanticDraft.model_validate(raw)
    report = validate_draft(req, draft)
    errors = report.errors
    domains = {error.domain for error in errors}
    if (not errors or run["calls"] >= 2 or len(domains) != 1
            or any(e.code in HARD_FAILURES for e in errors)):
        require_valid(report)
        return draft
    domain = domains.pop()
    if domain not in {"schedule", *(key.lower() for key in req.slots)}:
        raise Rejected(report)
    before = draft.model_dump(mode="json")
    feedback = [e.model_dump(mode="json", include={"code", "path", "actual", "expected"})
                for e in errors]
    run["calls"] += 1
    audit = run["repair"] = dict(domain=domain, errors=deepcopy(feedback),
                                 before=before[domain])
    response = provider.repair(domain, deepcopy(before[domain]), feedback)
    patch = repair_model(domain).model_validate(response).model_dump(mode="json")
    repaired = EntitySemanticDraft.model_validate({**before, **patch})
    after = repaired.model_dump(mode="json")
    audit["after"] = after[domain]
    audit["diff"] = list(unified_diff(
        encode(before[domain]).decode("utf-8").splitlines(),
        encode(after[domain]).decode("utf-8").splitlines(),
        fromfile=f"{domain}/before", tofile=f"{domain}/after", lineterm="",
    ))
    audit["unchanged_sha256"] = {
        key: {"before": digest(before[key]), "after": digest(after[key])}
        for key in before if key != domain
    }
    if any(h["before"] != h["after"] for h in audit["unchanged_sha256"].values()):
        raise ValueError("Repair changed unrelated fields")
    require_valid(validate_draft(req, repaired))
    return repaired


def _record_error(report, exc, stage, path):
    if isinstance(exc, Rejected):
        report.extend(exc.report)
    else:
        report.add("pipeline", type(exc).__name__, path, str(exc), "valid v3 input",
                   stage=stage, message=str(exc))


def _default_slots(entity, role, previous, root):
    if previous:
        paths = {ue_path(root, p.table_name): key for key, p in DOMAIN_REGISTRY.items()}
        for row in previous[MASTER]:
            if row["Name"] == entity:
                return [paths[s["BehaviorTable"]] for s in row["AdvancedBehaviorTables"]
                        if s["bEnabled"]]
    keys = [key for key, p in DOMAIN_REGISTRY.items() if role in p.roles]
    return keys[::-1] if role == "Predator" else keys


def _execute(tasks, provider, output_dir, base, slot_root, *, golden=False):
    result = RunResult()
    tables = None
    stage = "input"
    try:
        if base is not None:
            manifest, tables, _ = read_bundle(base)
            if slot_root and slot_root != manifest.slot_root:
                raise ValueError("Base and update must use the same slot_root")
            slot_root = manifest.slot_root
        root = slot_root or SLOT
        if isinstance(tasks, (str, Path)):
            tasks = json.loads(Path(tasks).read_text(encoding="utf-8-sig"))
        if not isinstance(tasks, list) or not tasks:
            raise ValueError("Expected a non-empty task array")
        # Preflight the whole job before spending any subscription calls.
        planned = []
        seen = set()
        for task in tasks:
            data = task.model_dump() if isinstance(task, EntityRequest) else dict(task)
            seed = data.pop("draft") if golden else None
            if "slots" not in data:
                data["slots"] = _default_slots(data["entityId"], data["role"], tables, root)
            req = EntityRequest.model_validate(data)
            require_valid(validate_request(req))
            if req.entityId in seen:
                raise ValueError(f"Duplicate task {req.entityId}")
            seen.add(req.entityId)
            planned.append((req, seed))
        if isinstance(provider, str):
            provider = PROVIDERS[provider]()
        for i, (req, seed) in enumerate(planned):
            run = dict(entityId=req.entityId, calls=0, source="golden" if golden else provider.source)
            result.runs.append(run)
            try:
                draft = (EntitySemanticDraft.model_validate(seed) if golden
                         else _generate(req, provider, run))
                partition = compile_entity(req, draft, root)
                tables = merge_partition(tables, partition)
                run["valid"] = True
            except (ValueError, RuntimeError, OSError, subprocess.SubprocessError, OpenAIError) as exc:
                run["valid"] = False
                run["error"] = str(exc)
                _record_error(result.report, exc, "generate", f"tasks[{i}].{req.entityId}")
        if not result.report.valid:
            return result
        stage = "publish"
        batch_id = digest(tables)[:16] if golden else uuid4().hex
        target = Path(output_dir) if output_dir else ROOT / "output" / "v3" / batch_id
        result.manifest, result.report = publish_bundle(
            tables, target, slot_root=root, batch_id=batch_id, runs=result.runs)
        result.output_dir = target
    except (ValueError, OSError, KeyError, TypeError) as exc:
        _record_error(result.report, exc, stage, stage)
    return result


def generate_or_update_entity(request, provider="mock", *, output_dir=None, base=None,
                              slot_root=None):
    return run_batch([request], provider, output_dir=output_dir, base=base, slot_root=slot_root)


def run_batch(tasks, provider="mock", *, output_dir=None, base=None, slot_root=None):
    return _execute(tasks, provider, output_dir, base, slot_root)


def build_golden_bundle(output_dir=GOLDEN, *, slot_root=SLOT):
    return _execute(SEED, None, output_dir, None, slot_root, golden=True)
