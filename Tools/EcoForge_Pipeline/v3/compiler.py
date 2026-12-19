"""Deterministic full snapshots. A release is visible only after a directory rename."""
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory

from pydantic import BaseModel

from .contracts import (
    IDENTITIES, MASTER, SCHEDULE, SLOT, DT_EcoBaseSchedules, DT_EcoEntityMaster,
    DT_EcoIdentities, EntityRequest, EntitySemanticDraft, Report, TableManifest,
    V3BundleManifest,
)
from .registry import DOMAIN_REGISTRY, TABLES, ue_path
from .validator import normalize_schedule, validate_bundle, validate_draft


class Rejected(ValueError):
    def __init__(self, report):
        self.report = report
        super().__init__(" | ".join(f"{i.code} {i.path} {i.message}" for i in report.errors))


def require_valid(report):
    if not report.valid:
        raise Rejected(report)


def encode(data):
    if isinstance(data, BaseModel):
        data = data.model_dump(mode="json")
    return (json.dumps(data, indent=2, ensure_ascii=False, allow_nan=False, sort_keys=True)
            + "\n").encode("utf-8")


def digest(data):
    return hashlib.sha256(encode(data)).hexdigest()


def compile_entity(req: EntityRequest, draft: EntitySemanticDraft, slot_root=SLOT):
    require_valid(validate_draft(req, draft))
    entity = req.entityId
    tables = {name: [] for name in TABLES}
    slots = []
    for key in req.slots:
        plugin = DOMAIN_REGISTRY[key]
        slots.append(dict(BehaviorTable=ue_path(slot_root, plugin.table_name), bEnabled=True))
        items = getattr(draft, key.lower())
        for i, item in enumerate(items, 1):
            tables[plugin.table_name].append(plugin.compiler_fn(
                item, Name=f"{entity}_{key.upper()}_{i:02d}", EntityId=entity,
                SubPriority=len(items) + 1 - i))
    master = DT_EcoEntityMaster(Name=entity, IdentityTable=ue_path(slot_root, IDENTITIES),
                                BaseScheduleTable=ue_path(slot_root, SCHEDULE),
                                AdvancedBehaviorTables=slots)
    identity = DT_EcoIdentities(Name=entity, Role=req.role, **{
        k[0].upper() + k[1:]: v for k, v in draft.identity.model_dump().items()
    })
    tables[MASTER].append(master.model_dump(mode="json"))
    tables[IDENTITIES].append(identity.model_dump(mode="json"))
    for s in normalize_schedule(draft.schedule):
        row = DT_EcoBaseSchedules(
            Name=f"{entity}_S_{s.start:04d}", EntityId=entity, StartMinute=s.start,
            EndMinute=s.end, ActionState=s.action, LocationId=s.locationId,
            ActivityLabel=s.activityLabel)
        tables[SCHEDULE].append(row.model_dump(mode="json"))
    return tables


def owner(row):
    return row.get("EntityId", row["Name"])


def merge_partition(previous, partition):
    entity, = (row["Name"] for row in partition[MASTER])
    merged = {}
    for table in TABLES:
        if any(owner(r) != entity for r in partition[table]):
            raise ValueError("Mixed entity partition")
        keep = [r for r in previous[table] if owner(r) != entity] if previous else []
        merged[table] = sorted(keep + partition[table], key=lambda r: (owner(r), r["Name"]))
    return merged


def make_manifest(tables, root, batch_id):
    metadata = {}
    for name, (_, struct) in TABLES.items():
        rows = tables[name]
        metadata[name] = TableManifest(
            file=name + ".json", ue_path=ue_path(root, name), row_struct=struct,
            row_count=len(rows), present=bool(rows), sha256=digest(rows) if rows else None)
    return V3BundleManifest(
        schema_version="3.0", batch_id=batch_id, slot_root=root, tables=metadata,
        entities=sorted(row["Name"] for row in tables[MASTER]))


def _validation_record(report, batch_id, runs):
    return {
        **report.model_dump(mode="json"), "valid": report.valid,
        "error_count": len(report.errors), "warning_count": len(report.issues) - len(report.errors),
        "batch_id": batch_id, "runs": runs,
    }


def read_bundle(directory):
    """Trust only known local filenames. Recheck bytes, metadata, row order and semantics."""
    directory = Path(directory)
    manifest = V3BundleManifest.model_validate_json((directory / "manifest.json").read_bytes())
    if set(manifest.tables) != set(TABLES):
        raise ValueError("Invalid manifest table set")
    tables = {}
    for name, meta in manifest.tables.items():
        path = directory / (name + ".json")
        if meta.present:
            raw = path.read_bytes()
            if hashlib.sha256(raw).hexdigest() != meta.sha256:
                raise ValueError(f"SHA256 mismatch {name}")
            tables[name] = json.loads(raw)
        else:
            if path.exists():
                raise ValueError(f"Unexpected absent table file {name}")
            tables[name] = []
    report = validate_bundle(tables, manifest.slot_root)
    require_valid(report)
    if make_manifest(tables, manifest.slot_root, manifest.batch_id) != manifest:
        raise ValueError("Manifest metadata mismatch")
    state = json.loads((directory / "bundle_state.json").read_bytes())
    expected = dict(batch_id=manifest.batch_id, slot_root=manifest.slot_root, tables=tables)
    if encode(state) != encode(expected):
        raise ValueError("Bundle state mismatch")
    record = json.loads((directory / "validation_report.json").read_bytes())
    if (not isinstance(record, dict) or not isinstance(record.get("runs"), list)
            or encode(record) != encode(_validation_record(report, manifest.batch_id, record["runs"]))):
        raise ValueError("Validation report mismatch")
    return manifest, tables, report


def validate_directory(directory):
    try:
        return read_bundle(directory)[2]
    except Rejected as exc:
        return exc.report
    except (ValueError, OSError) as exc:
        report = Report()
        report.add("bundle", "INTEGRITY", str(directory), str(exc), "complete v3 snapshot",
                   stage="disk", message=str(exc))
        return report


def publish_bundle(tables, directory, *, slot_root=SLOT, batch_id=None, runs=None):
    report = validate_bundle(tables, slot_root)
    require_valid(report)
    manifest = make_manifest(tables, slot_root, batch_id or digest(tables)[:16])
    target = Path(directory)
    files = {meta.file: encode(tables[name]) for name, meta in manifest.tables.items()
             if meta.present}
    files["manifest.json"] = encode(manifest)
    files["bundle_state.json"] = encode(dict(batch_id=manifest.batch_id, slot_root=slot_root,
                                             tables=tables))
    files["validation_report.json"] = encode(_validation_record(report, manifest.batch_id, runs or []))
    if target.exists() and any(target.iterdir()):
        # Allow an identical golden rebuild, never overwrite an existing release.
        if (set(p.name for p in target.iterdir()) == set(files)
                and all((target / name).read_bytes() == data for name, data in files.items())):
            return manifest, report
        raise FileExistsError(f"请选择新的版本目录，保留已有产物 {target}")
    target.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=target.parent, prefix=".eco-stage-") as temp:
        staged = Path(temp) / "bundle"
        staged.mkdir()
        for name, data in files.items():
            (staged / name).write_bytes(data)
        read_bundle(staged)
        if target.exists():
            target.rmdir()  # Only empty output directories.
        staged.rename(target)
    return manifest, report
