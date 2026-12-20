"""UE 5.5. The persisted GameMode CDO is the sole active-slot pointer."""
import hashlib
import importlib.util
import json
import os
import re
from pathlib import Path
from tempfile import NamedTemporaryFile

import unreal

PROJECT = Path(__file__).resolve().parents[2]
PIPELINE = PROJECT / "Tools/EcoForge_Pipeline"
OUTPUT = PIPELINE / "output"
_rules = importlib.util.spec_from_file_location("eco_grants", PIPELINE / "town/grants.py")
grants = importlib.util.module_from_spec(_rules)
_rules.loader.exec_module(grants)
REPORT = PROJECT / "Saved/Logs/ue_town_import_report.json"
MODE = "/Game/EcoForge/Blueprints/BP_EcoForgeGameMode"
ROOTS = ("/Game/EcoForge/DataTown/SlotA", "/Game/EcoForge/DataTown/SlotB")
MASTER, IDENTITY = "DT_NPCMaster", "DT_NPCIdentities"
SCHEDULE, REACTIONS = "DT_NPCSchedules", "DT_NPCReactions"
SEGMENTS = {MASTER: "1", IDENTITY: "2", SCHEDULE: "3", REACTIONS: "4"}
STRUCTS = {IDENTITY: "NPCIdentityRow", SCHEDULE: "NPCScheduleRow",
           REACTIONS: "NPCReactionRow", MASTER: "NPCMasterRow"}
REFS = {"IdentityTable": IDENTITY, "BaseScheduleTable": SCHEDULE, "ReactionLibraryTable": REACTIONS}
PROPERTY = "ActiveTownMasterTable"
assets = unreal.EditorAssetLibrary
library = unreal.DataTableFunctionLibrary


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def path(root, table):
    return f"{root}/{table}.{table}"


def read_snapshot(folder):
    manifest = json.loads((folder / "manifest.json").read_bytes())
    root = manifest["slot_root"]
    require(root in ROOTS and manifest["schema_version"] == "4.0", "Expected Town v4 SlotA/B")
    require(set(manifest["tables"]) == set(STRUCTS), "Invalid table set")
    data = {}
    for name, struct in STRUCTS.items():
        meta = manifest["tables"][name]
        source = folder / (name + ".json")
        require(meta["row_struct"] == "F" + struct and meta["file"] == source.name
                and meta["ue_path"] == path(root, name), f"Unexpected contract: {name}")
        raw = source.read_bytes()
        require(hashlib.sha256(raw).hexdigest() == meta["sha256"], f"SHA-256 mismatch: {name}")
        rows = json.loads(raw)
        require(meta["present"] is True and isinstance(rows, list) and rows
                and len(rows) == meta["row_count"], f"Count mismatch: {name}")
        keys = [r["Name"] for r in rows]
        require(all(isinstance(k, str) and re.fullmatch(SEGMENTS[name] + r"[0-9]{5}", k)
                    and not k.endswith("00000") for k in keys)
                and len(set(keys)) == len(keys), f"Bad numeric FName: {name}")
        data[name] = rows

    ids = sorted(r["Name"] for r in data[MASTER])
    identities = {r["Name"]: r["DisplayName"] for r in data[IDENTITY]}
    require(ids == manifest["npcs"] and
            sorted(m["IdentityRowId"] for m in data[MASTER]) == sorted(identities),
            "Master/identity set mismatch")
    require(set(ids) == {r["NPCId"] for r in data[SCHEDULE]}, "Schedule ownership mismatch")
    library_ids = {r["Name"] for r in data[REACTIONS]}
    for row in data[MASTER]:
        npc = row["Name"]
        for field, table in REFS.items():
            require(row[field] == path(root, table), f"Bad reference: {npc}.{field}")
        require(identities[row["IdentityRowId"]] == row["DisplayName"], f"Identity mismatch: {npc}")
        require(row["ReactionRowIds"] == [b["ReactionId"] for b in row["Reactions"]],
                f"Reaction order mismatch: {npc}")
        seen = set()
        require(isinstance(row["Reactions"], list), f"Invalid Reactions: {npc}")
        for item in row["Reactions"]:
            key = item["ReactionId"]
            require(key in library_ids and key not in seen and type(item["bEnabled"]) is bool,
                    f"Invalid reaction: {npc}/{key}")
            seen.add(key)
        cursor = 0
        schedule = sorted((s for s in data[SCHEDULE] if s["NPCId"] == npc),
                          key=lambda s: s["StartMinute"])
        require(row["ScheduleRowIds"] == [s["Name"] for s in schedule], f"Schedule links: {npc}")
        for r in schedule:
            require(cursor == r["StartMinute"] < r["EndMinute"], f"Gap/overlap: {npc}")
            cursor = r["EndMinute"]
        require(cursor == 1440, f"Incomplete schedule: {npc}")
    return manifest, data


