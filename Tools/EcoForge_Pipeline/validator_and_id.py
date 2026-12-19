"""Check FEcoEntityRow invariants before creating any importable DataTable."""
import json
import re
from collections import defaultdict
from pathlib import Path

from pydantic import ValidationError

from schemas import (
    GENERATED, ID_PATTERN, EcoBehaviorState, EcoEntityConfig, EcoReactionRule,
    EcoSpeciesRole, EntityBatch, ValidationIssue, ValidationResult,
)

ROLE_CODE = {"Herbivore": "HERB", "Predator": "PRED", "CampNPC": "NPC"}
ASSET_TYPES = {"Texture": ("Textures", "T_Eco_", ".png"), "Audio": ("Audio", "S_Eco_", ".wav")}


def id_prefix(biome: str, role: EcoSpeciesRole | str) -> str:
    if not re.fullmatch("[A-Za-z0-9]+", biome):
        raise ValueError("Biome 必须为英文字母或数字")
    return f"ECO_{biome.upper()}_{ROLE_CODE[EcoSpeciesRole(role)]}_"


class EntityIdAllocator:
    def __init__(self, reserved=()):
        self.used = set()
        for value in reserved:
            self.reserve(value)

    def reserve(self, value: str) -> None:
        if not re.fullmatch(ID_PATTERN, value) or value in self.used:
            raise ValueError(f"EntityId 非法或重复：{value}")
        self.used.add(value)

    def allocate(self, biome: str, role: EcoSpeciesRole | str) -> str:
        prefix = id_prefix(biome, role)
        for n in range(1, 1000):
            value = f"{prefix}{n:03d}"
            if value not in self.used:
                self.reserve(value)
                return value
        raise ValueError(f"{prefix}001–999 已用尽")


def repair_entity_ids(entities: list[EcoEntityConfig]) -> None:
    """Preserve valid IDs, including ones after a duplicate in input order."""
    allocator = EntityIdAllocator()
    pending = []
    for row in entities:
        if (row.EntityId.startswith(id_prefix(row.Biome, row.Role))
                and re.fullmatch(ID_PATTERN, row.EntityId) and row.EntityId not in allocator.used):
            allocator.reserve(row.EntityId)
        else:
            pending.append(row)
    for row in pending:
        row.EntityId = allocator.allocate(row.Biome, row.Role)


def find_cycle(rules: list[EcoReactionRule]) -> str | None:
    """DFS in DataTable order. Keep all outgoing edges except the Idle hold."""
    graph = defaultdict(list)
    for rule in rules:
        a, b = rule.TargetState, rule.NextFallbackState
        if not (a == b == EcoBehaviorState.Idle):
            graph[a].append(b)
    stack, done = [], set()

    def visit(state):
        if state in done:
            return None
        if state in stack:
            return " -> ".join([*stack[stack.index(state):], state])
        stack.append(state)
        for target in graph.get(state, ()):
            if cycle := visit(target):
                return cycle
        stack.pop()
        done.add(state)
        return None

    for state in graph:
        if cycle := visit(state):
            return cycle
    return None


def valid_reference(path: str, kind: str) -> bool:
    folder, prefix, _ = ASSET_TYPES[kind]
    return bool(re.fullmatch(rf"{GENERATED}/{folder}/({prefix}[A-Za-z0-9_]+)\.\1", path))


def schema_issues(exc: ValidationError) -> list[ValidationIssue]:
    return [ValidationIssue(code="schema." + err["type"],
                            path=".".join(map(str, err["loc"])) or "$", message=err["msg"])
            for err in exc.errors(include_input=False, include_url=False)]


def validate_entities(entities: list[EcoEntityConfig], *, require_assets=False) -> ValidationResult:
    try:
        rows = EntityBatch(entities=entities).entities
    except ValidationError as exc:
        return ValidationResult(issues=schema_issues(exc))
    result = ValidationResult()
    seen, refs = set(), set()
    for i, row in enumerate(rows):
        def issue(code, field, message):
            result.issues.append(ValidationIssue(code=code, path=f"entities.{i}.{field}", message=message))

        def reference(path, kind, field):
            if not path and not require_assets:
                return
            if not valid_reference(path, kind) or path.casefold() in refs:
                issue("invalid_reference", field, f"软引用非法或重复：{path}")
            refs.add(path.casefold())

        if row.EntityId in seen:
            issue("duplicate_id", "EntityId", f"EntityId 重复：{row.EntityId}")
        elif not row.EntityId.startswith(id_prefix(row.Biome, row.Role)):
            issue("id_mismatch", "EntityId", "EntityId 与区域或角色不匹配")
        seen.add(row.EntityId)
        reference(row.PortraitTexture, "Texture", "PortraitTexture")
        keys, rule_ids = set(), set()
        for j, line in enumerate(row.Dialogues):
            key = line.DialogueKey.casefold()
            if key in keys or key.strip() in ("", "none"):
                issue("dialogue_key", f"Dialogues.{j}.DialogueKey", f"台词键为空或重复：{line.DialogueKey}")
            keys.add(key)
            reference(line.AudioAsset, "Audio", f"Dialogues.{j}.AudioAsset")
        for j, rule in enumerate(row.Rules):
            name, key = rule.RuleId.casefold(), rule.DialogueKey.casefold()
            if name in rule_ids or name.strip() in ("", "none"):
                issue("rule_id", f"Rules.{j}.RuleId", f"规则 ID 为空或重复：{rule.RuleId}")
            rule_ids.add(name)
            if key not in ("", "none") and key not in keys:
                issue("dangling_dialogue", f"Rules.{j}.DialogueKey", f"找不到台词：{rule.DialogueKey}")
        if cycle := find_cycle(row.Rules):
            issue("fallback_cycle", "Rules", cycle)
    return result


def export_ue_datatable_json(entities: list[EcoEntityConfig], output_path: str | Path) -> Path:
    check = validate_entities(entities, require_assets=True)
    if not check.valid:
        raise ValueError(check.model_dump_json())
    rows = [{"Name": row.EntityId, **row.model_dump(mode="json")} for row in entities]
    path = Path(output_path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(rows, ensure_ascii=False, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    return path
