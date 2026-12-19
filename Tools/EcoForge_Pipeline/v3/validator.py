"""Validate semantic candidates and independently reconstruct them from UE snapshots."""
import json
import re
from collections import Counter, defaultdict

from pydantic import ValidationError

from .contracts import (
    ENTITY_PATTERN, IDENTITIES, MASTER, ROLE_CODES, ROOT, SCHEDULE, SLOT,
    EntityRequest, EntitySemanticDraft, Report,
)
from .registry import DOMAIN_REGISTRY, TABLES, ue_path
from .shadow import check_shadowing

LOCATIONS = {entry["location_id"]: entry for entry in
             json.loads((ROOT / "locations.json").read_text(encoding="utf-8"))}
BASE_ACTIONS = {
    role: {"Idle", "Rest", "Patrol"} | extra for role, extra in
    [("Herbivore", {"Forage"}), ("Predator", set()), ("CampNPC", {"Work", "Eat"})]
}


def validate_request(req: EntityRequest):
    report = Report()
    if (not re.fullmatch(ENTITY_PATTERN, req.entityId) or req.entityId.endswith("_000")
            or ROLE_CODES.get(req.entityId.split("_")[-2]) != req.role):
        report.add("request", "ENTITY_ID", "entityId", req.entityId, f"{req.role} 001..999")
    if len(set(req.slots)) != len(req.slots):
        report.add("request", "DUPLICATE_SLOT", "slots", req.slots, "unique slots")
    for slot in req.slots:
        if req.role not in DOMAIN_REGISTRY[slot].roles:
            report.add("request", "ROLE_SLOT", "slots", slot, DOMAIN_REGISTRY[slot].roles)
    actions = req.allowedBaseActions
    if actions is not None and (not actions or not set(actions) <= BASE_ACTIONS[req.role]):
        report.add("request", "BASE_ACTIONS", "allowedBaseActions", actions,
                   sorted(BASE_ACTIONS[req.role]))
    return report


def normalize_schedule(rows):
    result = []
    for row in rows:
        if row.start == row.end:
            raise ValueError("start == end")
        if row.start < row.end:
            result.append(row)
        else:
            result.append(row.model_copy(update={"end": 1440}))
            if row.end:
                result.append(row.model_copy(update={"start": 0}))
    return sorted(result, key=lambda row: row.start)


def _clock(minute):
    return f"{minute // 60:02d}:{minute % 60:02d}"


def _location(report, domain, path, value):
    if value not in LOCATIONS:
        report.add(domain, "UNKNOWN_LOCATION", path, value, list(LOCATIONS))


def validate_schedule(rows, actions, report):
    events = Counter({0: 0, 1440: 0})
    for i, row in enumerate(rows):
        path = f"schedule[{i}]"
        _location(report, "schedule", path + ".locationId", row.locationId)
        if not row.activityLabel.strip():
            report.add("schedule", "BLANK_LABEL", path + ".activityLabel", row.activityLabel,
                       "1..24 nonblank")
        if row.action not in actions:
            report.add("schedule", "BASE_ACTION", path + ".action", row.action, sorted(actions))
        if row.start == row.end:
            report.add("schedule", "ZERO_DURATION", path, row.start, "start != end")
            continue
        for part in normalize_schedule([row]):
            events[part.start] += 1
            events[part.end] -= 1
    depth = 0
    times = sorted(events)
    for start, end in zip(times, times[1:]):
        depth += events[start]
        if depth != 1:
            code = "SCHEDULE_OVERLAP" if depth else "SCHEDULE_GAP"
            span = f"{_clock(start)}-{_clock(end)}"
            report.add("schedule", code, "schedule", {"interval": span, "count": depth},
                       "exactly one activity per minute",
                       message=f"{span} 命中 {depth} 段日程，应恰好命中 1 段")


def validate_draft(req: EntityRequest, draft: EntitySemanticDraft):
    report = validate_request(req)
    ident = draft.identity
    for key in ("displayName", "occupation"):
        value = getattr(ident, key)
        if not value.strip():
            report.add("identity", "BLANK", f"identity.{key}", value, "nonblank")
    for key in ("homeLocationId", "workLocationId"):
        _location(report, "identity", f"identity.{key}", getattr(ident, key))
    validate_schedule(draft.schedule, req.allowedBaseActions or BASE_ACTIONS[req.role], report)
    for domain, plugin in DOMAIN_REGISTRY.items():
        key = domain.lower()
        rows = getattr(draft, key)
        if rows and domain not in req.slots:
            report.add(key, "ORPHAN_DOMAIN", key, len(rows), "unmounted domain must be []")
        if not rows and domain in req.slots:
            report.add(key, "EMPTY_SLOT", key, 0, "mounted domain requires rows")
        plugin.validator_fn(rows, req.role, ident.senseRadius, report)
    return report


