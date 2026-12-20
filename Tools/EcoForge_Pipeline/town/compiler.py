"""Compile a single partition, validate the full snapshot, then publish by rename."""
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory

from v3.compiler import encode
from v3.registry import ue_path
from .contracts import (
    ACTIVE, COMMON, IDENTITIES, MASTER, REACTIONS, REFERENCES, SCHEDULE, SEGMENTS, SLOT, TABLES,
    ReactionDraft, Report, TableManifest, TownManifest, TownNPCSemanticDraft,
)
from .definitions import legacy_visual
from .grants import upgrade_identity
from .validator import Rejected, normalize_schedule, require_valid, validate_bundle


def compile_grants(draft):
    grants = [tag(a) for a in COMMON + draft.specialAbilities]
    by_tag = {g["TagName"]: g for g in grants}
    for p in draft.abilityParameters:
        if p.ability not in by_tag:
            report = Report()
            report.add("identity", "UNGRANTED_PARAMETER", "abilityParameters", p.ability, "参数只能配置给已勾选的能力")
            raise Rejected(report)
        by_tag[p.ability].setdefault("Parameters", []).append(dict(Key=p.key, Value=p.value))
    return grants


def tag(value):
    return {"TagName": value}


def _linear_color(hex_color):
    # sRGB bytes -> UE FLinearColor, with opaque alpha.
    def channel(byte):
        c = byte / 255
        return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4
    return dict(zip("RGB", map(channel, bytes.fromhex(hex_color[1:]))), A=1.0)


def _action(item):
    return dict(RequiredAbilityTag=tag(item.requiredAbility), TargetObjectTag=tag(item.targetObject),
                bUseOwnerFilter=item.useOwnerFilter,
                TargetScope=item.targetScope)


def compile_reaction(item: ReactionDraft):
    return dict(Name=item.reactionId, DisplayName=item.displayName, TriggerType=item.triggerType.value,
                ExtraCondition=item.extraCondition, ExtraValue=item.extraValue or "None",
                ConditionObjectTag=tag(item.conditionObjectTag), TimeWindowStart=item.timeWindowStart,
                TimeWindowEnd=item.timeWindowEnd, ActionLabel=item.actionLabel,
                DialogueText=item.dialogueText, **_action(item),
                TargetBinding=item.targetBinding or "None")


def next_ids(table, existing, count=1):
    """Allocate in ascending order, reserving the zero suffix in each segment."""
    start = SEGMENTS[table] * 100000
    used = set(existing)
    result = []
    if not count:
        return result
    for number in range(start + 1, start + 100000):
        key = str(number)
        if key not in used:
            result.append(key)
            if len(result) == count:
                return result
    raise ValueError(f"{table} ID segment exhausted")


def _choices(block, continues, legacy):
    # A single legacy activity already means 100%. Do not rewrite unchanged snapshots.
    if legacy and not block.alternatives and block.weight == 1 and not block.oncePerSlot and not block.startNextOnSuccess:
        return {}
    return dict(Weight=block.weight, bContinuesPreviousDay=continues, bOncePerSlot=block.oncePerSlot,
                bStartNextOnSuccess=block.startNextOnSuccess,
                Alternatives=[dict(Weight=a.weight, ActivityLabel=a.activityLabel,
                                   TargetBinding=a.targetBinding or "None", **_action(a))
                              for a in block.alternatives])


