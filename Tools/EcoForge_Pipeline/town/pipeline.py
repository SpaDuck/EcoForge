"""Town v4 snapshot builds and at most one domain-local repair per generation."""
import re
import subprocess
from copy import deepcopy
from dataclasses import dataclass, field
from pathlib import Path
from uuid import uuid4

from openai import OpenAIError
from pydantic import ValidationError

from .definitions import legacy_visual
from .compiler import compile_npc, empty_town, for_publication, merge_partition, next_ids, publish_bundle, read_bundle
from .contracts import (
    IDENTITIES, MASTER, REACTIONS, REPAIRS, ROOT, SCHEDULE, SLOT, SLOT_PATTERN,
    NPCFaction, Report, TownManifest, TownNPCSemanticDraft, TownRequest,
)
from .providers import CodexCLIProvider, MockTownProvider, OpenAICompatibleProvider, read_seed
from .validator import Rejected, require_valid, schema_errors, validate_bundle

GOLDEN = ROOT / "output" / "town_golden"
PROVIDERS = {"mock": MockTownProvider, "codex": CodexCLIProvider, "openai": OpenAICompatibleProvider}


@dataclass
class RunResult:
    report: Report = field(default_factory=Report)
    runs: list[dict] = field(default_factory=list)
    manifest: TownManifest | None = None
    output_dir: Path | None = None

    @property
    def published(self):
        return self.manifest is not None

    def publish(self, tables, directory, slot_root):
        self.manifest, self.report = publish_bundle(tables, directory, slot_root=slot_root)
        self.output_dir = Path(directory)

    def reject(self, exc):
        if isinstance(exc, Rejected):
            self.report = exc.report
        elif isinstance(exc, ValidationError):
            self.report = schema_errors(exc, "input")
        else:
            self.report.add("bundle", type(exc).__name__, "pipeline", str(exc),
                            "valid Town v4 input", message=str(exc))


def allocate_next_npc_id(faction, existing_ids):
    NPCFaction(faction)
    # The eight showcase IDs have fixed character bindings, even in standalone builds.
    return next_ids(MASTER, set(existing_ids) | {str(i) for i in range(100001, 100009)})[0]


def build_golden_town(output_dir=GOLDEN, *, slot_root=SLOT):
    result = RunResult()
    try:
        seed = read_seed()
        tables = empty_town(seed.reactions)
        seen = set()
        for item in seed.npcs:
            if item.npcId in seen:
                raise ValueError(f"Duplicate NPCId {item.npcId}")
            seen.add(item.npcId)
            partition = compile_npc(item.npcId, item.draft, slot_root, previous=tables)
            tables = merge_partition(tables, partition)
            result.runs.append(dict(npcId=item.npcId, source="golden", calls=0))
        result.publish(tables, output_dir, slot_root)
    except (ValueError, OSError) as exc:
        result.reject(exc)
    return result


def normalize_generated_ids(raw, library):
    """The caller owns the NPC partition. Model IDs are local aliases, never shared writes."""
    if not isinstance(raw, dict):
        return raw
    draft = deepcopy(raw)
    for field in ("npcId", "NPCId", "Name", "rowId", "identityId", "identityRowId", "scheduleRowIds",
                  "IdentityRowId", "ScheduleRowIds"):
        draft.pop(field, None)
    schedule = draft.get("schedule")
    for row in schedule if isinstance(schedule, list) else []:
        if isinstance(row, dict):
            for field in ("Name", "scheduleId", "scheduleRowId", "rowId", "npcId", "NPCId"):
                row.pop(field, None)
    for field in ("ReactionRowIds", "reactionRowIds"):
        if field in draft:
            draft.setdefault("reactionIds", draft.pop(field))
    custom = draft.get("customReactions")
    refs = draft.get("reactionIds")
    if not isinstance(custom, list) or not isinstance(refs, list):
        return draft
    aliases = {}
    available = next_ids(REACTIONS, (r["Name"] for r in library), len(custom))
    for item, key in zip(custom, available, strict=True):
        if not isinstance(item, dict):
            continue
        supplied = item.pop("Name", item.pop("rowId", item.get("displayName", "")))
        old = str(item.get("reactionId", supplied)).strip()
        aliases.setdefault(old, []).append(key)
        item["reactionId"] = key
    names = {r["DisplayName"]: r["Name"] for r in library}
    for item in custom:
        if isinstance(item, dict) and isinstance(item.get("displayName"), str):
            names[item["displayName"]] = item["reactionId"]
    resolved = []
    for value in refs:
        ref = str(value).strip()
        choices = aliases.get(ref)
        if choices:
            key = choices.pop(0)
        elif ref in aliases:
            continue
        else:
            key = ref if re.fullmatch(r"4[0-9]{5}", ref) else names.get(ref, ref)
        if key not in resolved:
            resolved.append(key)
    draft["reactionIds"] = resolved
    return draft