def retarget(rows, old, new):
    require(old in ROOTS and new in ROOTS, "Invalid slot")
    for row in rows:
        for field, table in REFS.items():
            require(row[field] == path(old, table), f"Unexpected reference: {row[field]}")
            row[field] = path(new, table)


def soft_path(value):
    # UE may export DataTable'/Game/...' or /Script/Engine.DataTable'"/Game/..."'.
    value = str(value).strip().strip('"')
    if "'" in value:
        prefix, value, tail = value.split("'")
        require(prefix.endswith("DataTable") and not tail, f"Bad soft reference: {value}")
    return value.strip('"')


def slot_value(value):
    if isinstance(value, dict):
        ref, enabled = value["ReactionId"], value["bEnabled"]
        require(type(enabled) is bool, "Expected a JSON boolean")
    else:
        # ExportToJSONString on 5.5 can emit a property-text string per nested UStruct.
        fields = {}
        for item in value.strip().removeprefix("(").removesuffix(")").split(","):
            k, v = item.split("=", 1)
            fields[k.strip()] = v.strip()
        ref, flag = fields["ReactionId"], fields["bEnabled"].lower()
        require(flag in ("true", "false"), f"Invalid bEnabled: {flag}")
        enabled = flag == "true"
    return str(ref).strip('"'), enabled


def check_master(rows, exported):
    actual = {row["Name"]: row for row in exported}
    require(len(rows) == len(exported) == len(actual), "Master export count mismatch")
    for row in rows:
        key = row["Name"]
        got = actual[key]
        for field in REFS:
            require(soft_path(got[field]) == row[field], f"{key}.{field} differs")
        for field in ("IdentityRowId", "ScheduleRowIds", "ReactionRowIds", "DisplayName"):
            require(got[field] == row[field], f"{key}.{field} differs")
        wanted = [slot_value(v) for v in row["Reactions"]]
        saved = [slot_value(v) for v in got["Reactions"]]
        require(isinstance(got["Reactions"], list) and saved == wanted, f"{key} ReactionId order or bEnabled changed: {saved} != {wanted}")


def check_weighted_schedule(rows):
    starts = {(r["NPCId"], r["StartMinute"]): r for r in rows}
    for block in rows:
        choices = block.get("Alternatives", [])
        require(isinstance(choices, list), "Expected an array of alternatives")
        continued = block.get("bContinuesPreviousDay", False)
        once = block.get("bOncePerSlot", False)
        require(type(once) is bool, "Invalid bOncePerSlot")
        follow = block.get("bStartNextOnSuccess", False)
        require(type(follow) is bool, "Invalid bStartNextOnSuccess")
        if follow:
            target = starts.get((block["NPCId"], block["EndMinute"] % 1440))
            if target and target.get("bContinuesPreviousDay"):
                target = starts.get((block["NPCId"], target["EndMinute"]))
            require(once and target and target is not block and not target.get("bOncePerSlot", False),
                    f"{block['Name']} requires a single slot followed by a continuous slot")
        require(type(continued) is bool, "Invalid midnight continuation")
        if continued:
            evening = [r for r in rows if r["NPCId"] == block["NPCId"] and r["EndMinute"] == 1440]
            fields = ("ActivityLabel", "TargetBinding", "RequiredAbilityTag", "TargetObjectTag",
                      "bUseOwnerFilter", "TargetScope", "Weight", "Alternatives")
            require(block["StartMinute"] == 0 and (choices or once) and len(evening) == 1 and evening[0] is not block
                    and once == evening[0].get("bOncePerSlot", False)
                    and follow == evening[0].get("bStartNextOnSuccess", False)
                    and all(block.get(k) == evening[0].get(k) for k in fields),
                    "Overnight activities differ")
        for activity in [block, *choices]:
            weight = activity.get("Weight", 1)
            require(type(weight) is int and 0 < weight <= 2147483647, f"Invalid weight in {block['Name']}")


