"""Structured generation, deterministic review and bounded repair."""
import json
import os
from pathlib import Path

from dotenv import dotenv_values
from pydantic import ValidationError

from schemas import (
    EcoBehaviorState, EcoDialogueEntry, EcoEntityConfig, EcoPersonalityProfile, EcoReactionRule,
    EntityBatch, LinearColor, SelfCorrectionAttempt, ValidationIssue,
)
from validator_and_id import EntityIdAllocator, repair_entity_ids, schema_issues, validate_entities

DEFAULT_REQUEST = "构建雨林最小生态闭环，包含雨林苔鹿、夜行影豹与营地观测员·阿青。"
SYSTEM = """你是 EcoForge UE5 技术策划。只输出符合 schema 的完整 entities 对象。
Biome 用英文或数字，EntityId 为 ECO_大写区域_角色码_三位流水号，Herbivore/Predator/CampNPC
角色码分别为 HERB/PRED/NPC。每实体至少两条规则，RuleId 与台词键各自唯一。
TargetState 到 NextFallbackState 不能有环，唯一例外是 Idle 到 Idle。
只有开启 bMatch 对应的条件才参与匹配。Priority 越大越优先。
DialogueKey 引用已有台词，无台词填字符串 None。台词使用简短中文，VoiceId 用 zh-CN-XiaoxiaoNeural。
PortraitTexture、AudioAsset 一律填空字符串，由媒体管线分配。BodyTintColor 使用 0..1。"""


def rule(name, priority, state, *, stimulus=None, weather=None, time=None, humidity=0.0, key="None"):
    return EcoReactionRule(
        RuleId="RULE_" + name, Priority=priority, TargetState=state, DialogueKey=key,
        bMatchStimulus=bool(stimulus), RequiredStimulus=stimulus or "None",
        bMatchWeather=bool(weather), RequiredWeather=weather or "Sunny",
        bMatchTime=bool(time), RequiredTime=time or "Day", MinHumidity=humidity,
    )


def shelter(key="None"):
    return [rule("SHELTER_" + w.upper(), 85, "SeekShelter", weather=w, key=key)
            for w in ("Rainy", "Stormy")]


def showcase(inject_demo_defect=True) -> EntityBatch:
    ids = EntityIdAllocator()
    biome = "Rainforest"
    deer = EcoEntityConfig(
        EntityId=ids.allocate(biome, "Herbivore"), Biome=biome, Role="Herbivore", DisplayName="雨林苔鹿",
        Personality=EcoPersonalityProfile(Timidity=.9, Aggression=.1, Curiosity=.65,
                                          Sociability=.4, NocturnalPreference=.2),
        BaseMoveSpeed=380, SenseRadius=1400, BodyTintColor=LinearColor(R=.3, G=.8, B=.45),
        Rules=[
            rule("FORAGE_LUSH", 60, "Forage", stimulus="BerryReady", humidity=.75),
            rule("FLEE_THREAT", 110, "Flee", stimulus="PredatorNear"),
            rule("FLEE_PLAYER", 100, "Flee", stimulus="PlayerNear"),
            *shelter(),
        ])
    panther = EcoEntityConfig(
        EntityId=ids.allocate(biome, "Predator"), Biome=biome, Role="Predator", DisplayName="夜行影豹",
        Personality=EcoPersonalityProfile(Timidity=.1, Aggression=.93, Curiosity=.55,
                                          Sociability=.15, NocturnalPreference=.98),
        BaseMoveSpeed=540, SenseRadius=2100, BodyTintColor=LinearColor(R=.46, G=.38, B=.95),
        Rules=[
            rule("HUNT_NIGHT", 80, "Hunt", stimulus="PreyNear", time="Night"),
            rule("STORM", 105, "SeekShelter", weather="Stormy"),
            rule("REST_DAY", 40, "Rest", time="Day"),
        ])
    observer = EcoEntityConfig(
        EntityId=ids.allocate(biome, "CampNPC"), Biome=biome, Role="CampNPC", DisplayName="营地观测员·阿青",
        Personality=EcoPersonalityProfile(Timidity=.38, Aggression=.15, Curiosity=.78,
                                          Sociability=.96, NocturnalPreference=.25),
        BaseMoveSpeed=290, SenseRadius=1650, BodyTintColor=LinearColor(R=1, G=.56, B=.18),
        Rules=[
            rule("ALERT", 120, "Alert", stimulus="PredatorNear", key="Alert"),
            rule("GREET", 65, "Greet", stimulus="PlayerNear", key="Greet"),
            *shelter("Rain"),
        ],
        Dialogues=[
            EcoDialogueEntry(DialogueKey="Alert", Text="小心，影豹就在附近！快回营地！"),
            EcoDialogueEntry(DialogueKey="Greet", Text="你好呀，我是阿青。要一起记录苔鹿的足迹吗？"),
            EcoDialogueEntry(DialogueKey="Rain", Text="雨来了，快到棚子里躲一躲吧。"),
        ])
    if inject_demo_defect:
        deer.Rules[0].NextFallbackState = EcoBehaviorState.Alert
        deer.Rules.append(rule("FALSE_ALERT", 1, "Alert", stimulus="NoiseHeard"))
        deer.Rules[-1].NextFallbackState = EcoBehaviorState.Forage
        panther.EntityId = deer.EntityId
        observer.Rules[0].DialogueKey = "MissingAlert"
    return EntityBatch(entities=[deer, panther, observer])