def _candidate(npc_id, raw, previous, root):
    try:
        draft = TownNPCSemanticDraft.model_validate(raw)
    except ValidationError as exc:
        raise Rejected(schema_errors(exc)) from exc
    tables = merge_partition(previous, compile_npc(npc_id, draft, root, previous=previous))
    require_valid(validate_bundle(tables, root))
    return tables


def _generate(req, previous, root, provider, run):
    previous = for_publication(previous)
    context = req.model_dump()
    context["reactionLibrary"] = deepcopy(previous[REACTIONS])
    master = next((m for m in previous[MASTER] if m["Name"] == req.npcId), None)
    ident = master["IdentityRowId"] if master else None
    context["currentNPC"] = deepcopy({
        MASTER: [master] if master else [],
        IDENTITIES: [r for r in previous[IDENTITIES] if r["Name"] == ident],
        SCHEDULE: [r for r in previous[SCHEDULE] if r["NPCId"] == req.npcId],
    })
    for identity in context["currentNPC"][IDENTITIES]:
        identity.setdefault("VisualPreset", legacy_visual(req.npcId))
    run["calls"] = 1
    raw = provider.generate(context)
    if isinstance(raw, TownNPCSemanticDraft):
        raw = raw.model_dump(mode="json")
    raw = normalize_generated_ids(raw, previous[REACTIONS])
    try:
        return _candidate(req.npcId, raw, previous, root)
    except Rejected as exc:
        domains = {e.domain for e in exc.report.errors}
        if len(domains) != 1 or not isinstance(raw, dict):
            raise
        domain = domains.pop()
        if domain not in REPAIRS:
            raise
        feedback = [e.model_dump(mode="json") for e in exc.report.errors]

    model = REPAIRS[domain]
    fragment = {key: raw[key] for key in model.model_fields if key in raw}
    run["repair"] = dict(domain=domain, errors=feedback)
    run["calls"] += 1
    patch = provider.repair(domain, deepcopy(fragment), deepcopy(feedback))
    # extra="forbid" rejects cross-domain writes. The second pass is terminal.
    if domain == "reactions":
        patch = normalize_generated_ids(patch, previous[REACTIONS])
    repaired = model.model_validate(patch).model_dump(mode="json")
    return _candidate(req.npcId, {**raw, **repaired}, previous, root)


def generate_or_update_npc(request, *, provider="mock", base=None, output_dir=None, slot_root=None):
    result = RunResult()
    try:
        if base is not None:
            manifest, previous, _ = read_bundle(base)
            if slot_root is not None and slot_root != manifest.slot_root:
                raise ValueError("Update must use the base slot_root")
            slot_root = manifest.slot_root
        else:
            previous = empty_town(read_seed().reactions)
        if isinstance(request, dict) and "npcId" not in request:
            npc = allocate_next_npc_id(request.get("faction") or "Town", (m["Name"] for m in previous[MASTER]))
            request = dict(request, npcId=npc)
        req = TownRequest.model_validate(request)
        root = SLOT if slot_root is None else slot_root
        if not re.fullmatch(SLOT_PATTERN, root):
            raise ValueError("Invalid slot_root")
        if isinstance(provider, str):
            provider = PROVIDERS[provider]()
        run = dict(npcId=req.npcId, source=getattr(provider, "source", "custom"), calls=0)
        result.runs.append(run)
        tables = _generate(req, previous, root, provider, run)
        directory = output_dir or ROOT / "output" / "town" / uuid4().hex
        result.publish(tables, directory, root)
    except (ValueError, OSError, KeyError, TypeError, RuntimeError, subprocess.SubprocessError,
            OpenAIError) as exc:
        result.reject(exc)
    return result