def activity_value(raw):
    if isinstance(raw, dict):
        return (raw.get("Weight", 1), raw["ActivityLabel"], raw["RequiredAbilityTag"]["TagName"],
                raw["TargetObjectTag"]["TagName"] or "None", raw["bUseOwnerFilter"], raw.get("TargetBinding", "None"),
                raw.get("TargetScope", "Inherit").lower())
    # UE 5.5 exports an array of UStruct property texts. Let UE parse escaped labels and nested tags.
    item = unreal.NPCScheduleActivity()
    item.import_text(raw)
    get = item.get_editor_property
    return (get("weight"), get("activity_label"), str(get("required_ability_tag").get_editor_property("tag_name")),
            str(get("target_object_tag").get_editor_property("tag_name")), get("use_owner_filter"),
            str(get("target_binding")), get("target_scope").name.replace("_", "").lower())


def grant_value(raw):
    if isinstance(raw, dict):
        tag = raw["AbilityTag"]["TagName"] if "AbilityTag" in raw else raw["TagName"]
        return tag, [(p["Key"], p["Value"]) for p in raw.get("Parameters", [])]
    item = unreal.NPCAbilityGrant()
    item.import_text(raw)
    return (str(item.get_editor_property("ability_tag").get_editor_property("tag_name")),
            [(p.get_editor_property("key"), p.get_editor_property("value"))
             for p in item.get_editor_property("parameters")])


def native_identity(source, definitions):
    row = dict(VisualPreset="None") | grants.upgrade_identity(source)
    converted, seen = [], set()
    for grant in row["GrantedAbilities"]:
        tag = grant["TagName"]
        values = grant.get("Parameters", [])
        require(tag in definitions, "Unknown ability " + tag)
        require(not values or tag not in seen, "Duplicate grant " + tag)
        problem = grants.parameter_error(tag, definitions[tag].get("GrantParameters", []), values, row["Faction"])
        require(not problem, f"{row['Name']} {problem}")
        converted.append(dict(AbilityTag=dict(TagName=tag), Parameters=values))
        seen.add(tag)
    return dict(row, GrantedAbilities=converted)


def verify(dt, name, rows):
    keys = [str(n) for n in library.get_data_table_row_names(dt)]
    require(len(keys) == len(rows) and set(keys) == {row["Name"] for row in rows},
            f"Readback row mismatch: {name}")
    if name in (MASTER, IDENTITY, SCHEDULE, REACTIONS):
        export = getattr(library, "export_data_table_to_json_string", None)
        raw = export(dt) if export else dt.export_to_json_string()
        if name == MASTER:
            check_master(rows, json.loads(raw))
        elif name in (SCHEDULE, REACTIONS):
            actual = {r["Name"]: r for r in json.loads(raw)}
            for row in rows:
                got = actual[row["Name"]]
                require(got.get("TargetScope", "Inherit") == row.get("TargetScope", "Inherit"), "TargetScope differs")
                require(got.get("TargetBinding") == row.get("TargetBinding", "None"), "TargetBinding differs")
                if name == REACTIONS:
                    for key, default in (("ExtraCondition", "Always"), ("ExtraValue", "None")):
                        require(got.get(key) == row.get(key, default), f"{row['Name']}.{key} differs")
                if name == SCHEDULE:
                    for key, default in (("Weight", 1), ("bContinuesPreviousDay", False),
                                         ("bOncePerSlot", False), ("bStartNextOnSuccess", False)):
                        if key in ("bOncePerSlot", "bStartNextOnSuccess") and key not in got and key not in row:
                            continue  # Legacy snapshot and legacy table both mean continuous.
                        require(got.get(key) == row.get(key, default), f"{row['Name']}.{key} differs")
                    require([activity_value(a) for a in got["Alternatives"]] ==
                            [activity_value(a) for a in row.get("Alternatives", [])],
                            f"{row['Name']}.Alternatives differ")
        else:
            actual = {r["Name"]: r for r in json.loads(raw)}
            for row in rows:
                key = row["Name"]
                expected = grants.upgrade_identity(row)
                require([grant_value(g) for g in actual[key].get("GrantedAbilities", [])] ==
                        [grant_value(g) for g in expected.get("GrantedAbilities", [])], f"{key}.GrantedAbilities differs")
                for field in ("VisualPreset", "Faction"):
                    require(actual[key].get(field, "None") == row.get(field, "None"), f"{key}.{field} differs")


def create(asset_path, kind, factory):
    if assets.does_asset_exist(asset_path):
        obj = assets.load_asset(asset_path)
    else:
        folder, name = asset_path.rsplit("/", 1)
        obj = unreal.AssetToolsHelpers.get_asset_tools().create_asset(name, folder, kind, factory)
    require(isinstance(obj, kind) and obj.get_path_name() == asset_path + "." + asset_path.split("/")[-1],
            f"Wrong asset type, redirector or missing asset: {asset_path}")
    return obj


