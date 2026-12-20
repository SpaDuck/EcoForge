"""Town v4. Structured Outputs use plain tag names, UE tables use reflected structs."""
import json
from enum import StrEnum
from pathlib import Path
from typing import Annotated, Literal

from .grants import upgrade_identity
from pydantic import model_validator, Field, StrictBool, StrictFloat, StrictInt

from v3.contracts import Contract, Report as BaseReport, TableManifest

from .definitions import SCOPES, VISUALS, DEFAULT_VISUAL, ability_catalog, load_rows

ROOT = Path(__file__).resolve().parents[1]
ACTIVE = ROOT / "output" / "town_active"
SEED = ROOT / "golden" / "town_seed.json"
SLOT = "/Game/EcoForge/DataTown/SlotA"
NPC_PATTERN = r"^1[0-9]{5}$"
SLOT_PATTERN = r"^/Game/(?:[A-Za-z0-9_]+/)*[A-Za-z0-9_]+$"
TAGS = json.loads((ROOT / "town_tags.json").read_text(encoding="utf-8"))
ABILITY_ROWS = load_rows("DT_AbilityDefinitions")
COMMON, SPECIAL = ability_catalog(ABILITY_ROWS, TAGS["state_tags"])
ABILITIES = COMMON + SPECIAL
PASSIVE = [r["AbilityTag"]["TagName"] for r in ABILITY_ROWS if r.get("bPassive")]
ACTIONS = [tag for tag in ABILITIES if tag not in PASSIVE]
PARAMETERS = {r["AbilityTag"]["TagName"]: r["GrantParameters"] for r in ABILITY_ROWS if r.get("GrantParameters")}
OBJECTS = TAGS["object_tags"]


def needs_schedule_object(steps):
    """Mirror FTownProgram::NeedsObject. Native and source-dependent actions keep their target."""
    selected = False
    for step in steps:
        op = step["Op"]
        if op in {"UseTarget", "GetBinding", "NextGuest", "PatrolPoint", "Serve"}:
            return True
        if not selected and op in {
            "MoveTo", "FaceTarget", "AttackOnce", "StunTarget", "RememberTarget",
            "FollowTarget", "MoveAway", "WithinDistance", "HasTarget", "CanSeeTarget",
            "IsHostile", "TargetHasState", "TargetActivity", "TargetAbility", "TargetInArea",
            "WaitForTargetActivity", "WaitForTargetNear", "WaitForTargetArea", "IsVacant", "CanInteract",
            "OwnsSlot", "ReserveObject", "Interact", "SetDoor", "WaitForVacancy",
        }:
            return True
        selected |= op in {"FindObject", "FindNPC", "FindVisibleNPC", "FindLocalNPC", "FindEnemy", "FindPlayer"}
    return not steps


NPC_QUERIES = {
    r["AbilityTag"]["TagName"]: next((s["Arg"] for s in r["Steps"]
                                    if s["Op"] in {"FindNPC", "FindLocalNPC", "FindVisibleNPC"}), "")
    for r in ABILITY_ROWS if not needs_schedule_object(r["Steps"])
}
OWNERS = TAGS["owner_tags"]


class NPCFaction(StrEnum):
    Town = "Town"
    Bandit = "Bandit"


class NPCReactionTrigger(StrEnum):
    TownUnderAttack = "TownUnderAttack"
    BanditRaidActive = "BanditRaidActive"
    ObjectVacant = "ObjectVacant"
    GuestNeedsService = "GuestNeedsService"
    DoorNeedsOpen = "DoorNeedsOpen"
    DoorNeedsClose = "DoorNeedsClose"
    EnemyInSight = "EnemyInSight"
    Raining = "Raining"
    Storm = "Storm"
    ClearWeather = "ClearWeather"


TRIGGER_LABELS = {
    "TownUnderAttack": "小镇遭受袭击", "BanditRaidActive": "强盗进攻中",
    "ObjectVacant": "工位可用", "GuestNeedsService": "顾客等待服务",
    "DoorNeedsOpen": "需要开门", "DoorNeedsClose": "需要关门",
    "EnemyInSight": "看见敌人", "Raining": "下雨或暴雨", "Storm": "暴雨", "ClearWeather": "晴天",
}
# Each predicate takes zero or one typed value. No free-form expressions.
CONDITIONS = {
    "Always": ("不限", []),
    "InArea": ("位于区域", TAGS["area_tags"]), "OutsideArea": ("不在区域", TAGS["area_tags"]),
    "HasState": ("有状态", TAGS["state_tags"]), "NoState": ("没有状态", TAGS["state_tags"]),
    "HasAbility": ("已拥有能力", ABILITIES), "LacksAbility": ("未拥有能力", ABILITIES),
    "CanUseAbility": ("能力可用", ABILITIES), "CannotUseAbility": ("能力受限或缺失", ABILITIES),
    "EnemyVisible": ("看见敌人", []), "NoEnemyVisible": ("未看见敌人", []),
    "Raining": ("下雨或暴雨", []), "Dry": ("晴天", []),
    "UnderAttack": ("袭击中", []), "Safe": ("无袭击", []),
}
ExtraConditionType = Literal[*CONDITIONS]
ConditionArgument = Literal["", *TAGS["area_tags"], *TAGS["state_tags"], *ABILITIES]


