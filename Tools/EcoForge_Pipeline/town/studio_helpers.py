"""Town v4 authoring. Keep all mutations detached until full-bundle validation."""
import difflib
from copy import deepcopy
from dataclasses import dataclass
from pathlib import Path
from tempfile import TemporaryDirectory

from v3.compiler import digest, encode
from .compiler import (check_snapshot_target, compile_npc, compile_reaction, make_manifest,
                       for_publication, merge_partition, next_ids, publish_bundle, read_bundle)
from .grants import upgrade_identity
from .contracts import (ACTIVE, COMMON, IDENTITIES, MASTER, REACTIONS, REPAIRS, SCHEDULE, SLOT,
                        ReactionDraft, Report, TownNPCSemanticDraft)
from .pipeline import (GOLDEN, PROVIDERS, allocate_next_npc_id, generate_or_update_npc,
                       normalize_generated_ids)
from .definitions import DEFAULT_VISUAL, legacy_visual
from .providers import MockTownProvider
from .validator import require_valid, validate_bundle


def srgb(color):
    def channel(c):
        v = 12.92*c if c <= .0031308 else 1.055*c**(1/2.4)-.055
        return round(255*v)
    return "#" + bytes(channel(color[k]) for k in "RGB").hex().upper()


def action(row):
    return dict(requiredAbility=row["RequiredAbilityTag"]["TagName"],
                targetObject=row["TargetObjectTag"]["TagName"], useOwnerFilter=row["bUseOwnerFilter"],
                **({"targetScope": row["TargetScope"]} if row.get("TargetScope", "Inherit") != "Inherit" else {}))


def schedule_draft(rows):
    def activity(item):
        return dict(activityLabel=item["ActivityLabel"], weight=item.get("Weight", 1),
                    targetBinding="" if item.get("TargetBinding") == "None" else item.get("TargetBinding", ""),
                    **action(item))

    rows = sorted(rows, key=lambda r: r["StartMinute"])
    if rows and rows[0].get("bContinuesPreviousDay"):
        morning = rows.pop(0)
        rows[-1] = dict(rows[-1], EndMinute=morning["EndMinute"])
    for row in rows:
        block = dict(start=row["StartMinute"], end=row["EndMinute"], **activity(row))
        if row.get("bOncePerSlot"):
            block["oncePerSlot"] = True
        if row.get("Alternatives") or block["weight"] != 1:
            block["alternatives"] = [activity(a) for a in row.get("Alternatives", [])]
        else:
            del block["weight"]
        yield block


def reaction(row):
    return dict(reactionId=row["Name"], displayName=row["DisplayName"], triggerType=row["TriggerType"],
                extraCondition=row.get("ExtraCondition", "Always"),
                extraValue="" if row.get("ExtraValue", "None") == "None" else row["ExtraValue"],
                conditionObjectTag=row["ConditionObjectTag"]["TagName"], timeWindowStart=row["TimeWindowStart"],
                timeWindowEnd=row["TimeWindowEnd"], actionLabel=row["ActionLabel"],
                dialogueText=row["DialogueText"],
                targetBinding="" if row.get("TargetBinding") == "None" else row.get("TargetBinding", ""), **action(row))


@dataclass
class Unit:
    entity: str
    draft: dict
    paused: set

    @property
    def order(self):
        return self.draft["reactionIds"]

    def change(self, key, op):
        if op == "mount":
            self.order.append(key)
        elif op == "remove":
            self.order.remove(key)
            self.paused.discard(key)
        elif op == "toggle":
            self.paused.symmetric_difference_update({key})
        else:
            i = self.order.index(key)
            j = i + op
            if not 0 <= j < len(self.order):
                raise ValueError("优先级越界")
            self.order[i], self.order[j] = self.order[j], self.order[i]


def manual(entity, faction):
    town = faction == "Town"
    target = "Interact.Bed" if town else "World.Camp.Bandit"
    schedule = [dict(start=0, end=1440, requiredAbility="Ability.Wait", targetObject=target,
                     useOwnerFilter=False, targetBinding="", activityLabel="待命")]
    if town:
        schedule = [dict(start=360, end=1260, requiredAbility="Ability.Move",
                         targetObject="World.WalkPoint.Town", useOwnerFilter=False, targetBinding="", activityLabel="散步"),
                    dict(start=1260, end=360, requiredAbility="Ability.Interact", targetObject=target,
                         useOwnerFilter=False, targetBinding="HomeBed", activityLabel="回家睡觉")]
    return Unit(entity, dict(displayName="", occupation="居民" if town else "强盗", faction=faction,
                             abilityParameters=[],
                             baseMoveSpeed=350., senseRadius=1500., visualColorHex="#367C71", visualPreset=DEFAULT_VISUAL,
                             ownerTag="Owner.Guest" if town else "",
                             specialAbilities=[], reactionIds=[], customReactions=[], schedule=schedule), set())


