"""Shared by Studio and the UE importer. No third-party dependencies in the editor."""
import math
import re

DISGUISE = "Ability.Disguise"


def upgrade_identity(row):
    """Adapt old snapshots after integrity checks without editing them on disk."""
    if not isinstance(row, dict) or ("DisguiseFaction" not in row and "SpawnObjectTag" not in row):
        return row
    result = dict(row)
    result.pop("SpawnObjectTag", None)
    side = result.pop("DisguiseFaction", "None")
    if side != "None":
        grants = result.get("GrantedAbilities")
        if side not in ("Town", "Bandit") or not isinstance(grants, list):
            raise ValueError("Invalid legacy DisguiseFaction")
        result["GrantedAbilities"] = grants + [
            dict(TagName=DISGUISE, Parameters=[dict(Key="TargetFaction", Value=side)])]
    return result


def check_definition(row, tags):
    tag = row["AbilityTag"]["TagName"]
    specs = row.get("GrantParameters", [])
    passive = row.get("bPassive", False)
    if type(passive) is not bool or (passive and (row["Steps"] or row["RequiredFunctions"]
                                                  or row.get("ActivationFunctions"))):
        raise ValueError(f"{tag} 被动能力不能配置执行步骤或执行门槛")
    if specs and row["bDefaultGranted"]:
        raise ValueError(f"{tag} 带参数能力必须显式授予")
    keys = set()
    for spec in specs:
        key, kind, options = spec["Key"], spec["Type"], spec["Options"]
        if not key or key != key.strip() or key in keys or kind not in (
                "Boolean", "Integer", "Float", "Enum", "GameplayTag"):
            raise ValueError(f"{tag} 参数键或类型无效 {key}")
        keys.add(key)
        if ((kind in ("Enum", "GameplayTag")) != bool(options) or len(options) != len(set(options))
                or any(not v.strip() or (kind == "GameplayTag" and v not in tags) for v in options)):
            raise ValueError(f"{tag} 参数选项无效 {key}")
    if tag == DISGUISE or row["AbilityClass"] == "/Script/EcoForge.NPCAbility_Disguise":
        if (tag != DISGUISE or row["AbilityClass"] != "/Script/EcoForge.NPCAbility_Disguise"
                or not passive or keys != {"TargetFaction"} or specs[0]["Type"] != "Enum"
                or not set(specs[0]["Options"]) <= {"Town", "Bandit"}):
            raise ValueError("伪装必须是带 TargetFaction 枚举的专属被动能力")


def valid_value(spec, text):
    kind = spec["Type"]
    if not isinstance(text, str) or not text or text != text.strip():
        return False
    if kind == "Boolean":
        return text in ("true", "false")
    if kind == "Integer":
        return bool(re.fullmatch(r"[+-]?[0-9]{1,10}", text)) and -2147483648 <= int(text) <= 2147483647
    if kind == "Float":
        if not re.fullmatch(r"-?(?:[0-9]+(?:[.][0-9]*)?|[.][0-9]+)(?:[eE][+-]?[0-9]+)?", text):
            return False
        n = abs(float(text))
        return math.isfinite(n) and (1.401298464324817e-45 <= n <= 3.4028234663852886e38 or
                                     not re.search("[1-9]", text.lower().split("e")[0]))
    return kind in ("Enum", "GameplayTag") and text in spec["Options"]


def parameter_error(tag, specs, values, faction):
    allowed = {s["Key"]: s for s in specs}
    seen = set()
    for param in values:
        key, value = param["Key"], param["Value"]
        if key not in allowed or key in seen:
            return f"{tag} 未定义或重复的授予参数 {key}"
        if not valid_value(allowed[key], value):
            return f"{tag} 参数 {key} 需要 {allowed[key]['Type']}，可选值 {allowed[key]['Options']}"
        if tag == DISGUISE and value == faction:
            return "伪装阵营不能与真实阵营相同"
        seen.add(key)
    if seen != set(allowed):
        return f"{tag} 缺少授予参数 " + "、".join(sorted(set(allowed) - seen))
    return ""
