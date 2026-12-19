"""UE 5.5.4 data contract and portable pipeline reports."""
from enum import StrEnum
from pathlib import Path
from typing import Annotated, Literal

from pydantic import BaseModel, ConfigDict, Field, StrictBool


class EcoSpeciesRole(StrEnum):
    Herbivore = "Herbivore"
    Predator = "Predator"
    CampNPC = "CampNPC"


class EcoWeatherType(StrEnum):
    Sunny = "Sunny"
    Rainy = "Rainy"
    Stormy = "Stormy"


class EcoTimeOfDay(StrEnum):
    Day = "Day"
    Dusk = "Dusk"
    Night = "Night"


class EcoVegetationState(StrEnum):
    Dormant = "Dormant"
    Sprouting = "Sprouting"
    Lush = "Lush"
    Withered = "Withered"


class EcoBehaviorState(StrEnum):
    Idle = "Idle"
    Forage = "Forage"
    SeekShelter = "SeekShelter"
    Flee = "Flee"
    Alert = "Alert"
    Hunt = "Hunt"
    Rest = "Rest"
    Greet = "Greet"
    Work = "Work"
    Eat = "Eat"
    Patrol = "Patrol"


# "None" is a C++ enumerator and a reserved Python keyword.
EcoPerceptionStimulus = StrEnum("EcoPerceptionStimulus", {
    key: key for key in ("None", "PlayerNear", "PredatorNear", "PreyNear", "BerryReady", "NoiseHeard")
})

Unit = Annotated[float, Field(strict=True, ge=0, le=1)]
NonEmpty = Annotated[str, Field(min_length=1)]
ID_PATTERN = r"^ECO_[A-Z0-9]+_(HERB|PRED|NPC)_[0-9]{3}$"
GENERATED = "/Game/EcoForge/Generated"


class Model(BaseModel):
    model_config = ConfigDict(extra="forbid", allow_inf_nan=False, revalidate_instances="always")

    def save(self, path: Path) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(self.model_dump_json(indent=2) + "\n", encoding="utf-8")


class EcoPersonalityProfile(Model):
    Timidity: Unit = 0.5
    Aggression: Unit = 0.5
    Curiosity: Unit = 0.5
    Sociability: Unit = 0.5
    NocturnalPreference: Unit = 0.5


class EcoReactionRule(Model):
    RuleId: NonEmpty
    Priority: int = Field(default=0, strict=True, ge=-(2**31), lt=2**31)
    bMatchWeather: StrictBool = False
    RequiredWeather: EcoWeatherType = EcoWeatherType.Sunny
    bMatchTime: StrictBool = False
    RequiredTime: EcoTimeOfDay = EcoTimeOfDay.Day
    bMatchStimulus: StrictBool = False
    RequiredStimulus: EcoPerceptionStimulus = EcoPerceptionStimulus["None"]
    MinHumidity: Unit = 0
    TargetState: EcoBehaviorState = EcoBehaviorState.Idle
    NextFallbackState: EcoBehaviorState = EcoBehaviorState.Idle
    DialogueKey: str = "None"


class EcoDialogueEntry(Model):
    DialogueKey: NonEmpty
    Text: NonEmpty
    VoiceId: NonEmpty = "zh-CN-XiaoxiaoNeural"
    AudioAsset: str = ""


class LinearColor(Model):
    R: float = 1.0
    G: float = 1.0
    B: float = 1.0
    A: float = 1.0


class EcoEntityConfig(Model):
    EntityId: str = Field(pattern=ID_PATTERN)
    DisplayName: NonEmpty
    Biome: str = Field(pattern="^[a-zA-Z0-9]+$")
    Role: EcoSpeciesRole
    Personality: EcoPersonalityProfile = Field(default_factory=EcoPersonalityProfile)
    BaseMoveSpeed: float = Field(default=300.0, strict=True, ge=120, le=800)
    SenseRadius: float = Field(default=1200.0, strict=True, ge=300, le=3000)
    PortraitTexture: str = ""
    BodyTintColor: LinearColor = Field(default_factory=LinearColor)
    Rules: list[EcoReactionRule] = Field(min_length=2)
    Dialogues: list[EcoDialogueEntry] = Field(default_factory=list)


class EntityBatch(Model):
    entities: list[EcoEntityConfig] = Field(min_length=1)


class ValidationIssue(Model):
    code: str
    path: str
    message: str


class ValidationResult(Model):
    issues: list[ValidationIssue] = Field(default_factory=list)

    @property
    def valid(self) -> bool:
        return not self.issues


class SelfCorrectionAttempt(Model):
    round: int
    passed: bool
    issues: list[ValidationIssue]
    feedback: str
    candidate: str


class AssetQAIssue(ValidationIssue):
    pass


class AssetQAReport(Model):
    passed: bool
    textures: int
    audio: int
    references: int
    issues: list[AssetQAIssue]


class AssetManifestEntry(Model):
    kind: Literal["Texture", "Audio"]
    entity_id: str
    dialogue_key: str = ""
    file: str
    ue_path: str
    provider: str
    fallback_reason: str = ""


class AssetManifest(Model):
    assets: list[AssetManifestEntry] = Field(default_factory=list)


class PipelineRunResult(Model):
    mode: Literal["mock", "api"]
    success: bool = False
    attempts: list[SelfCorrectionAttempt] = Field(default_factory=list)
    entities: list[EcoEntityConfig] = Field(default_factory=list)
    manifest: AssetManifest = Field(default_factory=AssetManifest)
    qa: AssetQAReport | None = None
    error: str = ""