def compile_npc(npc_id, draft: TownNPCSemanticDraft, slot_root=SLOT, *, previous=None):
    """Keep existing links on edits. Only allocate after splitting midnight blocks."""
    previous = previous or empty_town([])
    old = next((m for m in previous[MASTER] if m["Name"] == npc_id), None)
    identity_id = old["IdentityRowId"] if old else next_ids(
        IDENTITIES, (r["Name"] for r in previous[IDENTITIES]))[0]
    blocks = normalize_schedule(draft.schedule)
    schedule_ids = old["ScheduleRowIds"][:len(blocks)] if old else []
    schedule_ids.extend(next_ids(SCHEDULE, (r["Name"] for r in previous[SCHEDULE]),
                                 len(blocks) - len(schedule_ids)))
    master = dict(Name=npc_id, DisplayName=draft.displayName, IdentityRowId=identity_id,
                  ScheduleRowIds=schedule_ids, ReactionRowIds=list(draft.reactionIds),
                  **{k: ue_path(slot_root, v) for k, v in REFERENCES.items()},
                  Reactions=[dict(ReactionId=key, bEnabled=True) for key in draft.reactionIds])
    identity = dict(Name=identity_id, DisplayName=draft.displayName, Occupation=draft.occupation,
                    Faction=draft.faction.value, BaseMoveSpeed=draft.baseMoveSpeed,
                    SenseRadius=draft.senseRadius, VisualColor=_linear_color(draft.visualColorHex),
                    OwnerTag=tag(draft.ownerTag),
                    GrantedAbilities=compile_grants(draft))
    # Preserve byte-identical legacy rows on a no-op round trip.
    if (not old or draft.visualPreset != legacy_visual(npc_id) or
            any(r["Name"] == identity_id and "VisualPreset" in r for r in previous[IDENTITIES])):
        identity["VisualPreset"] = draft.visualPreset
    legacy_rows = {r["Name"] for r in previous[SCHEDULE] if "Weight" not in r}
    overnight = any((s.alternatives or s.oncePerSlot) and 0 < s.end < s.start for s in draft.schedule)
    schedule = [
        dict(Name=key, NPCId=npc_id, StartMinute=s.start,
             EndMinute=s.end, ActivityLabel=s.activityLabel, **_action(s),
             **_choices(s, overnight and s.start == 0, key in legacy_rows),
             **({"TargetBinding": s.targetBinding or "None"} if s.targetBinding or not old or
                any(r["Name"] == key and "TargetBinding" in r for r in previous[SCHEDULE]) else {}))
        for key, s in zip(schedule_ids, blocks, strict=True)
    ]
    # Preserve legacy rows on a read/edit with no scope override, including nested alternatives.
    by_key = {row["Name"]: row for row in previous[SCHEDULE]}
    for row in schedule:
        before = by_key.get(row["Name"], {})
        if before and "bStartNextOnSuccess" not in before and not row.get("bStartNextOnSuccess"):
            row.pop("bStartNextOnSuccess", None)
        if before and "bOncePerSlot" not in before and not row.get("bOncePerSlot"):
            row.pop("bOncePerSlot", None)
        for action, original in zip([row, *row.get("Alternatives", [])], [before, *before.get("Alternatives", [])]):
            if original and "TargetScope" not in original and action["TargetScope"] == "Inherit":
                del action["TargetScope"]
    return {MASTER: [master], IDENTITIES: [identity], SCHEDULE: schedule,
            REACTIONS: [compile_reaction(r) for r in draft.customReactions]}


def empty_town(reactions):
    return {MASTER: [], IDENTITIES: [], SCHEDULE: [],
            REACTIONS: [compile_reaction(r) for r in reactions]}


def merge_partition(previous, partition):
    """Replace one NPC. Shared rows are append-only, identical references are safe."""
    master, = partition[MASTER]
    npc = master["Name"]
    merged = {}
    for name in (MASTER, IDENTITIES, SCHEDULE):
        field = "NPCId" if name == SCHEDULE else "Name"
        owner = master["IdentityRowId"] if name == IDENTITIES else npc
        if any(row[field] != owner for row in partition[name]):
            raise ValueError("Mixed NPC partition")
        merged[name] = [row for row in previous[name] if row[field] != owner] + partition[name]
    merged[REACTIONS] = list(previous[REACTIONS])
    library = {row["Name"].casefold(): row for row in previous[REACTIONS]}
    seen = set()
    report = Report()
    for i, row in enumerate(partition[REACTIONS]):
        key = row["Name"].casefold()
        if key in seen or (key in library and row != ({"TargetScope": "Inherit", "TargetBinding": "None", "ExtraCondition": "Always", "ExtraValue": "None"} | library[key])):
            report.add("reactions", "REACTION_CONFLICT", f"customReactions[{i}].reactionId",
                       row["Name"], "new unique ID or unchanged shared definition")
        elif key not in library:
            merged[REACTIONS].append(row)
        seen.add(key)
    require_valid(report)
    for rows in merged.values():
        rows.sort(key=lambda row: row["Name"])
    return merged


