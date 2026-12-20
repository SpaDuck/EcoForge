"""Editor-only model feedback. None of these fields belong in the four game tables."""
import re
from typing import Annotated, Literal

from pydantic import Field

from v3.contracts import Contract
from .contracts import TownNPCSemanticDraft, strict_schema
from .providers import RULES
from .studio_dialogue import REVISE


Line = Annotated[str, Field(min_length=1, max_length=180, pattern=r"\S")]


class MissingAbility(Contract):
    name: str = Field(min_length=1, max_length=32, pattern=r"\S")
    requirement: Line


class Reply(Contract):
    status: Literal["full", "partial", "unsupported"]
    satisfied: list[Line]
    gaps: list[Line]
    alternatives: list[Line]
    # Required by strict_schema for new model responses. Older replies have no handoff.
    missingAbilities: list[MissingAbility] = Field(default_factory=list, max_length=4)


class Proposal(Contract):
    reply: Reply
    draft: TownNPCSemanticDraft | None


INSTRUCTIONS = RULES + (
    "referenceNPCs是策划点名的已发布角色的只读日程和已启用反应，按npcId、displayName识别。"
    "参考某项活动时查找对应主活动及alternatives，复用其执行能力、目标类型和匹配方式。"
    "保留当前人物自己的时段、权重、身份、绑定和其他反应，除非策划明确要求更改。"
    "如已提供参考，说明具体借鉴了什么。若referenceIssues提示未定位到对象，不得声称已参考，需说明缺口。"
    "同时向关卡策划用简洁中文逐条回复，satisfied写实际做到的行为和条件，gaps写未满足的原始要求及原因，"
    "alternatives写草稿实际采用的替代方案及其偏差，或说明如何修改需求。每组最多四条，不要重复或使用Markdown。"
    "full仅限全部需求能准确表达，gaps和alternatives为空。部分满足或有近似时必须用partial，明确说明取舍并提供完整可用草稿。"
    "核心需求无法表达、明确禁止必要的替代方式或要求矛盾时用unsupported，draft为null，不得用无关任务凑数。"
    "对partial和unsupported，从gaps提炼确实缺少的可执行能力，写入missingAbilities。"
    "先对照通用能力、专属能力及已有组合步骤。能靠授予已有能力或修改日程、反应、绑定解决的不要列。"
    "事件监听、触发条件、关卡铺设、缺少美术资源、配置错误和需求矛盾留在gaps，不当作能力。"
    "每项是能单独交给能力工作台评估的一项动作或有先后依赖的动作序列，独立能力拆开，最多四项。"
    "name写简短中文动宾名称，requirement用肯定句写清执行者、目标、动作顺序、时长等原始约束，"
    "脱离原文即可理解。不要复述整段人物需求、已满足项、替代方案或失败原因，不得编造参数或承诺可以实现。"
    "例如老铁匠回来后使其眩晕5秒再去喝酒，返回事件属于触发条件，能力需求可以是"
    "“对老铁匠施加持续5秒的眩晕，随后由施放者前往酒馆入座喝酒”。"
    "full或没有能力缺口时missingAbilities必须为[]。缺失能力仅供评估，不得填入draft。"
    "仅支持已列出的能力、触发器和附加条件，按优先级仲裁。"
    "可以使用区域条件持续判断位置，需要提示策划在关卡放置 Town Area。职业、活动名称和对白不会执行逻辑。"
    "有伪装时说明真实和伪装阵营。职业称谓不改变敌我关系。要求动态识破、暴露或解除伪装时需说明仅支持常驻伪装。"
    "实例绑定只声明需求，具体物件由关卡策划在 Spawner 上选择。涉及绑定时请提示需要选择哪些物件。"
    "如有现有配置，尽量保留未要求修改的部分。回复不要宣称已经导入、写入或实机验证。"
)


def filter_ability_requests(reply: Reply, prompt: str) -> list[MissingAbility]:
    """Never turn an echoed NPC prompt, a generic gap or a validation error into an ability."""
    if reply.status == "full" or not reply.gaps:
        return []
    original = "".join(prompt.split())
    unique = {}
    for item in reply.missingAbilities:
        name, requirement = item.name.strip(), item.requirement.strip()
        key = "".join(requirement.split())
        if original == key or (len(original) >= 20 and original in "".join((name + requirement).split())):
            continue
        unique.setdefault(key, MissingAbility(name=name, requirement=requirement))
    return list(unique.values())


