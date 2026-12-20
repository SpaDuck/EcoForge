"""A single local knowledge source. Editors send facts, never paths or model-picked files."""
import hashlib
import re
from functools import lru_cache
from pathlib import Path

from . import ability_sources
from .contracts import ABILITY_ROWS, OBJECTS

SKILL = Path(__file__).resolve().parent / "skills" / "ecoforge" / "SKILL.md"
CORE = ("通用", "日程", "目标与场所", "组合动作")
PROGRAM = "/Script/EcoForge.NPCAbility_Program"
NATIVE = {"/Script/EcoForge." + name: name for name in ability_sources.NATIVE}


@lru_cache(maxsize=1)
def sections():
    # One editor job per process. Pin the exact same text across generation, repair and review.
    if SKILL.resolve() != SKILL or not SKILL.is_file() or SKILL.stat().st_size > 48000:
        raise ValueError("共用生产规则文件缺失或无效，请检查项目内的 SKILL.md。")
    parts = re.split(r"^## (.+?)\s*$", SKILL.read_text(encoding="utf-8-sig"), flags=re.MULTILINE)
    keys = parts[1::2]
    rules = {k: v.strip() for k, v in zip(keys, parts[2::2], strict=True)}
    if len(keys) != len(rules) or not all(rules.get(k) for k in (*CORE, "示例", *NATIVE.values())):
        raise ValueError("共用生产规则缺少段落或含重名段落。")
    return rules


def revision():
    # Only a short provenance label is returned to Slate. No C++ or prompt is stored in DT rows.
    payload = "\n".join(k + "\n" + v for k, v in sections().items())
    return hashlib.sha256(payload.encode("utf-8")).hexdigest()[:8]


def instructions(*, examples=False):
    keys = (*CORE, "示例") if examples else CORE
    return "\n\nEcoForge Studio Skill " + revision() + "\n" + "\n".join(sections()[k] for k in keys)


def card(row):
    cls = row["AbilityClass"]
    facts = dict(abilityClass=cls, defaultScope=row.get("DefaultTargetScope", "Inherit"),
                 defaultGranted=row["bDefaultGranted"], passive=row.get("bPassive", False),
                 functions=row["RequiredFunctions"])
    if cls == PROGRAM:
        return dict(facts, implementation="program", steps=row["Steps"])
    key = NATIVE.get(cls)
    if not key:
        return dict(facts, implementation="unknown", behavior="没有登记实现依据，不得推断具体行为。")
    return dict(facts, implementation="native", behavior=sections()[key])


def type_aliases():
    return {tag.split(".", 1)[1]: tag for tag in OBJECTS
            if tag.startswith("Interact.") and tag.count(".") == 1}


def npc_sources(used, *, bindings, schedule):
    classes = {NATIVE[r["AbilityClass"]] for r in ABILITY_ROWS
               if r["AbilityTag"]["TagName"] in used and r["AbilityClass"] in NATIVE}
    return ability_sources.native_implementation(classes, bindings=bindings, schedule=schedule)


# Keywords select supplemental implementation snippets only. They do not change
# a draft, generate activities, or approve/reject any candidate.
_FEATURES = {
    "NPCAbility_DoorControl": r"门|door",
    "NPCAbility_Interact": r"交互|床|睡|打铁|锻造|喝酒|座位|interact",
    "NPCAbility_Move": r"到达|定点|移动|move",
    "NPCAbility_Wait": r"等待|待命|wait",
    "NPCAbility_Disguise": r"伪装|探子|disguise",
    "NPCAbility_Combat": r"战斗|攻[城击]|combat",
}


def npc_author_context(request):
    prior = request.get("revision", {}).get("turns", [])
    prompt = "\n".join([*(t["text"] for t in prior), request.get("request", "")])
    cards = {row["AbilityTag"]["TagName"]: card(row) for row in ABILITY_ROWS if row["AbilityClass"] != PROGRAM}
    used = {tag for tag, data in cards.items() if (cls := NATIVE.get(data["abilityClass"]))
            and (tag in prompt or re.search(_FEATURES[cls], prompt, re.I))}
    return dict(nativeAbilities=cards, typeAliases=type_aliases(),
                nativeCpp=npc_sources(used, bindings=bool(re.search("绑定|所属|床|睡|binding", prompt, re.I)),
                                      schedule=True))