def stage(root, data, report):
    # UE may receive a snapshot published outside NPC Studio. Reject map IDs before touching either slot.
    check_weighted_schedule(data[SCHEDULE])
    extra = [dict(a, Name=r["Name"]) for r in data[SCHEDULE] for a in r.get("Alternatives", [])]
    for row in data[SCHEDULE] + extra + data[REACTIONS]:
        scope = row.get("TargetScope", "Inherit")
        require(scope in ("Inherit", "HomePlace", "HomeTown", "CurrentPlace", "Automatic"), "Invalid TargetScope")
        slot = row.get("TargetBinding", "None")
        if slot != "None":
            require(not re.fullmatch(r"[0-9a-fA-F]{32}", slot.strip("{}").replace("-", ""))
                    and not slot.lower().startswith(("interact.", "world."))
                    and scope == "Inherit" and not row["bUseOwnerFilter"], f"Invalid Spawner slot: {row['Name']} {slot}")
    catalog = json.loads((PIPELINE / "definitions/DT_AbilityDefinitions.json").read_bytes())
    definitions = {r["AbilityTag"]["TagName"]: r for r in catalog}
    for row in data[SCHEDULE] + extra + data[REACTIONS]:
        name = row["RequiredAbilityTag"]["TagName"]
        require(name in definitions and not definitions[name].get("bPassive"), f"Expected active ability: {name}")
    identities = [native_identity(row, definitions) for row in data[IDENTITY]]
    structs = {}
    for name, struct in STRUCTS.items():
        structs[name] = unreal.load_object(None, "/Script/EcoForge." + struct)
        require(structs[name], f"Recompile EcoForge first. Missing {struct}")
    staged = {}
    for name in STRUCTS:
        rows = data[name]
        package = root + "/" + name
        factory = unreal.DataTableFactory()
        factory.set_editor_property("struct", structs[name])
        dt = create(package, unreal.DataTable, factory)
        require(dt.get_editor_property("row_struct") == structs[name], f"Wrong RowStruct: {package}")
        dt.modify()
        if name == IDENTITY:
            rows = identities
        if name in (SCHEDULE, REACTIONS):
            rows = [dict(TargetScope="Inherit", TargetBinding="None") | row for row in rows]
        if name == REACTIONS:
            rows = [dict(ExtraCondition="Always", ExtraValue="None") | row for row in rows]
        if name == SCHEDULE:
            rows = [dict(Weight=1, Alternatives=[], bContinuesPreviousDay=False, bOncePerSlot=False,
                         bStartNextOnSuccess=False) | row for row in rows]
            for row in rows:
                row["Alternatives"] = [dict(TargetScope="Inherit", TargetBinding="None", Weight=1) | a for a in row["Alternatives"]]
        payload = json.dumps(rows, ensure_ascii=False, allow_nan=False)
        require(library.fill_data_table_from_json_string(dt, payload, structs[name]), f"Import failed: {name}")
        verify(dt, name, rows)
        staged[name] = dt
    for name, dt in staged.items():
        package = root + "/" + name
        require(assets.save_asset(package, only_if_is_dirty=False), f"Save failed: {package}")
        verify(assets.load_asset(package), name, data[name])
        report["tables"][name] = dict(rows=len(data[name]), verified=True, path=path(root, name),
                                      row_ids=[r["Name"] for r in data[name]])
    return staged[MASTER]


def atomic_write(file, raw):
    file.parent.mkdir(parents=True, exist_ok=True)
    with NamedTemporaryFile(dir=file.parent, delete=False) as f:
        tmp = Path(f.name)
        try:
            f.write(raw)
            f.flush()
            os.fsync(f.fileno())
        except Exception:
            f.close()
            tmp.unlink(missing_ok=True)
            raise
    try:
        tmp.replace(file)
    finally:
        tmp.unlink(missing_ok=True)


def write_report(report):
    atomic_write(REPORT, json.dumps(report, ensure_ascii=False, indent=2).encode("utf-8"))


def compile_bp(bp):
    unreal.BlueprintEditorLibrary.compile_blueprint(bp)
    require(bp.generated_class(), f"No generated class: {bp.get_name()}")
    return unreal.get_default_object(bp.generated_class())


