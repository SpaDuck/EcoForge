"""The same definition tables are loaded by FTownDatabase at runtime."""
import json
import re
from pathlib import Path

from .grants import check_definition

CONTENT = Path(__file__).resolve().parents[3] / "Content"
DEFINITIONS = Path(__file__).resolve().parents[1] / "definitions"


def load_rows(name):
    rows = json.loads((DEFINITIONS / (name + ".json")).read_text(encoding="utf-8"))
    if not rows or len({row["Name"].casefold() for row in rows}) != len(rows):
        raise ValueError(f"{name} 必须有数据且行名唯一")
    return rows


SCOPES = {"Inherit": "能力默认", "HomeTown": "所属城镇", "HomePlace": "所属场所",
          "CurrentPlace": "当前场所", "Automatic": "不限场所"}
STATE_RULES = load_rows("DT_StateDefinitions")


def blocking_states(row):
    if row.get("bPassive"):
        return []
    guards = row["ActivationFunctions"] if row["Steps"] and "ActivationFunctions" in row else row["RequiredFunctions"]
    return [r["StateTag"]["TagName"] for r in STATE_RULES
            if r["bBlockAll"] or set(r["BlockedFunctions"]).intersection(guards)]


def ability_catalog(rows, states):
    common, special, seen = [], [], set()
    tags = {tag for group in json.loads((DEFINITIONS.parent / "town_tags.json").read_bytes()).values() for tag in group}
    tags.update(row["AbilityTag"]["TagName"] for row in rows)
    for row in rows:
        tag = row["AbilityTag"]["TagName"]
        if (not re.fullmatch(r"Ability\.[A-Za-z0-9_.]+", tag) or tag.casefold() in seen
                or row.get("DefaultTargetScope", "Inherit") not in SCOPES
                or not row["AbilityClass"] or type(row["bDefaultGranted"]) is not bool
                or any(t not in states for t in blocking_states(row))):
            raise ValueError(f"能力定义无效或重复注册 {tag}")
        check_definition(row, tags)
        seen.add(tag.casefold())
        (common if row["bDefaultGranted"] else special).append(tag)
    return common, special


ANIMATION_SETS = {row["Name"]: row for row in load_rows("DT_NPCAnimationSets")}
ANIMATION_SLOTS = ("Idle", "Walk", "Run", "Action", "Interact", "Sit", "Sleep", "Work")


def visual_catalog(rows):
    names, legacy, defaults = [], {}, []
    for row in rows:
        name = row["Name"]
        if (not row["Mesh"].startswith("/Game/") or not 0.1 <= row["Scale"] <= 3.0
                or type(row["bDefault"]) is not bool or name.casefold() == "none"):
            raise ValueError(f"外观预设无效 {name}")
        animation_set = row.get("AnimationSet")
        if row.get("AnimBlueprint") == "None":
            clips = ANIMATION_SETS.get(animation_set, {})
            if not all(clips.get(slot) for slot in ANIMATION_SLOTS):
                raise ValueError(f"外观 {name} 的动画集缺失或不完整 {animation_set}")
        elif not row.get("AnimBlueprint", "").startswith("/Game/") or animation_set != "None":
            raise ValueError(f"外观 {name} 应指定有效动画蓝图且动画集为 None")
        names.append(name)
        if row["bDefault"]:
            defaults.append(name)
        for npc in row["LegacyNPCIds"]:
            if not re.fullmatch(r"1[0-9]{5}", npc) or npc in legacy:
                raise ValueError(f"旧版外观映射无效 {npc}")
            legacy[npc] = name
    if len(defaults) != 1:
        raise ValueError("请指定唯一的默认外观")
    return names, legacy, defaults[0]


VISUAL_ROWS = load_rows("DT_NPCVisuals")
VISUALS, LEGACY_VISUALS, DEFAULT_VISUAL = visual_catalog(VISUAL_ROWS)


def legacy_visual(npc):
    return LEGACY_VISUALS.get(npc, DEFAULT_VISUAL)