@dataclass
class Book:
    tables: dict
    report: Report
    root: str = SLOT

    @classmethod
    def load(cls, path):
        manifest, tables, report = read_bundle(path)
        return cls(tables, report, manifest.slot_root)

    @property
    def batch(self):
        return digest(self.tables)[:16]

    @property
    def manifest(self):
        return make_manifest(self.tables, self.root)

    @property
    def library(self):
        return {r["Name"]: reaction(r) for r in self.tables[REACTIONS]}

    def next_id(self, faction):
        return allocate_next_npc_id(faction, self.manifest.npcs)

    def next_reaction_id(self):
        return next_ids(REACTIONS, self.library)[0]

    def master(self, npc):
        return next(r for r in self.tables[MASTER] if r["Name"] == npc)

    def label(self, npc):
        return f'{npc} · {self.master(npc)["DisplayName"]}'

    def unit(self, npc):
        master = self.master(npc)
        ident, = (r for r in self.tables[IDENTITIES] if r["Name"] == master["IdentityRowId"])
        ident = upgrade_identity(ident)
        bindings = master["Reactions"]
        schedule = list(schedule_draft(r for r in self.tables[SCHEDULE] if r["NPCId"] == npc))
        draft = dict(displayName=ident["DisplayName"], occupation=ident["Occupation"], faction=ident["Faction"],
                     abilityParameters=[dict(ability=a["TagName"], key=p["Key"], value=p["Value"])
                                        for a in ident["GrantedAbilities"] for p in a.get("Parameters", [])],
                     baseMoveSpeed=ident["BaseMoveSpeed"], senseRadius=ident["SenseRadius"],
                     visualPreset=ident.get("VisualPreset", legacy_visual(npc)),
                     visualColorHex=srgb(ident["VisualColor"]), ownerTag=ident["OwnerTag"]["TagName"],
                     specialAbilities=[a["TagName"] for a in ident["GrantedAbilities"] if a["TagName"] not in COMMON],
                     schedule=sorted(schedule, key=lambda s: s["start"]), customReactions=[],
                     reactionIds=[b["ReactionId"] for b in bindings])
        return Unit(npc, draft, {b["ReactionId"] for b in bindings if not b["bEnabled"]})

    def checked(self, tables):
        tables = for_publication(tables)
        report = validate_bundle(tables, self.root)
        require_valid(report)
        return Book(tables, report, self.root)

    def without(self, npc):
        identity = self.master(npc)["IdentityRowId"]
        return {MASTER: [r for r in self.tables[MASTER] if r["Name"] != npc],
                IDENTITIES: [r for r in self.tables[IDENTITIES] if r["Name"] != identity],
                SCHEDULE: [r for r in self.tables[SCHEDULE] if r["NPCId"] != npc],
                REACTIONS: list(self.tables[REACTIONS])}

    def edit(self, unit):
        draft = TownNPCSemanticDraft.model_validate(unit.draft)
        part = compile_npc(unit.entity, draft, self.root, previous=self.tables)
        for slot in part[MASTER][0]["Reactions"]:
            slot["bEnabled"] = slot["ReactionId"] not in unit.paused
        return self.checked(merge_partition(self.tables, part))

    def edit_reaction(self, draft, existing=None):
        if not existing:
            draft = dict(draft, reactionId=self.next_reaction_id())
        row = compile_reaction(ReactionDraft.model_validate(draft))
        if existing and row["TargetScope"] == "Inherit" and any(
                r["Name"] == existing and "TargetScope" not in r for r in self.tables[REACTIONS]):
            del row["TargetScope"]
        if existing and row["Name"] != existing:
            raise ValueError("公共反应 ID 不可重命名")
        rows = [r for r in self.tables[REACTIONS] if r["Name"] != existing] + [row]
        return self.checked({**self.tables, REACTIONS: sorted(rows, key=lambda r: r["Name"])})

    def save(self, target, expected=None):
        """Validate a sibling bundle, serialize writers and roll back failed renames."""
        check_snapshot_target(target)
        target.parent.mkdir(parents=True, exist_ok=True)
        with TemporaryDirectory(dir=target.parent, prefix=".town-write-") as temp:
            stage = Path(temp) / "snapshot"
            publish_bundle(self.tables, stage, slot_root=self.root)
            read_bundle(stage)
            lock = target.with_name("." + target.name + ".lock")
            with lock.open("x"):
                pass
            try:
                backup = target.with_name("." + target.name + ".previous")
                if backup.exists() and not target.exists():
                    backup.rename(target)
                if target.exists():
                    old = Book.load(target)
                    if expected and old.batch != expected:
                        raise ValueError("工作区已被其他会话修改，请重新载入后编辑。")
                    if old.tables == self.tables:
                        return
                    if backup.exists():
                        backup.rename(Path(temp) / "expired")
                    target.rename(backup)
                try:
                    stage.rename(target)
                except OSError:
                    if backup.exists():
                        backup.rename(target)
                    raise
            finally:
                lock.unlink()