Display = Annotated[str, Field(min_length=1, max_length=32, pattern=r"\S")]
Label = Annotated[str, Field(min_length=1, max_length=24, pattern=r"\S")]
Dialogue = Annotated[str, Field(max_length=48)]
Speed = Annotated[StrictFloat, Field(ge=150, le=700)]
Sense = Annotated[StrictFloat, Field(ge=400, le=3000)]
Channel = Annotated[StrictFloat, Field(ge=0, le=1)]
Minute = Annotated[StrictInt, Field(ge=0, le=1440)]
Start = Annotated[StrictInt, Field(ge=0, le=1439)]
MasterId = Annotated[str, Field(pattern=NPC_PATTERN)]
IdentityId = Annotated[str, Field(pattern=r"^2[0-9]{5}$")]
ScheduleId = Annotated[str, Field(pattern=r"^3[0-9]{5}$")]
ReactionId = Annotated[str, Field(pattern=r"^4[0-9]{5}$")]


class FGameplayTag(Contract):
    # UE 5.5.4 DataTableJSON.cpp: both struct properties and array elements call
    # ReadStruct. GameplayTagContainer.h reflects FName TagName. Empty = {"TagName": ""}.
    TagName: str


class FLinearColor(Contract):
    R: Channel
    G: Channel
    B: Channel
    A: Channel


class ReactionBinding(Contract):
    ReactionId: ReactionId
    bEnabled: StrictBool


class DT_NPCMaster(Contract):
    Name: MasterId
    DisplayName: Display
    IdentityRowId: IdentityId
    ScheduleRowIds: list[ScheduleId]
    ReactionRowIds: list[ReactionId]
    IdentityTable: str
    BaseScheduleTable: str
    ReactionLibraryTable: str
    Reactions: list[ReactionBinding]


class GrantValue(Contract):
    Key: str
    Value: str


class AbilityGrant(FGameplayTag):
    Parameters: list[GrantValue] = Field(default_factory=list)


class DT_NPCIdentities(Contract):
    _upgrade = model_validator(mode="before")(upgrade_identity)
    Name: IdentityId
    DisplayName: Display
    Occupation: Label
    Faction: NPCFaction
    BaseMoveSpeed: Speed
    SenseRadius: Sense
    VisualColor: FLinearColor
    VisualPreset: Literal[*VISUALS] = DEFAULT_VISUAL  # v4 snapshots predating presets omit the field
    OwnerTag: FGameplayTag
    GrantedAbilities: list[AbilityGrant]


TargetScopeValue = Literal[*SCOPES]
WeightValue = Annotated[StrictInt, Field(ge=1, le=2147483647)]


class ScheduleActivity(Contract):
    Weight: WeightValue = 1
    RequiredAbilityTag: FGameplayTag
    TargetObjectTag: FGameplayTag
    bUseOwnerFilter: StrictBool
    ActivityLabel: Label
    TargetScope: TargetScopeValue = "Inherit"
    TargetBinding: str = Field(default="", max_length=64, pattern=r"^[\w.-]*$")


class DT_NPCSchedules(ScheduleActivity):
    Name: ScheduleId
    NPCId: MasterId
    StartMinute: Start
    EndMinute: Annotated[StrictInt, Field(ge=1, le=1440)]
    Alternatives: list[ScheduleActivity] = Field(default_factory=list)
    bContinuesPreviousDay: StrictBool = False
    bOncePerSlot: StrictBool = False
    bStartNextOnSuccess: StrictBool = False


class DT_NPCReactions(Contract):
    Name: ReactionId
    DisplayName: Display
    TriggerType: NPCReactionTrigger
    ExtraCondition: ExtraConditionType = "Always"
    ExtraValue: str = "None"
    ConditionObjectTag: FGameplayTag
    TimeWindowStart: Minute
    TimeWindowEnd: Minute
    RequiredAbilityTag: FGameplayTag
    TargetObjectTag: FGameplayTag
    bUseOwnerFilter: StrictBool
    TargetScope: TargetScopeValue = "Inherit"
    TargetBinding: str = Field(default="", max_length=64, pattern=r"^[\w.-]*$")
    ActionLabel: Label
    DialogueText: Dialogue


