"""Deterministic validation of complete UE tables, including unbound library rows."""
import re
from collections import defaultdict

from pydantic import ValidationError

from v3.registry import ue_path
from .grants import parameter_error
from .contracts import (
    ACTIONS, PARAMETERS,
    ABILITIES, ABILITY_ROWS, COMMON, CONDITIONS, IDENTITIES, MASTER, SEGMENTS, NPC_QUERIES, OBJECTS, OWNERS, REACTIONS,
    REFERENCES, REPAIRS, SCHEDULE, SLOT, SLOT_PATTERN, TABLES, Report,
)

CONDITIONAL = {"ObjectVacant", "GuestNeedsService", "DoorNeedsOpen", "DoorNeedsClose"}
FORBIDDEN = {"Town": "BanditRaidActive", "Bandit": "TownUnderAttack"}


class Rejected(ValueError):
    def __init__(self, report):
        self.report = report
        super().__init__(" | ".join(f"{e.code} {e.path}" for e in report.errors))


def require_valid(report):
    if not report.valid:
        raise Rejected(report)


def schema_errors(exc, prefix="draft"):
    report = Report()
    for error in exc.errors(include_url=False):
        loc = error["loc"]
        path = prefix + "".join(f"[{p}]" if isinstance(p, int) else f".{p}" for p in loc)
        domain = next((k for k, model in REPAIRS.items()
                       if loc and loc[0] in model.model_fields), "bundle")
        code = "UNKNOWN_TAG" if error["type"] == "literal_error" else "SCHEMA"
        report.add(domain, code, path, error["input"], error["msg"], stage="schema")
    return report


def normalize_schedule(schedule):
    """Input minutes are half-open. A block ending at midnight has no second piece."""
    result = []
    report = Report()
    for i, s in enumerate(schedule):
        if s.start == s.end:
            report.add("schedule", "ZERO_DURATION", f"schedule[{i}].end", s.end, "end != start")
        elif s.start < s.end:
            result.append(s)
        else:
            result.append(s.model_copy(update={"end": 1440}))
            if s.end:
                result.append(s.model_copy(update={"start": 0}))
    result.sort(key=lambda s: s.start)
    # Reject ambiguous ordering before allocating schedule IDs.
    for left, right in zip(result, result[1:]):
        if left.start == right.start:
            report.add("schedule", "SCHEDULE_OVERLAP", f"schedule[start={right.start}]",
                       right.start, f">= {left.end}")
    require_valid(report)
    return result


def _window(start, end):
    # One bit per minute. Containment is exact even for two wrapping windows.
    if start <= end:
        return (1 << end) - (1 << start)
    return (1 << 1440) - (1 << start) + (1 << end) - 1


def _tag(report, domain, path, tag, allowed, optional=False):
    if tag not in allowed and not (optional and tag == ""):
        report.add(domain, "UNKNOWN_TAG", path + ".TagName", tag, allowed)


def _action(report, domain, path, row):
    # 交互物管线接入后，由生成器按自然语言从交互物总表查找目标及交互类型。
    # 此处只校验已有标签，不在 NPC 管线重复维护能力与交互物的对应表。
    _tag(report, domain, path + ".RequiredAbilityTag", row.RequiredAbilityTag.TagName, ACTIONS)
    optional = (row.RequiredAbilityTag.TagName in NPC_QUERIES
                and not _slot(row) and not row.bUseOwnerFilter and row.TargetScope == "Inherit")
    _tag(report, domain, path + ".TargetObjectTag", row.TargetObjectTag.TagName, OBJECTS, optional=optional)


def _slot(row):
    return "" if row.TargetBinding in ("", "None") else row.TargetBinding.casefold()