def difference(before, after):
    return "\n".join(difflib.unified_diff(encode(before).decode().splitlines(),
                                         encode(after).decode().splitlines(),
                                         fromfile="修复前", tofile="修复后", lineterm=""))


class StudioMock(MockTownProvider):
    """For edits, demonstrate repair on the selected draft, including unscripted residents."""
    def __init__(self, book, fault):
        super().__init__(fault)
        self.book = book

    def generate(self, req):
        npc = req["npcId"]
        if npc in self.book.manifest.npcs:
            self.original = self.book.unit(npc).draft
        else:
            super().generate(req)
            if self.original["faction"] == "Town":
                self.original.update(displayName="客房旅客·"+npc[-3:], ownerTag="Owner.Guest")
        draft = deepcopy(self.original)
        if self.fault == "ability":
            if "Ability.Combat" in draft["specialAbilities"]:
                draft["reactionIds"] = ["400007"]
            else:
                draft["reactionIds"] = ["400002" if draft["faction"] == "Town" else "400008"]
        elif self.fault == "schedule":
            rows = draft["schedule"]
            if len(rows) == 1:
                rows.append(dict(rows[0], start=719))
                rows[0]["end"] = 720
            else:
                rows[0]["end"] += 1
        return draft


class RecordingProvider:
    """Observe the exact draft and single-domain patch used by town.pipeline."""
    def __init__(self, provider):
        self.provider = provider
        self.source = getattr(provider, "source", "custom")
        self.proof = {}

    def generate(self, request):
        self.library = request["reactionLibrary"]
        raw = self.provider.generate(request)
        draft = raw.model_dump(mode="json") if isinstance(raw, TownNPCSemanticDraft) else raw
        self.before = normalize_generated_ids(draft, self.library)
        return raw

    def repair(self, domain, fragment, errors):
        patch = self.provider.repair(domain, fragment, errors)
        if domain == "reactions":
            patch = normalize_generated_ids(patch, self.library)
        valid = REPAIRS[domain].model_validate(patch).model_dump(mode="json")
        after = {**self.before, **valid}
        hashes = {}
        for name, model in REPAIRS.items():
            if name != domain:
                hashes[name] = {stage: digest({k: data[k] for k in model.model_fields if k in data})
                                for stage, data in (("before", self.before), ("after", after))}
        self.proof = {"diff": difference(fragment, valid), "unchanged_sha256": hashes}
        return patch


def generate(book, npc, prompt, provider, fault=None, faction="Town"):
    if provider == "mock":
        provider = StudioMock(book, fault)
    elif isinstance(provider, str):
        try:
            provider = PROVIDERS[provider]()
        except (KeyError, ValueError, RuntimeError, OSError) as exc:
            raise ValueError(f"生成服务不可用，请检查配置。{exc}") from exc
    if npc not in book.manifest.npcs and faction == "Town" and prompt.strip():
        prompt += ("\n场景约定：新镇民默认住客房 Owner.Guest。"
                   "回家睡觉使用 HomeBed 实例绑定并关闭归属过滤，喝酒用 Interact.TavernSeat，酒馆服务复用 400007。"
                   "如有明确的其他住所要求，按要求安排。")
    recorder = RecordingProvider(provider)
    with TemporaryDirectory(prefix="town-ai-") as temp:
        base, candidate = Path(temp) / "base", Path(temp) / "candidate"
        publish_bundle(book.tables, base, slot_root=book.root)
        result = generate_or_update_npc(dict(npcId=npc, faction=faction, request=prompt), provider=recorder,
                                        base=base, output_dir=candidate)
        if recorder.proof:
            result.runs[0]["repair"].update(recorder.proof)
        if not result.published:
            return result, None
        updated = Book.load(candidate)
        if npc in book.manifest.npcs:
            unit = updated.unit(npc)
            unit.paused = book.unit(npc).paused.intersection(unit.order)
            updated = updated.edit(unit)
        return result, updated
