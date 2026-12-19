"""Resolve explicit NPC Studio examples locally, from the same batch as the edited NPC."""
import re

from .contracts import ABILITY_ROWS, COMMON, MASTER, SPECIAL


_REFERENCE = re.compile(
    r"(参考|参照|照着|模仿|借鉴|仿照|沿用|套用|学习|复制|照搬|跟|和|像)"
    r"(?:一下)?(?:npc(?:id)?|编号为?|id为?)?", re.I)
_CLAUSE = re.compile(r"[，,。！？!?；;\n]")
_WALK = re.compile("散步|闲逛|溜达|遛弯|漫步|闲走")
_EXPLICIT_MOVE = re.compile(r"单点|定点|固定|只去|走到|停留|原地|不巡逻|不要循环|不循环|(?:Ability\.)?Move(?:To)?\b", re.I)


def _compact(text):
    return re.sub(r"""[\s·•「」“”"'《》【】()（）:#：]""", "", text).casefold()


def resolve_references(book, prompt):
    """Match a full name, a unique short name or a six-digit ID after a reference cue."""
    aliases = {}
    names = {}
    for row in book.tables[MASTER]:
        key, name = row["Name"], row["DisplayName"]
        names[key] = name
        for alias in (name, name.rsplit("·", 1)[-1]):
            if label := _compact(alias):
                aliases.setdefault(label, set()).add(key)

    selected, issues = {}, []
    for clause in map(_compact, _CLAUSE.split(prompt)):
        for match in _REFERENCE.finditer(clause):
            tail = clause[match.end():]
            comparison = match[1] in ("跟", "和", "像")
            if comparison and not re.search("一样|相同|那样|类似|一致", tail):
                continue
            number = re.match(r"1[0-9]{5}(?![0-9])", tail)
            if number:
                ids = {number[0]} if number[0] in names else set()
            else:
                exact = max((s for s in aliases if tail.startswith(s)), key=len, default="")
                ids = aliases.get(exact, set())
            if len(ids) != 1:
                if ids:
                    issues.append(f"参考对象「{exact}」重名，请用编号指定（{'、'.join(sorted(ids))}）。")
                elif number or (match[1] in ("参考", "参照", "模仿", "仿照", "照着") and
                                ("的" in tail or _WALK.search(tail))):
                    issues.append("未找到明确的参考对象，请在「参考」后填写已发布 NPC 的编号或名称。")
                continue
            key, = ids
            if key in selected:
                continue
            unit = book.unit(key)
            # No identity rows, actor references, private ownership or unrelated NPCs.
            selected[key] = dict(npcId=key, displayName=names[key], schedule=unit.draft["schedule"],
                                 reactionIds=[k for k in unit.order if k not in unit.paused])
    return list(selected.values()), list(dict.fromkeys(issues))


def _activities(schedule):
    for block in schedule:
        yield block
        yield from block.get("alternatives", [])


def check_walk(prompt, draft, examples, issues):
    """An explicit walk on the town route can use the existing looping program.

    Only the reviewable AI draft may be adjusted. Never infer intent for manual edits,
    fixed destinations, unresolved references or nonstandard ability programs.
    """
    if not _WALK.search(prompt) or _EXPLICIT_MOVE.search(prompt) or issues:
        return []
    if re.search(r"(?:取消|删除|去掉|不再|不要|保留|保持).{0,6}(?:散步|闲逛)|(?:散步|闲逛).{0,4}(?:不变|不动)", prompt):
        return []
    walk = "World.WalkPoint.Town"
    patrol = "Ability.Patrol"
    if examples and not any(a["requiredAbility"] == patrol and a["targetObject"] == walk
                            for ref in examples for a in _activities(ref["schedule"])):
        return []
    program = next((r["Steps"] for r in ABILITY_ROWS if r["AbilityTag"]["TagName"] == patrol), [])
    if not program or program[0]["Op"] != "PatrolPoint" or not any(s["Op"] == "Loop" for s in program):
        return ["当前巡逻能力未配置循环选点，请检查散步动作。"]
    activities = list(_activities(draft["schedule"]))
    moves = [a for a in activities if a["targetObject"] == walk and a["requiredAbility"] == "Ability.Move"
             and _WALK.search(a["activityLabel"])]
    if not moves:
        if examples and not any(a["requiredAbility"] == patrol and a["targetObject"] == walk for a in activities):
            return ["参考角色使用 Ability.Patrol 循环经过小镇散步点，当前日程缺少这项配置，请核对。"]
        return []
    if (len(moves) != 1 or moves[0]["targetBinding"] or moves[0]["useOwnerFilter"]
            or _EXPLICIT_MOVE.search(moves[0]["activityLabel"]) or "不新增能力" in prompt):
        return ["草稿中的散步使用 Ability.Move，只会前往一个点。多点散步需使用 Ability.Patrol 并自动匹配。"]
    added = patrol in SPECIAL and patrol not in draft["specialAbilities"]
    if added:
        draft["specialAbilities"].append(patrol)
    elif patrol not in SPECIAL and patrol not in COMMON:
        return ["缺少可用的 Ability.Patrol，请核对散步动作。"]
    moves[0]["requiredAbility"] = patrol
    note = "已在草稿中勾选巡逻能力。" if added else ""
    return [f"已修正草稿「{moves[0]['activityLabel']}」的单点移动（Ability.Move），改用 Ability.Patrol 循环经过小镇散步点。" + note]