def _check_slot(report, domain, path, row):
    key = _slot(row)
    if not key:
        return
    target = row.TargetObjectTag.TagName
    steps = next((a["Steps"] for a in ABILITY_ROWS if a["AbilityTag"]["TagName"] ==
                  row.RequiredAbilityTag.TagName), [])
    if (key == "none" or re.fullmatch(r"[0-9a-f]{32}", key.replace("-", "")) or
            key.startswith(("interact.", "world.")) or "interact."+key in {x.casefold() for x in OBJECTS}):
        report.add(domain, "INVALID_BINDING", path+".TargetBinding", row.TargetBinding,
                   "填写逻辑绑定名，如 HomeBed。不能使用物件类型、保留名或实例 ID")
    if (row.TargetScope != "Inherit" or row.bUseOwnerFilter or (steps and steps[0]["Op"] == "PatrolPoint") or
            (domain == "reactions" and row.TriggerType in CONDITIONAL and
             row.ConditionObjectTag.TagName == target)):
        report.add(domain, "BINDING_MODE_CONFLICT", path+".TargetBinding", row.TargetBinding,
                   "实例绑定不能同时指定场所范围、同归属过滤、巡逻路线或事件指定的目标")


def _check_owned(report, domain, path, row, owned, owner):
    ability = row.RequiredAbilityTag.TagName
    if ability not in owned:
        report.add(domain, "MISSING_REQUIRED_ABILITY", path + ".RequiredAbilityTag.TagName",
                   sorted(owned), ability)
    if row.bUseOwnerFilter and not owner:
        report.add("identity", "MISSING_OWNER_TAG", path + ".bUseOwnerFilter", owner,
                   "non-empty Identity.OwnerTag")


def _activities(row):
    yield row.Name, row
    for i, activity in enumerate(row.Alternatives):
        yield f"{row.Name}.Alternatives[{i}]", activity


def _schedule(report, npc, rows, owned, owner):
    cursor = 0
    ordered = sorted(rows, key=lambda r: r.StartMinute)
    for i, row in enumerate(ordered):
        path = f"{SCHEDULE}[{row.Name}][{npc}]"
        if row.bStartNextOnSuccess:
            # A midnight split is one logical slot. Skip the morning half only at wraparound.
            j = (i + 1) % len(ordered)
            if j == 0 and ordered[0].bContinuesPreviousDay and len(ordered) > 1:
                j = 1
            if not row.bOncePerSlot or j == i or ordered[j].bOncePerSlot:
                report.add("schedule", "INVALID_SUCCESS_CONTINUATION", path + ".bStartNextOnSuccess",
                           True, "单次接续持续时段", message="提前执行下一段要求本段为单次、下一段为持续，不能跳过其他单次时段。")
        if row.bContinuesPreviousDay:
            last = ordered[-1]
            fields = {"Name", "StartMinute", "EndMinute", "bContinuesPreviousDay"}
            if (row.StartMinute != 0 or last is row or not (row.Alternatives or row.bOncePerSlot) or
                    row.model_dump(exclude=fields) != last.model_dump(exclude=fields)):
                report.add("schedule", "INVALID_CONTINUATION", path, row.Name, "跨午夜的两段必须使用相同活动、权重和执行次数设置")
        for key, activity in _activities(row):
            _check_owned(report, "schedule", f"{SCHEDULE}[{key}][{npc}]", activity, owned, owner)
        if row.StartMinute != cursor:
            code = "SCHEDULE_OVERLAP" if row.StartMinute < cursor else "SCHEDULE_GAP"
            report.add("schedule", code, path + ".StartMinute", row.StartMinute, cursor)
        cursor = max(cursor, row.EndMinute)
    if cursor != 1440:
        report.add("schedule", "SCHEDULE_GAP", f"{SCHEDULE}[{npc}].EndMinute", cursor, 1440)


