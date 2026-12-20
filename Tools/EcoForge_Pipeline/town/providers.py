"""Town prompts over the existing v3 transports. One operation = one model call."""
from copy import deepcopy

from v3.providers import (
    CodexCLIProvider as CodexTransport, OpenAICompatibleProvider as OpenAITransport,
    check_codex_health,
)
from . import studio_skill
from .contracts import (
    ABILITY_ROWS, COMMON, SPECIAL, PASSIVE, PARAMETERS, NPC_QUERIES, CONDITIONS, NPCReactionTrigger, REPAIRS, SEED, TownSeed, build_town_draft_json_schema, build_town_repair_schema,
)

DEFAULT_SCOPES = {r["AbilityTag"]["TagName"]: r.get("DefaultTargetScope", "Inherit") for r in ABILITY_ROWS}

RULES = (
    "日程、候选和反应的targetScope通常选Inherit，沿用能力默认。绑定具体物件时必须Inherit。"
    "能力本身为Inherit时，服务、管门、柜台、炉子和工位按所属店铺，顾客找座和散步按所属城镇，其他不限。"
    "明确要求时才覆盖，HomeTown所属城镇，HomePlace出生工作场所，CurrentPlace当前所在店铺，Automatic全图不限。"
    "所属关系由Spawner铺设位置决定，不写场所ID。"

    "按策划请求生成单个NPC。编号由本地分配，不输出行键，指定阵营时遵循faction。时间用整数分钟，日程左闭右开，"
    "允许跨午夜，起止不能相等，完整覆盖0..1440不重不漏。全天用0..1440。"
    "时段上填写oncePerSlot与startNextOnSuccess，按共用日程规则选择，两项均不得写在alternatives内。"
    "nativeAbilities列出原生能力，nativeCpp是只读实现依据。programs列出组合能力。两者都可以调用，区分执行方式。"
    "npcQueries列出无需指定交互物的能力，值为查找的NPC编号或空字符串。日程或反应使用这些能力时targetObject和targetBinding填空字符串、useOwnerFilter=false、targetScope=Inherit。其他能力必须填目标类型。物件触发条件仍须单独填conditionObjectTag。"
    "同一时段按概率任选一项时只生成一个时段。首项直接写在该时段，其他项写入alternatives数组，各项weight为正整数相对权重。"
    "例如七成闲逛三成喝酒，首项闲逛weight=7，alternatives中喝酒weight=3。无随机需求时weight=1、alternatives=[]。"
    "每个实例每个游戏日每时段选一次，不支持同时执行或按条件切概率。所有候选都需要能力和正确的目标绑定。"
    "visualPreset 从枚举选择模型，编辑现有角色时如未要求更换外观请保留原预设。外观不提供能力或阵营。"
    "通用能力自动授予，日程和反应所需的其他能力必须列入specialAbilities。"
    "Ability.Move仅前往单个目标，到达后停留。默认散步、闲逛、溜达要在多个散步点循环行走，"
    "使用Ability.Patrol配World.WalkPoint.Town，targetBinding为空、useOwnerFilter=false。"
    "守卫巡逻则用Ability.Patrol配World.PatrolPoint.Town。明确要求只走到某一点时才用单点移动。"
    "主活动与alternatives中的候选活动遵守同样的能力规则。"
    "日程及反应targetBinding是Spawner逻辑绑定名，绝不写GUID、地图路径、类型标签或Actor。自动匹配用空字符串和useOwnerFilter=false。"
    "家庭或组织的共享设施可用空字符串和useOwnerFilter=true，要求ownerTag非空。私人设施使用稳定绑定名和useOwnerFilter=false，无需归属标签。"
    "回家睡觉使用Interact.Bed和HomeBed，与回屋避险共用。多个活动共用同一物件时用相同绑定名和类型，不同物件用不同名。"
    "保留已有绑定名，改时段或活动名称不更换绑定。巡逻路线和直接使用触发物的反应不指定绑定。reactionIds按优先级从高到低，不重复。"
    "优先引用已有反应，自定义反应使用未占用的4开头六位数字字符串并列入customReactions，没有则[]。"
    "对象空闲、待服务、开关门要求conditionObjectTag。同条件可按优先级配置不同能力或目标作为后备，避免重复相同动作。"
    "passiveAbilities为被动能力，只能授予，不得作为日程、候选或反应的requiredAbility。"
    "按grantParameters为选中的specialAbilities逐一填写abilityParameters数组。每项为ability、key、value三个字符串，"
    "每个声明的Key恰好一项。布尔填true或false，数字用十进制文本，枚举和GameplayTag只选Options。无参数返回[]。"
    "faction是真实阵营。需要伪装才授予Ability.Disguise，同时提供TargetFaction。己方认得同伴，伪装方也视其为友方。"
    "伪装不改变本人对外判断、能力、日程或事件归属，不能自动识破或临时解除。保持原伪装除非明确要求修改。"
    "镇民不能挂BanditRaidActive，强盗不能挂TownUnderAttack。"
    "例如潜入小镇的强盗探子选Bandit并授予Ability.Disguise，填写ability=Ability.Disguise、key=TargetFaction、value=Town。遇袭镇内继续日程、镇外才回营时只加一条全天BanditRaidActive，"
    "extraCondition=OutsideArea，extraValue=Area.Town，移动至World.Camp.Bandit，不能用日程时段推测位置。"
    "性格落实为日程权重、反应选择和优先级。例如勇敢者先迎战再避险，谨慎者可优先避险。已知能力限制由执行前检查自动处理。"
    "一条反应只允许一个triggerType、时间窗和一个可选extraCondition。附加条件与触发器同时满足才执行。"
    "extraCondition=Always不限，extraValue为空串。InArea或OutsideArea用Area.Town等区域标签，室外用OutsideArea + Area.Indoor。"
    "HasState和NoState使用状态标签，能力判断使用能力标签，无参数的附加条件用空串。Raining包含暴雨。"
    "区域按角色真实位置持续复查，地图需铺设对应区域。没有事件开始时的位置快照。不要用时间代替位置。"
    "缺少公共反应时用customReactions创建已注册条件和能力的组合。只生成数据，不写代码或替策划铺设。"
    "附加条件与参数范围：" + str({k: v[1] for k, v in CONDITIONS.items()})
)


