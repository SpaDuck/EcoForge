"""Studio edits are detached semantic drafts. Only validated snapshots reach disk."""
import json
import os
import subprocess
from copy import deepcopy
from dataclasses import dataclass, field
from io import BytesIO
from pathlib import Path
from tempfile import TemporaryDirectory
from uuid import uuid4
from zipfile import ZipFile, ZIP_DEFLATED

from .compiler import (compile_entity, digest, encode, make_manifest, merge_partition,
                       owner, publish_bundle, read_bundle, require_valid)
from .contracts import (IDENTITIES, MASTER, ROLE_CODES, ROOT, SCHEDULE, SLOT, EntityRequest,
                        EntitySemanticDraft, Report)
from .pipeline import generate_or_update_entity
from .providers import MockProvider
from .registry import DANGER_ACTIONS, DOMAIN_REGISTRY
from .validator import validate_bundle

WORKSPACE = ROOT / "output/v3_workspace"
ACTIVE = ROOT / "output/v3_active"
PROJECT = ROOT.parents[1]
IMPORTER = ROOT.parent / "UE_Scripts/ue_import_v3.py"
ROLES = ("CampNPC", "Herbivore", "Predator")
DOMAINS = {"Danger": "危机响应", "Weather": "天气应对", "Social": "社交互动"}


@dataclass
class Unit:
    entity: str
    role: str
    order: list[str]
    draft: dict
    paused: list[str] = field(default_factory=list)

    def request(self, prompt=""):
        return EntityRequest.model_validate(dict(
            entityId=self.entity, role=self.role, request=prompt,
            slots=[d for d in self.order if d not in self.paused]))

    def active_draft(self):
        return {**self.draft, **{d.lower(): [] for d in self.paused}}

    def mount(self, domain):
        sense = self.draft["identity"]["senseRadius"]
        stimulus, action = next(iter(DANGER_ACTIONS[self.role].items()))
        defaults = {
            "Danger": dict(stimulus=stimulus, timeGate="Any", triggerRadius=sense * .4,
                           safeRadius=sense * .75, action=action),
            "Weather": dict(weather="Rainy", minHumidity=0.0),
            "Social": dict(minAffinity=0, maxAffinityExclusive=101,
                           interactRadius=min(240.0, sense), dialogue="欢迎来到营地。"),
        }
        self.order.append(domain)
        self.draft[domain.lower()] = [defaults[domain]]

    def remove(self, domain):
        self.order.remove(domain)
        if domain in self.paused:
            self.paused.remove(domain)
        self.draft[domain.lower()] = []


def available(role):
    return [str(key) for key, plugin in DOMAIN_REGISTRY.items() if role in plugin.roles]


def new_id(tables, role):
    code = next(code for code, value in ROLE_CODES.items() if value == role)
    taken = {r["Name"] for r in tables[MASTER]}
    for number in range(1, 1000):
        key = f"ECO_CAMP_{code}_{number:03d}"
        if key not in taken:
            return key
    raise ValueError(f"{role} 的 001–999 编号已用完")


def manual(entity, role, identity, order):
    action, label = {"CampNPC": ("Work", "白天工作"), "Herbivore": ("Forage", "林间觅食"),
                     "Predator": ("Patrol", "夜间巡视")}[role]
    start, end = (1200, 360) if role == "Predator" else (360, 1200)
    schedule = [
        dict(start=start, end=end, action=action, activityLabel=label,
             locationId=identity["workLocationId"]),
        dict(start=end, end=start, action="Rest", activityLabel="休息",
             locationId=identity["homeLocationId"]),
    ]
    unit = Unit(entity, role, [], dict(identity=identity, schedule=schedule,
                                       danger=[], weather=[], social=[]))
    for d in order:
        unit.mount(d)
    return unit


def decode(tables, entity):
    def rows(name):
        return [r for r in tables[name] if owner(r) == entity]

    ident, = rows(IDENTITIES)
    master, = rows(MASTER)
    identity = {k[0].lower() + k[1:]: v for k, v in ident.items() if k not in ("Name", "Role")}
    schedule = [dict(start=r["StartMinute"], end=r["EndMinute"], action=r["ActionState"],
                     locationId=r["LocationId"], activityLabel=r["ActivityLabel"])
                for r in sorted(rows(SCHEDULE), key=lambda item: item["StartMinute"])]
    draft = dict(identity=identity, schedule=schedule)
    domains = {}
    for key, plugin in DOMAIN_REGISTRY.items():
        domains[plugin.table_name] = str(key)
        ordered = sorted(rows(plugin.table_name), key=lambda r: -r["SubPriority"])
        draft[key.lower()] = [plugin.decode(r) for r in ordered]
    order = [domains[s["BehaviorTable"].rsplit(".", 1)[-1]]
             for s in master["AdvancedBehaviorTables"] if s["bEnabled"]]
    return Unit(entity, ident["Role"], order, draft)