def _bindings(report, master, identity, library, owned):
    seen = set()
    earlier = defaultdict(list)
    for i, binding in enumerate(master.Reactions):
        key = binding.ReactionId
        path = f"{MASTER}[{master.Name}].Reactions[{i}].ReactionId"
        if key in seen:
            report.add("reactions", "DUPLICATE_REACTION", path, key, "unique ReactionId")
        seen.add(key)
        if key not in library:
            report.add("reactions", "UNKNOWN_REACTION", path, key, sorted(library))
            continue
        row = library[key]
        source = f"{path} -> {REACTIONS}[{key}]"
        _check_owned(report, "reactions", source, row, owned, identity.OwnerTag.TagName)
        if row.TriggerType == FORBIDDEN[identity.Faction]:
            report.add("reactions", "FACTION_CONFLICT", source + ".TriggerType",
                       row.TriggerType, f"compatible with {identity.Faction}")
        if not binding.bEnabled:
            continue
        # Resolve() can reject a higher priority row on ability, target or ownership.
        group = (row.TriggerType, row.ConditionObjectTag.TagName, row.RequiredAbilityTag.TagName,
                 row.TargetObjectTag.TagName, row.bUseOwnerFilter, row.TargetScope, _slot(row))
        mask = _window(row.TimeWindowStart, row.TimeWindowEnd)
        predicate = row.ExtraCondition, row.ExtraValue
        for prior, coverage, prior_predicate in earlier[group]:
            # An unconditional earlier rule also covers a more specific copy of the same action.
            if (prior_predicate[0] == "Always" or prior_predicate == predicate) and mask and coverage & mask == mask:
                report.add("reactions", "SHADOWED_REACTION", path, key,
                           f"at least one minute outside {prior}")
                break
        earlier[group].append((key, mask, predicate))


def _parse_tables(report, tables):
    if not isinstance(tables, dict) or set(tables) != set(TABLES):
        report.add("bundle", "TABLE_SET", "tables", list(tables) if isinstance(tables, dict)
                   else type(tables).__name__, list(TABLES))
        return {}
    parsed = {}
    for name, (model, _) in TABLES.items():
        if not isinstance(tables[name], list):
            report.add("bundle", "SCHEMA", name, type(tables[name]).__name__, "array")
            continue
        parsed[name] = {}
        seen = set()
        for index, data in enumerate(tables[name]):
            try:
                row = model.model_validate(data)
            except ValidationError as exc:
                report.extend(schema_errors(exc, f"{name}[{index}]"))
                continue
            key = row.Name
            if not re.fullmatch(r"[0-9]{6}", key) or not key.startswith(str(SEGMENTS[name])) or key.endswith("00000"):
                report.add("bundle", "INVALID_KEY", f"{name}[{index}].Name", key, "nonzero six-digit segment ID")
            if key in seen:
                report.add("bundle", "DUPLICATE_KEY", f"{name}[{index}].Name", key, "unique ID")
            seen.add(key)
            parsed[name][row.Name] = row
    return parsed