class StudioProvider:
    """Request one response, then pass only its draft to the usual validation/repair path."""
    def __init__(self, provider, examples, issues, dialogue=None):
        self.dialogue = dialogue
        self.provider = provider
        self.source = provider.source
        self.reply = None
        self.examples = examples
        self.issues = issues

    def generate(self, request):
        context = dict(request, referenceNPCs=self.examples, referenceIssues=self.issues)
        rules = INSTRUCTIONS
        if self.dialogue and self.dialogue.turns:
            context.update(self.dialogue.author_context())
            if self.dialogue.basis:
                # The published NPC is not the edit base once we have a candidate.
                context.pop("currentNPC", None)
            rules += REVISE + "已有候选时从 basis.draft 修改。保留需继续使用的 customReactions 定义及其挂载，不只返回编号。"
        raw = self.provider.propose(context, rules, strict_schema(Proposal))
        # Parse the explanation separately. The pipeline normalizes temporary IDs before
        # validating draft fields and may repair one invalid domain.
        reply = Reply.model_validate(raw["reply"])
        reply.missingAbilities = filter_ability_requests(reply, request["request"])
        if self.dialogue:
            for text in self.dialogue.prior_text:
                reply.missingAbilities = filter_ability_requests(reply, text)
        if reply.status == "unsupported" or raw.get("draft") is None:
            reply.status = "unsupported"
            if not reply.gaps:
                reply.gaps.append("没有可用的配置，请调整需求后重试。")
            self.reply = reply
            raise ValueError("需求无法满足，未生成草稿。")
        if reply.status == "partial" and not reply.gaps:
            raise ValueError("AI 未说明哪些要求无法满足，请重新生成。")
        if not reply.satisfied and not reply.gaps:
            raise ValueError("AI 没有返回需求说明，请重新生成。")
        self.reply = reply
        return raw["draft"]

    def repair(self, domain, fragment, errors):
        return self.provider.repair(domain, fragment, errors)


def review(reply, prompt, unit, library, faction, repaired=False, notes=()):
    """Conservative checks on the *final* candidate. Don't infer true location from a clock."""
    draft = unit.draft
    checks = list(notes)
    if (re.search(r"(?:每(?:个)?时段|每日|每天)[^，。；\n]{0,14}只(?:执行|做|触发|运行)?一[次遍]", prompt)
            and not any(b.get("oncePerSlot") for b in draft["schedule"])):
        checks.append("日程仍按持续执行配置。请在对应时段勾选「每时段只执行一次」。")
    actual = draft["faction"]
    if actual != faction:
        checks.append(f"所选阵营为 {faction}，草稿却为 {actual}。请核对敌我关系。")
    cover = next((p["value"] for p in draft.get("abilityParameters", [])
                  if p["ability"] == "Ability.Disguise" and p["key"] == "TargetFaction"), "None")
    if re.search(r"识破|揭穿|暴露身份|潜伏期间|动态伪装|战斗时解除伪装", prompt):
        checks.append("当前仅支持常驻阵营伪装，不能随事件动态切换或识破身份。")
    if re.search(r"强盗(?:的)?(?:探子|卧底|间谍)", prompt) and actual != "Bandit":
        checks.append("强盗探子的真实阵营应为 Bandit，可授予阵营伪装并指定 Town。")
    if cover == "None" and re.search(r"探子|卧底|间谍|伪装成|假扮|双重身份", prompt):
        hostile = "强盗" if actual == "Town" else "镇民"
        checks.append(f"草稿阵营为 {actual}。{hostile}会将其视为敌人，职业名称不能改变敌我关系。")
    if re.search(r"(?:正在|不在|身处|位于|(?:如果|若|是否|当).{0,12}在)(?:小?镇[上内外]?|城[内外]|区域[内外])", prompt):
        # An unrelated weather or shop rule cannot satisfy a town-boundary raid request.
        raid = re.search(r"攻城|遇袭|强盗.{0,8}(?:攻击|进攻|袭击)", prompt)
        town = re.search(r"小镇|镇[上内外]|城[内外]", prompt)
        areas = [library[k] for k in unit.order if k not in unit.paused and
                 library[k].get("extraCondition") in {"InArea", "OutsideArea"}
                 and (not raid or library[k]["triggerType"] in {"TownUnderAttack", "BanditRaidActive"})
                 and (not town or library[k].get("extraValue") == "Area.Town")]
        if not areas:
            checks.append("没有启用实际所在区域判断。按日程推测位置时，迟到或中途被打断就可能选错行为。")
        for key in unit.order:
            row = library[key]
            if key not in unit.paused and row.get("extraCondition", "Always") == "Always" and row["triggerType"] in ("TownUnderAttack", "BanditRaidActive"):
                start, end = row["timeWindowStart"], row["timeWindowEnd"]
                checks.append(f"反应 {key} 依据攻城状态和 {start//60:02}:{start%60:02}–"
                              f"{end//60:02}:{end%60:02} 触发，目标为 {row['targetObject']}。")
    if re.search(r"随机|概率|几率|[0-9]%|[一二三四五六七八九]成", prompt) and not any(
            r.get("alternatives") for r in draft["schedule"]):
        checks.append("草稿里没有概率日程。请核对是否需要在同一时段添加候选活动。")
    if repaired:
        checks.append("已自动修复配置。下方预览是修复后的结果，请对照生成时的说明重新确认。")
    if unit.paused:
        checks.append("沿用原配置的停用状态，这些反应不会触发：" + "、".join(sorted(unit.paused)))
    if checks or reply.gaps or reply.alternatives:
        reply.status = "partial"
    return dict(**reply.model_dump(), checks=checks)