def repair_showcase(batch: EntityBatch, issues: list[ValidationIssue]) -> None:
    """Apply only the scenario's known edits at the reported locations."""
    for issue in issues:
        parts = issue.path.split(".")
        row = batch.entities[int(parts[1])]
        if issue.code == "duplicate_id":
            repair_entity_ids(batch.entities)
        elif issue.code == "fallback_cycle":
            row.Rules = [r for r in row.Rules if r.RuleId != "RULE_FALSE_ALERT"]
            row.Rules[0].NextFallbackState = EcoBehaviorState.Idle
        elif issue.code == "dangling_dialogue":
            row.Rules[int(parts[3])].DialogueKey = row.Dialogues[0].DialogueKey


def response_format():
    schema = EntityBatch.model_json_schema()
    for node in [schema, *schema["$defs"].values()]:
        if "properties" in node:
            node["required"] = list(node["properties"])
            for value in node["properties"].values():
                value.pop("default", None)
    return {"type": "json_schema", "json_schema": {"name": "EcoBatch", "strict": True, "schema": schema}}


class ConfigAgent:
    def __init__(self, mode="mock", inject_demo_defect=True, *, client=None, model=None):
        if mode not in {"api", "mock"}:
            raise ValueError("模式必须是 mock 或 api")
        self.mode, self.inject = mode, inject_demo_defect
        self.attempts: list[SelfCorrectionAttempt] = []
        self.client, self.model = client, model

    def _request(self, messages):
        if self.client is None:
            from openai import OpenAI
            env = {**dotenv_values(Path(__file__).with_name(".env")), **os.environ}
            self.model = self.model or env.get("OPENAI_MODEL")
            if not env.get("OPENAI_API_KEY") or not self.model:
                raise ValueError("请在 .env 中设置 OPENAI_API_KEY 与 OPENAI_MODEL")
            self.client = OpenAI(api_key=env["OPENAI_API_KEY"], base_url=env.get("OPENAI_BASE_URL") or None,
                                 timeout=60, max_retries=0)
        try:
            reply = self.client.chat.completions.create(
                messages=messages, model=self.model, response_format=response_format())
            return reply.choices[0].message.content or ""
        except Exception as exc:
            # Provider errors can echo credentials. Never persist raw exceptions.
            raise RuntimeError(f"配置 API 请求失败 ({type(exc).__name__})，请核对连接及 JSON Schema 支持") from None

    def generate(self, request=DEFAULT_REQUEST) -> list[EcoEntityConfig]:
        self.attempts.clear()
        messages = [{"role": "system", "content": SYSTEM}, {"role": "user", "content": request}]
        batch = showcase(self.inject) if self.mode == "mock" else None
        for index in range(1, 4):
            candidate = batch.model_dump_json() if self.mode == "mock" else self._request(messages)
            try:
                batch = EntityBatch.model_validate_json(candidate)
                issues = validate_entities(batch.entities).issues
            except ValidationError as exc:
                issues = schema_issues(exc)
            feedback = ("按以下校验错误修复并重新返回完整配置：\n" +
                        json.dumps([i.model_dump() for i in issues], ensure_ascii=False)) if issues else ""
            self.attempts.append(SelfCorrectionAttempt(
                round=index, passed=not issues, issues=issues, feedback=feedback, candidate=candidate))
            if not issues:
                return batch.entities
            if index < 3:
                if self.mode == "mock":
                    repair_showcase(batch, issues)
                else:
                    messages.extend([{"role": "assistant", "content": candidate},
                                     {"role": "user", "content": feedback}])
        raise ValueError("连续三轮配置校验失败，已停止生成资产")