def validate_bundle(tables, slot_root=SLOT):
    report = Report()
    if not re.fullmatch(SLOT_PATTERN, slot_root):
        report.add("bundle", "INVALID_SLOT", "slot_root", slot_root, "/Game/.../SlotA")
    data = _parse_tables(report, tables)
    if not report.valid:
        return report
    masters, identities, library = data[MASTER], data[IDENTITIES], data[REACTIONS]
    if not masters:
        report.add("bundle", "EMPTY_TOWN", MASTER, 0, "at least one NPC")
    links = [m.IdentityRowId for m in masters.values()]
    if set(links) != set(identities) or len(set(links)) != len(links):
        report.add("bundle", "NPC_FOREIGN_KEY", MASTER, links, "one unique identity per NPC")

    for key, row in library.items():
        path = f"{REACTIONS}[{key}]"
        _action(report, "reactions", path, row)
        _check_slot(report, "reactions", path, row)
        values = CONDITIONS[row.ExtraCondition][1] or ["None"]
        if row.ExtraValue not in values:
            report.add("reactions", "INVALID_FILTER", path + ".ExtraValue", row.ExtraValue, values)
        conflicts = {"TownUnderAttack": "Safe", "BanditRaidActive": "Safe", "Raining": "Dry",
                     "Storm": "Dry", "ClearWeather": "Raining", "EnemyInSight": "NoEnemyVisible"}
        if (row.ExtraCondition == conflicts.get(row.TriggerType) or
                row.ExtraCondition in {"LacksAbility", "CannotUseAbility"} and
                row.ExtraValue == row.RequiredAbilityTag.TagName):
            report.add("reactions", "IMPOSSIBLE_FILTER", path + ".ExtraCondition", row.ExtraCondition,
                       "附加条件不能与触发条件或执行能力矛盾")
        condition = row.ConditionObjectTag.TagName
        if not condition and row.TriggerType in CONDITIONAL:
            report.add("reactions", "MISSING_CONDITION", path + ".ConditionObjectTag.TagName",
                       condition, OBJECTS)
        _tag(report, "reactions", path + ".ConditionObjectTag", condition, OBJECTS, optional=True)
        if not _window(row.TimeWindowStart, row.TimeWindowEnd):
            report.add("reactions", "EMPTY_WINDOW", path + ".TimeWindowEnd",
                       row.TimeWindowEnd, "non-empty window, use 0..1440 for all day")

    schedules = defaultdict(list)
    for key, row in data[SCHEDULE].items():
        path = f"{SCHEDULE}[{key}]"
        for name, activity in _activities(row):
            _action(report, "schedule", f"{SCHEDULE}[{name}]", activity)
            _check_slot(report, "schedule", f"{SCHEDULE}[{name}]", activity)
        if row.NPCId not in masters:
            report.add("bundle", "ORPHAN_SCHEDULE", path + ".NPCId", row.NPCId, "known NPCId")
        if row.StartMinute >= row.EndMinute:
            report.add("schedule", "INVALID_INTERVAL", path + ".EndMinute", row.EndMinute,
                       f"> {row.StartMinute} after midnight split")
        schedules[row.NPCId].append(row)

    for npc, master in masters.items():
        ordered = [r.Name for r in sorted(schedules[npc], key=lambda r: r.StartMinute)]
        if master.ScheduleRowIds != ordered:
            report.add("schedule", "SCHEDULE_LINK", f"{MASTER}[{npc}].ScheduleRowIds",
                       master.ScheduleRowIds, ordered)
        bindings = [b.ReactionId for b in master.Reactions]
        if master.ReactionRowIds != bindings:
            report.add("reactions", "REACTION_LINK", f"{MASTER}[{npc}].ReactionRowIds",
                       master.ReactionRowIds, bindings)
        for field, table in REFERENCES.items():
            expected = ue_path(slot_root, table)
            if getattr(master, field) != expected:
                report.add("bundle", "TABLE_REFERENCE", f"{MASTER}[{npc}].{field}",
                           getattr(master, field), expected)
        if master.IdentityRowId not in identities:
            continue
        identity = identities[master.IdentityRowId]
        path = f"{IDENTITIES}[{identity.Name}]"
        if master.DisplayName != identity.DisplayName:
            report.add("identity", "DISPLAY_NAME", path, identity.DisplayName, master.DisplayName)
        owner = identity.OwnerTag.TagName
        _tag(report, "identity", path + ".OwnerTag", owner, OWNERS, optional=True)
        granted = set()
        for i, tag in enumerate(identity.GrantedAbilities):
            loc = f"{path}.GrantedAbilities[{i}]"
            _tag(report, "identity", loc, tag.TagName, ABILITIES)
            problem = parameter_error(tag.TagName, PARAMETERS.get(tag.TagName, []),
                                      [p.model_dump() for p in tag.Parameters], identity.Faction)
            if problem:
                report.add("identity", "INVALID_GRANT", loc + ".Parameters", tag.TagName, problem, message=problem)
            if tag.TagName in granted and tag.Parameters:
                report.add("identity", "DUPLICATE_GRANT", loc, tag.TagName, "带参数的能力只能授予一次")
            elif tag.TagName in granted:
                report.add("identity", "DUPLICATE_ABILITY", loc, tag.TagName, "unique ability",
                           severity="warning")
            granted.add(tag.TagName)
        owned = granted.union(COMMON)
        slots = {}
        uses = [pair for r in schedules[npc] for pair in _activities(r)]
        uses.extend((b.ReactionId, library[b.ReactionId]) for b in master.Reactions if b.ReactionId in library)
        for name, activity in uses:
            key = _slot(activity)
            tag = activity.TargetObjectTag.TagName
            if key and slots.setdefault(key, tag) != tag:
                report.add("schedule", "BINDING_TYPE_CONFLICT", f"{MASTER}[{npc}].{name}.TargetBinding",
                           activity.TargetBinding, f"同一绑定只能使用同一种目标类型 {slots[key]}")
        _schedule(report, npc, schedules[npc], owned, owner)
        _bindings(report, master, identity, library, owned)
    return report