def _index(tables, report):
    index = {name: defaultdict(list) for name in TABLES}
    for name, (model, _) in TABLES.items():
        names = set()
        if not isinstance(tables[name], list):
            report.add("bundle", "ARRAY", name, type(tables[name]).__name__, "array")
            continue
        for i, raw in enumerate(tables[name]):
            path = f"{name}[{i}]"
            try:
                row = model.model_validate(raw).model_dump(mode="json")
            except ValidationError as exc:
                report.add("bundle", "ROW_SCHEMA", path, str(exc), model.__name__)
                continue
            key = row["Name"].casefold()
            if key in names:
                report.add("bundle", "DUPLICATE_NAME", path, key, "unique FName")
            names.add(key)
            entity = row.get("EntityId", row["Name"])
            if not re.fullmatch(ENTITY_PATTERN, entity) or entity.endswith("_000"):
                report.add("bundle", "ENTITY_ID", path, entity, ENTITY_PATTERN)
                continue
            index[name][entity].append(row)
    return index


def _validate_partition(entity, index, root, report):
    master = index[MASTER][entity][0]
    ident = index[IDENTITIES][entity][0]
    for field, name in (("IdentityTable", IDENTITIES), ("BaseScheduleTable", SCHEDULE)):
        if master[field] != ue_path(root, name):
            report.add("master", "REFERENCE", field, master[field], ue_path(root, name))
    paths = {ue_path(root, p.table_name): key for key, p in DOMAIN_REGISTRY.items()}
    slots = []
    seen = set()
    for slot in master["AdvancedBehaviorTables"]:
        path = slot["BehaviorTable"]
        if path not in paths:
            report.add("master", "SLOT_PATH", "AdvancedBehaviorTables", path, list(paths))
            continue
        if path in seen:
            report.add("master", "DUPLICATE_SLOT", "AdvancedBehaviorTables", path, "unique")
        seen.add(path)
        if not index[DOMAIN_REGISTRY[paths[path]].table_name]:
            report.add("master", "ABSENT_TABLE", path, path, "nonempty table")
        if slot["bEnabled"]:
            slots.append(paths[path])

    data = {"identity": {k[0].lower() + k[1:]: v for k, v in ident.items()
                         if k not in ("Role", "Name")}, "schedule": []}
    for s in index[SCHEDULE].get(entity, []):
        start, end = s["StartMinute"], s["EndMinute"]
        if start >= end:
            report.add("schedule", "UNNORMALIZED", s["Name"], [start, end], "start < end")
        expected = f"{entity}_S_{start:04d}"
        if s["Name"] != expected:
            report.add("schedule", "ROW_NAME", s["Name"], s["Name"], expected)
        data["schedule"].append(dict(start=start, end=end, action=s["ActionState"],
                                     locationId=s["LocationId"], activityLabel=s["ActivityLabel"]))
    ordered = {}
    for domain, plugin in DOMAIN_REGISTRY.items():
        rows = sorted(index[plugin.table_name].get(entity, []),
                      key=lambda r: -r["SubPriority"])
        ordered[domain] = rows
        data[domain.lower()] = [plugin.decode(r) for r in rows]
        for i, row in enumerate(rows, 1):
            expected = f"{entity}_{domain.upper()}_{i:02d}"
            if row["Name"] != expected:
                report.add(domain, "ROW_NAME", row["Name"], row["Name"], expected)
            priority = len(rows) + 1 - i
            if row["SubPriority"] != priority:
                report.add(domain, "SUBPRIORITY", row["Name"], row["SubPriority"], priority)

    req = EntityRequest(entityId=entity, role=ident["Role"], slots=slots)
    report.extend(validate_draft(req, EntitySemanticDraft.model_validate(data)))
    report.extend(check_shadowing([row for key in slots for row in ordered[key]],
                                  ident["SenseRadius"]))


def validate_bundle(tables, slot_root=SLOT):
    report = Report()
    if not isinstance(tables, dict) or set(tables) != set(TABLES):
        report.add("bundle", "TABLE_SET", "tables", list(tables) if isinstance(tables, dict)
                   else None, list(TABLES))
        return report
    index = _index(tables, report)
    entities = set(index[MASTER])
    if not entities:
        report.add("bundle", "EMPTY_BUNDLE", MASTER, 0, ">=1 entity")
    for name, partitions in index.items():
        for orphan in sorted(set(partitions) - entities):
            report.add("bundle", "FOREIGN_KEY", name, orphan, "existing master")
    for entity in sorted(entities):
        if entity not in index[IDENTITIES]:
            report.add("bundle", "MISSING_IDENTITY", entity, None, "one identity")
            continue
        part = Report()
        _validate_partition(entity, index, slot_root, part)
        for issue in part.issues:
            issue.path = f"{entity}.{issue.path}"
        report.extend(part)
    for issue in report.issues:
        if issue.stage == "semantic":
            issue.stage = "bundle"
    return report