def mode_and_slot():
    bp = assets.load_asset(MODE)
    require(bp and bp.generated_class() and
            isinstance(unreal.get_default_object(bp.generated_class()), unreal.EcoForgeGameMode),
            "Existing BP_EcoForgeGameMode is required")
    loaded = {r: assets.load_asset(r + "/" + MASTER) for r in ROOTS
              if assets.does_asset_exist(r + "/" + MASTER)}
    defaults = unreal.get_default_object(bp.generated_class())
    previous = defaults.get_editor_property(PROPERTY)
    if previous:
        current = next((r for r in ROOTS if loaded.get(r) == previous
                        and previous.get_path_name() == path(r, MASTER)), None)
        require(current, "GameMode points outside the two town slots")
    else:
        # Native AEcoForgeGameMode points at SlotA before either table exists.
        state = unreal.SystemLibrary.is_editor_property_overridden(defaults, PROPERTY)
        require(ROOTS[0] not in loaded and state == unreal.EditorPropertyValueState.DEFAULT,
                "Cannot resolve active master safely")
        current = ROOTS[0]
    return bp, previous, current


def configure(bp, master):
    bp.modify()
    cdo = unreal.get_default_object(bp.generated_class())
    cdo.modify()
    if master is None:
        # On the first import, the unresolved native SlotA soft pointer reads as None.
        # Restoring an empty property would disable the native golden preview.
        require(unreal.SystemLibrary.reset_editor_property(cdo, PROPERTY), "Cannot restore native SlotA")
    else:
        cdo.set_editor_property(PROPERTY, master)
    actual = compile_bp(bp)
    require(actual.get_editor_property(PROPERTY) == master,
            "GameMode defaults lost on compile")


def commit(bp, previous, master, report):
    saved = False
    try:
        configure(bp, master)
        require(assets.save_loaded_asset(bp, only_if_is_dirty=False), "Cannot save GameMode")
        saved = True
        write_report({**report, "success": True})
    except Exception:
        configure(bp, previous)
        if saved:
            require(assets.save_loaded_asset(bp, only_if_is_dirty=False), "GameMode rollback failed")
        raise


def batch(data):
    raw = json.dumps(data, sort_keys=True, indent=2, ensure_ascii=False, allow_nan=False) + "\n"
    return hashlib.sha256(raw.encode()).hexdigest()[:16]


def require_edit_mode():
    # LevelEditorSubsystem.is_in_play_in_editor dereferences GUnrealEd in a Python commandlet.
    # The PIE world context covers both Play and Simulate and is safe in a headless editor.
    editor = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
    require(editor and editor.get_game_world() is None, "Stop PIE / Simulate before importing.")


def main(job=None):
    """A Studio job is a validated, private snapshot. Keep the source lock through commit."""
    active = OUTPUT / "town_active"
    lock = OUTPUT / ".town_active.lock"
    backup = OUTPUT / ".town_active.previous"
    report = dict(success=False, tables={}, game_mode=MODE)
    require_edit_mode()
    with lock.open("x"):
        pass
    try:
        require(active.exists() or not backup.exists(), "Interrupted publication")
        folder = active if active.exists() else OUTPUT / "town_golden"
        manifest, data = read_snapshot(folder)
        candidate = None
        if job is not None:
            require(re.fullmatch("[0-9a-fA-F]{32}", job), "Invalid Studio job")
            work = PROJECT / "Saved" / "NPCStudio" / job
            request = json.loads((work / "request.json").read_bytes())
            result = json.loads((work / "response.json").read_bytes())
            report["job"] = job
            require(request["op"] == "publish", "Expected a publish request")
            require(result["ok"] and request["base"] == batch(data), "Stale Studio draft. Reload.")
            candidate = work / "candidate"
            manifest, data = read_snapshot(candidate)
            require(result["batch"] == batch(data), "Studio batch mismatch")
        bp, previous, current = mode_and_slot()
        target = ROOTS[1] if current == ROOTS[0] else ROOTS[0]
        report.update(source=str(active if candidate else folder), batch_id=batch(data),
                      previous=current, target=target, master=path(target, MASTER))
        retarget(data[MASTER], manifest["slot_root"], target)
        master = stage(target, data, report)
        require_edit_mode()
        if candidate:
            # Preserve any prior backup outside of the publication lock after this job.
            if backup.exists():
                backup.rename(work / "older")
            if active.exists():
                active.rename(backup)
        try:
            if candidate:
                candidate.rename(active)
            commit(bp, previous, master, report)
        except Exception:
            if candidate:
                if active.exists():
                    active.rename(candidate)
                if backup.exists():
                    backup.rename(active)
            raise
    except Exception as exc:
        report["error"] = str(exc)
        unreal.log_error(f"[EcoForge Town] {exc}")
        write_report(report)
        raise
    finally:
        lock.unlink()
    unreal.log(f"[EcoForge Town] Verified {target}. Report: {REPORT}")


if __name__ == "__main__":
    main()