def read_seed():
    return TownSeed.model_validate_json(SEED.read_bytes())


class TownPrompts:
    def propose(self, req, constraints, schema):
        return self._request(dict(**req, defaultTargetScopes=DEFAULT_SCOPES, commonAbilities=COMMON, passiveAbilities=PASSIVE, grantParameters=PARAMETERS, specialAbilities=SPECIAL,
                                  npcQueries=NPC_QUERIES, programs={r["AbilityTag"]["TagName"]: r["Steps"] for r in ABILITY_ROWS if r["Steps"]},
                                  triggers=[t.value for t in NPCReactionTrigger],
                                  **studio_skill.npc_author_context(req),
                                  constraints=constraints + studio_skill.instructions(examples=True)), schema)

    def generate(self, req):
        return self._request(dict(**req, npcQueries=NPC_QUERIES, defaultTargetScopes=DEFAULT_SCOPES, commonAbilities=COMMON, passiveAbilities=PASSIVE, grantParameters=PARAMETERS,
                                  **studio_skill.npc_author_context(req), constraints=RULES + studio_skill.instructions(examples=True)),
                             build_town_draft_json_schema())

    def repair(self, domain, fragment, errors):
        data = dict(domain=domain, fragment=fragment, errors=errors, npcQueries=NPC_QUERIES, commonAbilities=COMMON, passiveAbilities=PASSIVE, grantParameters=PARAMETERS,
                    **studio_skill.npc_author_context({}),
                    constraints=RULES + studio_skill.instructions() + "\n只修复指定领域，保持无关字段和原意不变。")
        return self._request(data, build_town_repair_schema(domain))


class CodexCLIProvider(TownPrompts, CodexTransport):
    """Reuse exec, ephemeral schema/output files, stdin and the 90s timeout."""


class ReadOnlyStudioCodex(CodexCLIProvider):
    """Each invocation runs in its own ephemeral directory with no tools."""
    cli_restrictions = ("--disable", "shell_tool", "--disable", "unified_exec", "--disable", "apps",
                        "--disable", "plugins", "--disable", "multi_agent",
                        "-c", 'approval_policy="never"', "-c", 'web_search="disabled"')


class OpenAICompatibleProvider(TownPrompts, OpenAITransport):
    """Reuse strict JSON Schema, max_retries=0 and .env configuration."""


class MockTownProvider:
    """Offline fixtures by NPC role, with optional reproducible faults."""
    def __init__(self, fault=None):
        if fault not in (None, "ability", "schedule"):
            raise ValueError("Unknown fault")
        self.fault = fault
        self.source = "fault_injected" if fault else "mock"

    def generate(self, req):
        npc_id = req["npcId"]
        seeds = read_seed().npcs
        fallback = "100008" if req.get("faction") == "Bandit" else "100003"
        templates = {n.npcId: n for n in seeds}
        seed = templates.get(npc_id, templates[fallback])
        self.original = seed.draft.model_dump(mode="json")
        draft = deepcopy(self.original)
        if self.fault == "ability":
            if "Ability.Combat" in draft["specialAbilities"]:
                draft["reactionIds"].append("400007")
            else:
                draft["reactionIds"] = ["400002"]
        elif self.fault == "schedule":
            first = draft["schedule"][0]
            if len(draft["schedule"]) == 1:
                draft["schedule"].append(dict(first, start=719))
                first["end"] = 720
            else:
                first["end"] += 1
        return draft

    def repair(self, domain, fragment, errors):
        return {key: self.original[key] for key in REPAIRS[domain].model_fields}