@dataclass
class Book:
    tables: dict
    batch: str
    report: Report
    root: str = SLOT
    parked: dict = field(default_factory=dict)

    @classmethod
    def load(cls, directory):
        manifest, tables, report = read_bundle(directory)
        book = cls(tables, manifest.batch_id, report, manifest.slot_root)
        sidecar = directory / "studio.json"
        if sidecar.exists():
            data = json.loads(sidecar.read_bytes())
            if data["batch"] != book.batch:
                raise ValueError("工作区停用记录与批次不一致")
            book.parked = data["parked"]
            for entity in book.parked:
                restored = book.edit(book.unit(entity))
                if restored.tables != tables or restored.parked != book.parked:
                    raise ValueError("停用记录与主表不一致")
        return book

    def unit(self, entity):
        unit = decode(self.tables, entity)
        for index, d, rules in self.parked.get(entity, []):
            unit.order.insert(index, d)
            unit.paused.append(d)
            unit.draft[d.lower()] = deepcopy(rules)
        return unit

    def edit(self, unit):
        # v3 rejects rows for inactive slots. Keep those rows only in the workspace.
        parked = self.parked.copy()
        parked.pop(unit.entity, None)
        if unit.paused:
            full = EntityRequest.model_validate(dict(entityId=unit.entity, role=unit.role,
                                                     slots=unit.order))
            compile_entity(full, EntitySemanticDraft.model_validate(unit.draft), self.root)
            parked[unit.entity] = [[i, d, deepcopy(unit.draft[d.lower()])]
                                   for i, d in enumerate(unit.order) if d in unit.paused]
        part = compile_entity(unit.request(), EntitySemanticDraft.model_validate(unit.active_draft()),
                              self.root)
        return self._checked(merge_partition(self.tables, part), parked)

    def delete(self, entity):
        if len(self.tables[MASTER]) <= 1:
            raise ValueError("至少保留一个单位")
        tables = {k: [r for r in rows if owner(r) != entity] for k, rows in self.tables.items()}
        return self._checked(tables, {k: v for k, v in self.parked.items() if k != entity})

    def _checked(self, tables, parked):
        report = validate_bundle(tables, self.root)
        require_valid(report)
        return Book(tables, digest(tables)[:16], report, self.root, parked)

    @property
    def manifest(self):
        return make_manifest(self.tables, self.root, self.batch)

    def archive(self):
        buf = BytesIO()
        with ZipFile(buf, "w", ZIP_DEFLATED) as z:
            z.writestr("manifest.json", encode(self.manifest))
            for name, rows in self.tables.items():
                if rows:
                    z.writestr(name + ".json", encode(rows))
        return buf.getvalue()

    def save(self, target, *, workspace=False):
        """Stage and verify before swapping fixed directories. Retain the previous release."""
        target.parent.mkdir(parents=True, exist_ok=True)
        with TemporaryDirectory(dir=target.parent, prefix=".studio-") as tmp:
            staged = Path(tmp) / "bundle"
            publish_bundle(self.tables, staged, slot_root=self.root, batch_id=self.batch)
            if workspace:
                (staged / "studio.json").write_bytes(encode(dict(batch=self.batch, parked=self.parked)))
            Book.load(staged)
            backup = target.with_name(f".{target.name}-{uuid4().hex}")
            if target.exists():
                target.rename(backup)
            try:
                staged.rename(target)
            except OSError:
                if backup.exists():
                    backup.rename(target)
                raise


def generate(book, req, provider, fault=False):
    """Use an isolated pipeline release, never point a generator at a writable working copy."""
    if provider == "mock":
        provider = MockProvider("schedule" if fault else None)
    with TemporaryDirectory(prefix="eco-ai-") as tmp:
        folder = Path(tmp) / "candidate"
        result = generate_or_update_entity(req, provider, output_dir=folder, slot_root=book.root)
        if not result.published:
            return result, None
        unit = decode(read_bundle(folder)[1], req.entityId)
        for i, d, rules in book.parked.get(unit.entity, []):
            unit.order.insert(i, d)
            unit.paused.append(d)
            unit.draft[d.lower()] = deepcopy(rules)
        return result, unit


def sync(book):
    book.save(ACTIVE)
    processes = subprocess.run(["tasklist", "/FO", "CSV", "/NH"], capture_output=True,
                               timeout=12, check=True).stdout.lower()
    if b'unrealeditor.exe' in processes or b'unrealeditor-cmd.exe' in processes:
        return "交换目录已更新。请保存并关闭正在运行的 UE 后重试，或在编辑器内执行下方命令。"
    exe = Path(os.getenv("UE_EDITOR_CMD", r"C:\UnrealEngine\UE_5.5\Engine\Binaries\Win64\UnrealEditor-Cmd.exe"))
    if not exe.is_file():
        return "交换目录已更新。未找到命令行编辑器，请配置 UE_EDITOR_CMD 或使用下方命令。"
    report = PROJECT / "Saved/Logs/ue_v3_import_report.json"
    old = report.stat().st_mtime_ns if report.exists() else None
    proc = subprocess.run([str(exe), str(PROJECT / "EcoForge.uproject"), "-run=pythonscript",
                           f"-script={IMPORTER}", "-unattended", "-nop4", "-nosplash", "-NullRHI"])
    if proc.returncode or not report.exists() or report.stat().st_mtime_ns == old:
        raise RuntimeError(f"UE 未返回新的成功报告，退出码 {proc.returncode}。请检查 {report}")
    record = json.loads(report.read_bytes())
    if not record.get("success") or record.get("batch_id") != book.batch:
        raise RuntimeError(f"UE 导入未通过。请检查 {report}")
    return None