MASTER, IDENTITIES = "DT_NPCMaster", "DT_NPCIdentities"
SCHEDULE, REACTIONS = "DT_NPCSchedules", "DT_NPCReactions"
SEGMENTS = {MASTER: 1, IDENTITIES: 2, SCHEDULE: 3, REACTIONS: 4}
TABLES = {
    MASTER: (DT_NPCMaster, "FNPCMasterRow"),
    IDENTITIES: (DT_NPCIdentities, "FNPCIdentityRow"),
    SCHEDULE: (DT_NPCSchedules, "FNPCScheduleRow"),
    REACTIONS: (DT_NPCReactions, "FNPCReactionRow"),
}
REFERENCES = {"IdentityTable": IDENTITIES, "BaseScheduleTable": SCHEDULE,
              "ReactionLibraryTable": REACTIONS}


class ActivityDraft(Contract):
    weight: WeightValue = 1
    requiredAbility: Literal[*ACTIONS]
    targetObject: Literal["", *OBJECTS]
    useOwnerFilter: StrictBool
    activityLabel: Label
    targetScope: TargetScopeValue = "Inherit"
    targetBinding: str = Field(default="", max_length=64, pattern=r"^[\w.-]*$")


class ScheduleDraft(ActivityDraft):
    start: Start
    end: Minute
    oncePerSlot: StrictBool = False
    startNextOnSuccess: StrictBool = False
    alternatives: list[ActivityDraft] = Field(default_factory=list)


class ReactionDraft(Contract):
    reactionId: ReactionId
    displayName: Display
    triggerType: NPCReactionTrigger
    extraCondition: ExtraConditionType = "Always"
    extraValue: ConditionArgument = ""
    conditionObjectTag: Literal["", *OBJECTS]
    timeWindowStart: Minute
    timeWindowEnd: Minute
    requiredAbility: Literal[*ACTIONS]
    targetObject: Literal["", *OBJECTS]
    useOwnerFilter: StrictBool
    targetScope: TargetScopeValue = "Inherit"
    targetBinding: str = Field(default="", max_length=64, pattern=r"^[\w.-]*$")
    actionLabel: Label
    dialogueText: Dialogue


class GrantParameterDraft(Contract):
    ability: Literal[*SPECIAL]
    key: str
    value: str


class IdentityDraft(Contract):
    displayName: Display
    occupation: Label
    faction: NPCFaction
    baseMoveSpeed: Speed
    senseRadius: Sense
    visualPreset: Literal[*VISUALS]
    visualColorHex: str = Field(pattern=r"^#[0-9a-fA-F]{6}$")
    ownerTag: Literal["", *OWNERS]
    specialAbilities: list[Literal[*SPECIAL]]
    abilityParameters: list[GrantParameterDraft] = Field(default_factory=list)


class ScheduleRepair(Contract):
    schedule: list[ScheduleDraft]


class ReactionsRepair(Contract):
    reactionIds: list[ReactionId]
    customReactions: list[ReactionDraft]


class TownNPCSemanticDraft(IdentityDraft, ScheduleRepair, ReactionsRepair):
    pass


REPAIRS = {"identity": IdentityDraft, "schedule": ScheduleRepair, "reactions": ReactionsRepair}


def strict_schema(model):
    schema = model.model_json_schema()
    for item in (schema, *schema.get("$defs", {}).values()):
        if "properties" in item:
            for field in item["properties"].values():
                field.pop("default", None)
            item["required"] = list(item["properties"])
    return schema


def build_town_draft_json_schema():
    return strict_schema(TownNPCSemanticDraft)


def build_town_repair_schema(domain: str):
    if domain not in REPAIRS:
        raise ValueError(f"Unknown repair domain {domain}")
    return strict_schema(REPAIRS[domain])


class TownRequest(Contract):
    faction: NPCFaction | None = None
    npcId: str = Field(pattern=NPC_PATTERN)
    request: str = Field(min_length=1, pattern=r"\S")


class SeedNPC(Contract):
    npcId: str = Field(pattern=NPC_PATTERN)
    draft: TownNPCSemanticDraft


class TownSeed(Contract):
    reactions: list[ReactionDraft]
    npcs: list[SeedNPC]


class TownManifest(Contract):
    schema_version: Literal["4.0"]
    slot_root: str = Field(pattern=SLOT_PATTERN)
    tables: dict[str, TableManifest]
    npcs: list[MasterId]


class Report(BaseReport):
    @property
    def warnings(self):
        return [i for i in self.issues if i.severity == "warning"]
