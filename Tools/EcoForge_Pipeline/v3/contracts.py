"""Strict model boundary, separate from UE import metadata."""
from ctypes import c_float
from enum import StrEnum
from pathlib import Path
from typing import Annotated, Any, Literal

from pydantic import (
    BaseModel, ConfigDict, Field, StrictBool, StrictFloat, StrictInt, create_model,
)

ROOT = Path(__file__).resolve().parents[1]
SEED = ROOT / "golden" / "camp_v3_seed.json"
SLOT = "/Game/EcoForge/DataV3/SlotA"
ENTITY_PATTERN = r"^ECO_[A-Z0-9]+_(HERB|PRED|NPC)_[0-9]{3}$"
ROLE_CODES = {"HERB": "Herbivore", "PRED": "Predator", "NPC": "CampNPC"}
MASTER, IDENTITIES, SCHEDULE = "DT_EcoEntityMaster", "DT_EcoIdentities", "DT_EcoBaseSchedules"


def ue_float(value: float) -> float:
    """UE float columns have binary32 precision even when the source JSON has more."""
    return c_float(value).value


class SpeciesRole(StrEnum):
    Herbivore = "Herbivore"
    Predator = "Predator"
    CampNPC = "CampNPC"


class BehaviorState(StrEnum):
    Idle = "Idle"
    Rest = "Rest"
    Forage = "Forage"
    Work = "Work"
    Eat = "Eat"
    Patrol = "Patrol"
    SeekShelter = "SeekShelter"
    Flee = "Flee"
    Alert = "Alert"
    Hunt = "Hunt"
    Greet = "Greet"


class WeatherType(StrEnum):
    Sunny = "Sunny"
    Rainy = "Rainy"
    Stormy = "Stormy"


class TimeGate(StrEnum):
    Any = "Any"
    Day = "Day"
    Dusk = "Dusk"
    Night = "Night"


class PerceptionStimulus(StrEnum):
    PredatorNear = "PredatorNear"
    PlayerNear = "PlayerNear"
    PreyNear = "PreyNear"


class DomainKey(StrEnum):
    Danger = "Danger"
    Weather = "Weather"
    Social = "Social"


class Contract(BaseModel):
    model_config = ConfigDict(extra="forbid", allow_inf_nan=False)


Name32 = Annotated[str, Field(min_length=1, max_length=32)]
Label = Annotated[str, Field(min_length=1, max_length=24)]
Speed = Annotated[StrictFloat, Field(ge=120, le=800)]
Sense = Annotated[StrictFloat, Field(ge=300, le=3000)]
Affinity = Annotated[StrictInt, Field(ge=0, le=100)]
Start = Annotated[StrictInt, Field(ge=0, le=1439)]
End = Annotated[StrictInt, Field(ge=0, le=1440)]
Int32 = Annotated[StrictInt, Field(ge=-(2**31), lt=2**31)]


class EntityRequest(Contract):
    entityId: str = Field(pattern=ENTITY_PATTERN)
    role: SpeciesRole
    slots: list[DomainKey]
    request: str = ""
    allowedBaseActions: list[BehaviorState] | None = None


class Identity(Contract):
    displayName: Name32
    occupation: Label
    baseMoveSpeed: Speed
    senseRadius: Sense
    initialAffinity: Affinity
    homeLocationId: str
    workLocationId: str


class Schedule(Contract):
    start: Start
    end: End
    action: BehaviorState
    locationId: str
    activityLabel: Label


class Danger(Contract):
    stimulus: PerceptionStimulus
    timeGate: TimeGate
    triggerRadius: StrictFloat
    safeRadius: StrictFloat
    action: BehaviorState


class Weather(Contract):
    weather: WeatherType
    minHumidity: StrictFloat


class Social(Contract):
    minAffinity: Int32
    maxAffinityExclusive: Int32
    interactRadius: StrictFloat
    dialogue: str


class EntitySemanticDraft(Contract):
    identity: Identity
    schedule: list[Schedule]
    danger: list[Danger]
    weather: list[Weather]
    social: list[Social]


def build_draft_json_schema() -> dict:
    return EntitySemanticDraft.model_json_schema()


def repair_model(domain: str) -> type[Contract]:
    key = domain.lower()
    if key == "identity" or key not in EntitySemanticDraft.model_fields:
        raise ValueError(f"Unsupported repair domain {domain}")
    annotation = EntitySemanticDraft.model_fields[key].annotation
    return create_model(f"Repair{key.title()}", __base__=Contract, **{key: (annotation, ...)})


def build_domain_repair_schema(domain: str) -> dict:
    return repair_model(domain).model_json_schema()


class BehaviorTableSlot(Contract):
    BehaviorTable: str
    bEnabled: StrictBool


class DT_EcoEntityMaster(Contract):
    Name: str
    IdentityTable: str
    BaseScheduleTable: str
    AdvancedBehaviorTables: list[BehaviorTableSlot]


class DT_EcoIdentities(Contract):
    Name: str
    DisplayName: Name32
    Occupation: Label
    Role: SpeciesRole
    BaseMoveSpeed: Speed
    SenseRadius: Sense
    InitialAffinity: Affinity
    HomeLocationId: str
    WorkLocationId: str


class DT_EcoBaseSchedules(Contract):
    Name: str
    EntityId: str
    StartMinute: Start
    EndMinute: End
    ActionState: BehaviorState
    LocationId: str
    ActivityLabel: Label


class BehaviorRow(Contract):
    Name: str
    EntityId: str
    SubPriority: Int32


class DT_Adv_Danger(BehaviorRow):
    Stimulus: PerceptionStimulus
    TimeGate: TimeGate
    TriggerRadius: StrictFloat
    SafeRadius: StrictFloat
    ActionState: BehaviorState


class DT_Adv_Weather(BehaviorRow):
    RequiredWeather: WeatherType
    MinHumidity: StrictFloat
    ActionState: Literal["SeekShelter"]


class DT_Adv_Social(BehaviorRow):
    MinAffinity: Int32
    MaxAffinityExclusive: Int32
    InteractRadius: StrictFloat
    DialogueText: str


class TableManifest(Contract):
    file: str
    ue_path: str
    row_struct: str
    row_count: Annotated[StrictInt, Field(ge=0)]
    present: StrictBool
    sha256: str | None


class V3BundleManifest(Contract):
    schema_version: Literal["3.0"]
    batch_id: str = Field(min_length=1)
    slot_root: str = Field(pattern=r"^/Game/(?:[A-Za-z0-9_]+/)*[A-Za-z0-9_]+$")
    tables: dict[str, TableManifest]
    entities: list[str]


class ValidationIssue(Contract):
    severity: Literal["error", "warning"] = "error"
    stage: str
    domain: str
    code: str
    path: str
    message: str
    actual: Any = None
    expected: Any = None


class Report(Contract):
    issues: list[ValidationIssue] = Field(default_factory=list)
    witnesses: dict[str, dict] = Field(default_factory=dict)

    @property
    def errors(self):
        return [i for i in self.issues if i.severity == "error"]

    @property
    def valid(self):
        return not self.errors

    def add(self, domain, code, path, actual, expected, *, stage="semantic",
            severity="error", message=None):
        self.issues.append(ValidationIssue(
            severity=severity, stage=stage, domain=domain, code=code, path=path,
            message=message or f"{path} 应满足 {expected}", actual=actual, expected=expected,
        ))

    def extend(self, other):
        self.issues.extend(other.issues)
        self.witnesses.update(other.witnesses)