def make_manifest(tables, slot_root):
    metadata = {}
    for name, (_, struct) in TABLES.items():
        rows = tables[name]
        metadata[name] = TableManifest(
            file=name + ".json", ue_path=ue_path(slot_root, name), row_struct=struct,
            row_count=len(rows), present=True, sha256=hashlib.sha256(encode(rows)).hexdigest())
    return TownManifest(schema_version="4.0", slot_root=slot_root, tables=metadata,
                        npcs=sorted(row["Name"] for row in tables[MASTER]))


def _files(manifest, tables, report):
    files = {name + ".json": encode(rows) for name, rows in tables.items()}
    files["manifest.json"] = encode(manifest)
    files["bundle_state.json"] = encode(dict(slot_root=manifest.slot_root, tables=tables,
                                             npcs=manifest.npcs))
    files["validation_report.json"] = encode(dict(
        valid=report.valid, error_count=len(report.errors), warning_count=len(report.warnings),
        issues=report.model_dump(mode="json")["issues"]))
    return files


def read_bundle(directory):
    """Recompute all seven files from known filenames, never follow manifest paths."""
    directory = Path(directory)
    manifest = TownManifest.model_validate_json((directory / "manifest.json").read_bytes())
    tables = {name: json.loads((directory / (name + ".json")).read_bytes()) for name in TABLES}
    report = validate_bundle(tables, manifest.slot_root)
    require_valid(report)
    expected = make_manifest(tables, manifest.slot_root)
    for name, data in _files(expected, tables, report).items():
        if (directory / name).read_bytes() != data:
            raise ValueError(f"Integrity mismatch: {name}")
    return manifest, tables, report


def validate_directory(directory):
    try:
        return read_bundle(directory)[2]
    except Rejected as exc:
        return exc.report
    except (ValueError, OSError) as exc:
        report = Report()
        report.add("bundle", "INTEGRITY", str(directory), str(exc), "complete Town v4 snapshot",
                   stage="disk", message=str(exc))
        return report


def check_snapshot_target(directory):
    """Only UE's verified import may promote a candidate to the active source."""
    if Path(directory).resolve().is_relative_to(ACTIVE.resolve()):
        raise ValueError("不能直接写入 town_active，请在 UE 的 NPC Studio 中校验并导入。")


def for_publication(tables):
    """Upgrade all identities together, keeping the source snapshot and its hash unchanged."""
    return {**tables, IDENTITIES: [upgrade_identity(row) for row in tables[IDENTITIES]]}


def publish_bundle(tables, directory, *, slot_root=SLOT):
    # This also backs up existing snapshots. Only authors of new candidates migrate rows.
    check_snapshot_target(directory)
    report = validate_bundle(tables, slot_root)
    require_valid(report)
    manifest = make_manifest(tables, slot_root)
    files = _files(manifest, tables, report)
    target = Path(directory)
    if target.exists() and any(target.iterdir()):
        if (set(p.name for p in target.iterdir()) == set(files)
                and all((target / name).read_bytes() == data for name, data in files.items())):
            return manifest, report
        raise FileExistsError(f"已有发布包，请选择新版本目录 {target}")
    target.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=target.parent, prefix=".town-stage-") as temp:
        staged = Path(temp) / "bundle"
        staged.mkdir()
        for name, data in files.items():
            (staged / name).write_bytes(data)
        read_bundle(staged)
        if target.exists():
            target.rmdir()  # Fails safely if another writer has already published.
        staged.rename(target)
    return manifest, report
