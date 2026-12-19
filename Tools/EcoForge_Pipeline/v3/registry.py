"""Per-domain policy and reversible semantic ↔ UE field mappings."""
from dataclasses import dataclass
from typing import Callable

from .contracts import (
    DT_Adv_Danger, DT_Adv_Social, DT_Adv_Weather, DT_EcoBaseSchedules,
    DT_EcoEntityMaster, DT_EcoIdentities, BehaviorRow, DomainKey, Report, ue_float,
)

DANGER_ACTIONS = {
    "Herbivore": {"PredatorNear": "Flee", "PlayerNear": "Flee"},
    "Predator": {"PreyNear": "Hunt"},
    "CampNPC": {"PredatorNear": "Alert"},
}


def validate_danger(rows, role, sense, report: Report):
    seen = set()
    for i, row in enumerate(rows):
        key = (row.stimulus, row.timeGate)
        path = f"danger[{i}]"
        if key in seen:
            report.add("danger", "DUPLICATE_DANGER", path, key, "unique stimulus + timeGate")
        seen.add(key)
        if DANGER_ACTIONS[role].get(row.stimulus) != row.action:
            report.add("danger", "DANGER_ACTION", path, [row.stimulus, row.action],
                       DANGER_ACTIONS[role])
        if ue_float(row.triggerRadius) <= 0:
            report.add("danger", "RADIUS_ORDER", path + ".triggerRadius", row.triggerRadius,
                       f">0 and <{row.safeRadius:g}")
        if ue_float(row.triggerRadius) >= ue_float(row.safeRadius) or row.safeRadius > sense:
            report.add("danger", "RADIUS_ORDER", path + ".safeRadius", row.safeRadius,
                       f">{row.triggerRadius:g} and <={sense:g}")


def validate_weather(rows, role, sense, report: Report):
    seen = set()
    for i, row in enumerate(rows):
        path = f"weather[{i}].weather"
        if row.weather not in ("Rainy", "Stormy"):
            report.add("weather", "WEATHER_TYPE", path, row.weather, ["Rainy", "Stormy"])
        if row.weather in seen:
            report.add("weather", "DUPLICATE_WEATHER", path, row.weather, "unique weather")
        seen.add(row.weather)
        if not 0 <= row.minHumidity <= 1:
            report.add("weather", "HUMIDITY", f"weather[{i}].minHumidity",
                       row.minHumidity, "[0,1]")


def validate_social(rows, role, sense, report: Report):
    upper = 0
    for i, row in sorted(enumerate(rows), key=lambda pair: pair[1].minAffinity):
        path = f"social[{i}]"
        a, b = row.minAffinity, row.maxAffinityExclusive
        if not 0 <= a < b <= 101:
            report.add("social", "AFFINITY_RANGE", path, [a, b], "0 <= min < maxExclusive <= 101")
        elif a < upper:
            report.add("social", "AFFINITY_OVERLAP", path + ".minAffinity", a, f">={upper}")
        upper = max(upper, b)
        if ue_float(row.interactRadius) <= 0 or row.interactRadius > sense:
            report.add("social", "INTERACT_RADIUS", path + ".interactRadius",
                       row.interactRadius, f">0 and <={sense:g}")
        if not 1 <= len(row.dialogue.strip()) <= 40:
            report.add("social", "DIALOGUE", path + ".dialogue", row.dialogue, "1..40 trimmed")


@dataclass(frozen=True)
class DomainPlugin:
    model: type[BehaviorRow]
    row_struct: str
    validator_fn: Callable
    fields: dict[str, str]
    roles: tuple[str, ...] = ("Herbivore", "Predator", "CampNPC")
    constants: tuple[tuple[str, str], ...] = ()

    @property
    def table_name(self):
        return self.model.__name__

    def compiler_fn(self, item, **header):
        data = {ue: getattr(item, key) for key, ue in self.fields.items()}
        return self.model(**header, **data, **dict(self.constants)).model_dump(mode="json")

    def decode(self, row):
        return {key: row[ue] for key, ue in self.fields.items()}


DOMAIN_REGISTRY = {
    DomainKey.Danger: DomainPlugin(
        DT_Adv_Danger, "FEcoDangerRow", validate_danger,
        dict(stimulus="Stimulus", timeGate="TimeGate", triggerRadius="TriggerRadius",
             safeRadius="SafeRadius", action="ActionState")),
    DomainKey.Weather: DomainPlugin(
        DT_Adv_Weather, "FEcoWeatherRow", validate_weather,
        dict(weather="RequiredWeather", minHumidity="MinHumidity"),
        constants=(("ActionState", "SeekShelter"),)),
    DomainKey.Social: DomainPlugin(
        DT_Adv_Social, "FEcoSocialRow", validate_social,
        dict(minAffinity="MinAffinity", maxAffinityExclusive="MaxAffinityExclusive",
             interactRadius="InteractRadius", dialogue="DialogueText"), roles=("CampNPC",)),
}

TABLES = {model.__name__: (model, struct) for model, struct in [
    (DT_EcoEntityMaster, "FEcoEntityMasterRow"),
    (DT_EcoIdentities, "FEcoIdentityRow"),
    (DT_EcoBaseSchedules, "FEcoBaseScheduleRow"),
    *((p.model, p.row_struct) for p in DOMAIN_REGISTRY.values()),
]}


def ue_path(root, table):
    return f"{root}/{table}.{table}"
