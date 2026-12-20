"""Offline contract and failure tests. Never import an engine binary."""
import importlib.util
import json
import math
import shutil
import sys
from copy import deepcopy
from types import SimpleNamespace
from unittest.mock import Mock, call

import pytest

from town.contracts import MASTER, OBJECTS, OWNERS, ROOT, TABLES
from town.pipeline import GOLDEN
from town.studio_helpers import Book


@pytest.fixture
def scripts(monkeypatch):
    engine = Mock()
    engine.get_editor_subsystem.return_value.get_game_world.return_value = None
    monkeypatch.setitem(sys.modules, "unreal", engine)

    def load(name):
        spec = importlib.util.spec_from_file_location(name, ROOT.parent/"UE_Scripts"/(name+".py"))
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        return module

    return load("ue_import_town"), load("ue_build_town_level")


def test_snapshot_and_native_structs(scripts, tmp_path):
    imp, _ = scripts
    manifest, tables = imp.read_snapshot(GOLDEN)
    header = (ROOT.parents[1]/"Source/EcoForge/Town/TownTypes.h").read_text(encoding="utf8")
    assert list(imp.STRUCTS) == ["DT_NPCIdentities", "DT_NPCSchedules", "DT_NPCReactions", MASTER]
    for name, struct in imp.STRUCTS.items():
        assert "F"+struct == TABLES[name][1]
        if name == imp.SCHEDULE:
            assert "FNPCScheduleRow : public FNPCScheduleActivity" in header
            assert "FNPCScheduleActivity : public FTableRowBase" in header
        else:
            assert "F"+struct+" : public FTableRowBase" in header
    for name, segment in imp.SEGMENTS.items():
        assert [r["Name"] for r in tables[name]] == [
            f"{segment}{i:05d}" for i in range(1, len(tables[name]) + 1)]
    imp.retarget(tables[MASTER], manifest["slot_root"], imp.ROOTS[1])
    assert all(r[k].startswith(imp.ROOTS[1]+"/") for r in tables[MASTER] for k in imp.REFS)
    imp.retarget(tables[MASTER], imp.ROOTS[1], imp.ROOTS[0])
    assert tables == Book.load(GOLDEN).tables
    target = tmp_path/"corrupt"
    shutil.copytree(GOLDEN, target)
    (target/(MASTER+".json")).write_bytes(b"[]")
    with pytest.raises(RuntimeError, match="SHA-256"):
        imp.read_snapshot(target)


def test_readback_reaction_order_flags_text_and_rows(scripts):
    imp, _ = scripts
    rows = imp.read_snapshot(GOLDEN)[1][MASTER]
    rows[1]["Reactions"][1]["bEnabled"] = False
    output = deepcopy(rows)
    output[1]["Reactions"] = ['(ReactionId="400001",bEnabled=True)',
                              '(ReactionId="400004",bEnabled=False)']
    imp.check_master(rows, output[::-1])
    output[1]["Reactions"].reverse()
    with pytest.raises(RuntimeError, match="order"):
        imp.check_master(rows, output)
    output = deepcopy(rows)
    output[1]["Reactions"][1]["bEnabled"] = True
    with pytest.raises(RuntimeError, match="bEnabled"):
        imp.check_master(rows, output)
    output[1]["Reactions"][1]["bEnabled"] = 0
    with pytest.raises(RuntimeError, match="boolean"):
        imp.check_master(rows, output)
    for keys in ([], [r["Name"] for r in rows[:-1]]+["Injected"]):
        imp.library.get_data_table_row_names.return_value = keys
        with pytest.raises(RuntimeError, match="row mismatch"):
            imp.verify(None, MASTER, rows)


@pytest.mark.parametrize("current", [0, 1])
def test_slot_switch_and_report(scripts, tmp_path, monkeypatch, current):
    imp, _ = scripts
    monkeypatch.setattr(imp, "OUTPUT", tmp_path)
    monkeypatch.setattr(imp, "REPORT", tmp_path/"report.json")
    book = Book.load(GOLDEN)
    book.save(tmp_path/("town_active" if current else "town_golden"))
    bp = Mock()
    monkeypatch.setattr(imp, "mode_and_slot", lambda: (bp, "previous", imp.ROOTS[current]))
    configure = Mock()
    monkeypatch.setattr(imp, "configure", configure)
    imp.assets.save_loaded_asset.return_value = True
    created = {}

    def create(package, cls, factory):
        dt = Mock()
        dt.get_editor_property.return_value = imp.unreal.load_object.return_value
        created[dt] = package
        return dt

    def fill(dt, raw, struct):
        dt.rows = json.loads(raw)
        return True

    monkeypatch.setattr(imp, "create", create)
    imp.assets.load_asset.side_effect = lambda p: next(dt for dt, package in created.items() if package == p)
    imp.library.fill_data_table_from_json_string.side_effect = fill
    imp.library.get_data_table_row_names.side_effect = lambda dt: [r["Name"] for r in dt.rows]
    imp.library.export_data_table_to_json_string.side_effect = lambda dt: json.dumps(dt.rows)
    imp.main()
    target = imp.ROOTS[1-current]
    assert list(created.values()) == [target+"/"+name for name in imp.STRUCTS]
    record = json.loads(imp.REPORT.read_bytes())
    assert record["success"] and record["batch_id"] == book.batch
    assert record["previous"] == imp.ROOTS[current] and record["target"] == target
    assert record["tables"][MASTER]["row_ids"] == book.manifest.npcs
    configure.assert_called_once_with(bp, list(created)[-1])


def test_rejected_stage_no_switch_or_cleanup(scripts, tmp_path, monkeypatch):
    imp, _ = scripts
    monkeypatch.setattr(imp, "OUTPUT", tmp_path)
    monkeypatch.setattr(imp, "REPORT", tmp_path/"failure.json")
    shutil.copytree(GOLDEN, tmp_path/"town_golden")
    shutil.copytree(GOLDEN, tmp_path/"town_active")
    (tmp_path/"town_active"/"DT_NPCSchedules.json").unlink()
    commit = Mock()
    monkeypatch.setattr(imp, "commit", commit)
    with pytest.raises(FileNotFoundError):
        imp.main()
    assert not json.loads(imp.REPORT.read_bytes())["success"]
    commit.assert_not_called()
    imp.assets.delete_asset.assert_not_called()


@pytest.mark.parametrize("failure", ["compile", "save", "report"])
def test_rollback(scripts, monkeypatch, failure):
    imp, _ = scripts
    imp.unreal.get_default_object.return_value.get_editor_property.return_value = "old_class"
    configure = Mock(side_effect=[RuntimeError("compile") if failure == "compile" else None, None])
    monkeypatch.setattr(imp, "configure", configure)
    imp.assets.save_loaded_asset.side_effect = [failure != "save", True]
    monkeypatch.setattr(imp, "write_report", Mock(side_effect=OSError("report")))
    bp = Mock()
    with pytest.raises((RuntimeError, OSError)):
        imp.commit(bp, "old_master", "new_master", {})
    configure.assert_called_with(bp, "old_master")
    if failure in ("save", "compile"):
        imp.assets.delete_asset.assert_not_called()


def test_scene_inventory_collision_and_routes(scripts):
    _, level = scripts
    town = level.Town.__new__(level.Town)
    town.world, town.mode, town.actors = Mock(), Mock(), Mock()
    town.world.get_world_settings.return_value.get_editor_property.return_value = town.mode
    town.stops = {"PlayerStart": level.START, "EastGate": level.GATE}
    town.stands = {}
    town.targets = {}
    town.mats = {k: k for k in level.PALETTE}
    town.shapes = {k: k for k in ("Cube", "Sphere", "Cylinder", "Cone")}
    town.light = Mock()
    blockers, anchors, owners, visuals = [], [], [], {}
    loose, attached = set(), set()
    level.gameplay_tag = lambda name: name
    level.V = lambda x, y, z: SimpleNamespace(x=x, y=y, z=z)
    level.ROT = lambda **angles: SimpleNamespace(**angles)
    level.unreal.TownObjectVisualPart.side_effect = lambda: Mock()

    def record(key, x, y, z, w, d, h, shape="Cube", yaw=0, solid=False, **kwargs):
        if solid and z+h/2 > 5 and z-h/2 < 190:
            assert yaw in (0, 90)
            blockers.append((x, y, w, d) if not yaw else (x, y, d, w))
        return (shape, *(round(n, 3) for n in (x, y, z, w, d, h, yaw)))

    def spawn(cls, xyz, **kwargs):
        assert cls == level.unreal.TownWorldObject
        actor, pivot, mesh, root = Mock(), Mock(), Mock(), Mock()
        actor.get_actor_location.return_value = level.V(*xyz)
        mesh.get_attach_parent.return_value = pivot
        mesh.get_num_materials.return_value = 1
        actor.get_editor_property.side_effect = {"VisualMesh": mesh, "DoorPivot": pivot, "Root": root}.get
        actor.set_editor_properties.side_effect = anchors.append

        def assign(name, value):
            if name == "OwnerTag":
                owners.append(value)
                return
            assert name == "VisualParts"
            anchor = actor.set_editor_properties.call_args.args[0]
            specs = [part.set_editor_properties.call_args.args[0] for part in value]
            visuals[anchor["DisplayName"]] = anchor["ObjectTag"], specs
            components = []
            for spec in specs:
                loc, scale = spec["RelativeLocation"], spec["RelativeScale"]
                assert spec["Material"] in town.mats and spec["Mesh"] in town.shapes
                key = record(spec["Material"], xyz[0]+loc.x, xyz[1]+loc.y, xyz[2]+loc.z,
                             100*scale.x, 100*scale.y, 100*scale.z, spec["Mesh"],
                             spec["RelativeRotation"].yaw, spec["bSolidCollision"])
                assert key not in attached
                attached.add(key)
                component = Mock()
                component.get_attach_parent.return_value = root
                components.append(component)
            actor.get_components_by_class.return_value = components

        actor.set_editor_property.side_effect = assign
        return actor

    town.spawn = spawn
    town.piece = lambda *args, **kwargs: loose.add(record(*args, **kwargs))
    for step in (town.ground, town.smithy, town.tavern, town.homes, town.outskirts):
        step()
    assert len(anchors) == 26 and len(town.stops) == 28 and len(town.stands) == 52
    assert town.stops["酒馆大门"] == (900 + level.DOOR_STAND_OFFSET, 0)
    assert {a["ObjectTag"] for a in anchors} == set(OBJECTS)
    assert set(owners) == set(OWNERS)
    assert sum(a["bIsDoor"] for a in anchors) == 1
    for tag, count, slots in [("World.PatrolPoint.Town", 6, 4), ("World.WalkPoint.Town", 4, 4),
                              ("Interact.TavernSeat", 4, 1)]:
        assert [(a["SequenceIndex"], a["MaxSlots"]) for a in anchors if a["ObjectTag"] == tag] == [
            (i, slots) for i in range(count)]
    assert len(visuals) == 14 and attached.isdisjoint(loose)
    for tag, count, minimum in [("Interact.Bed", 6, 4), ("Interact.TavernSeat", 4, 6),
                                ("Interact.Forge", 1, 25), ("Interact.BlacksmithStand", 1, 14),
                                ("Interact.TavernCounter", 1, 12), ("World.Camp.Bandit", 1, 18)]:
        groups = [parts for kind, parts in visuals.values() if kind == tag]
        assert len(groups) == count
        for parts in groups:
            assert len(parts) >= minimum
            if tag == "Interact.TavernSeat":
                assert len(parts) == 6 and not any(p["bSolidCollision"] for p in parts)
            elif tag != "World.Camp.Bandit":
                assert any(p["bSolidCollision"] for p in parts)
    assert math.dist(level.CAMP_POINT, level.GATE) == 1400
    def clearance(x, y):
        return min(math.hypot(max(0, abs(u-x)-w/2), max(0, abs(v-y)-d/2)) for u, v, w, d in blockers)

    for name, (x, y) in {**town.stops, **town.stands}.items():
        assert clearance(x, y) >= 45, name

    # Sample the open-door corridor, both trade stations and all beds with a pawn-sized margin.
    inside = town.stops["酒馆大门"]
    approaches = [((700, 0), inside), (town.stops["酒馆·柜台"], inside)]
    approaches.extend((inside, seat) for seat in level.TAVERN_SEATS)
    for name, (tag, parts) in visuals.items():
        x, y = town.stops[name]
        if tag in ("Interact.Forge", "Interact.BlacksmithStand", "Interact.Bed"):
            dy = -120 if any(p["bSolidCollision"] and p["RelativeLocation"].y > 0 for p in parts) else 120
            approaches.append(((x, y+dy), (x, y)))
    for (x, y), (u, v) in approaches:
        steps = math.ceil(math.hypot(u-x, v-y) / 5)
        for i in range(steps+1):
            assert clearance(x+(u-x)*i/steps, y+(v-y)*i/steps) >= 43, (x, y, u, v, i)
    route = level.unreal.NavigationSystemV1.find_path_to_location_synchronously.return_value
    route.is_partial.return_value = True
    with pytest.raises(RuntimeError, match="No complete route"):
        town.route("a", level.START, "b", level.GATE)
    route.is_partial.return_value = False
    route.get_editor_property.return_value = [SimpleNamespace(x=0, y=2500)]
    town.route("a", level.START, "b", level.GATE)
    town.route_ignore, town.checked_segments = [], set()
    town.swept = Mock(return_value=True)
    with pytest.raises(RuntimeError, match="VisualParts blocked"):
        town.verify_route("a", level.START, "b", level.GATE)
    town.swept.assert_called_once_with(level.START, level.GATE, [])

def test_showcase_numeric_spawners(scripts):
    _, level = scripts
    town = level.Town.__new__(level.Town)
    town.world = Mock()
    town.mode = object()
    settings = town.world.get_world_settings.return_value
    settings.get_editor_property.return_value = town.mode
    spawners = []
    from collections import defaultdict
    town.targets = defaultdict(Mock)

    def spawn(kind, location, **kwargs):
        if kind == level.unreal.PlayerStart:
            raise StopIteration
        assert kind == level.unreal.TownNPCSpawner
        settings.set_editor_property.assert_called_once_with("default_game_mode", town.mode)
        actor = Mock()
        spawners.append((kwargs["label"], actor))
        return actor

    town.spawn = spawn
    with pytest.raises(StopIteration):
        town.finish()
    rows = Book.load(GOLDEN).tables[MASTER]
    assert len(spawners) == len(rows) == 8
    for (label, actor), row in zip(spawners, rows, strict=True):
        assert label == "NPCSpawner_" + row["Name"] + "_" + row["DisplayName"].replace("·", "_")
        expected = [call.set_editor_property("NPCId", row["Name"])]
        homes = {"100001": "铁匠铺·床铺", "100002": "学徒屋·小安床铺", "100003": "居民屋A·老陈家",
                 "100004": "居民屋B·阿花家", "100006": "酒馆·老板床铺"}
        if row["Name"] in homes:
            bindings = {"HomeBed": town.targets[homes[row["Name"]]].get_editor_property.return_value}
            if row["Name"] == "100001":
                bindings["WorkForge"] = town.targets["铁匠铺·锻造炉"].get_editor_property.return_value
            expected.append(call.set_editor_property("BindingIds", bindings))
        assert actor.method_calls == expected + [call.refresh_editor_marker()]


def test_import_rejects_map_binding_before_writes(scripts):
    imp, _ = scripts
    data = Book.load(GOLDEN).tables
    data[imp.SCHEDULE][0]["TargetBinding"] = "33613942D38743BEA214CC889ED21994"
    with pytest.raises(RuntimeError, match="Invalid Spawner slot"):
        imp.stage(imp.ROOTS[0], data, {})
    imp.assets.save_asset.assert_not_called()


def test_refuse_pie_before_writes(scripts):
    imp, _ = scripts
    imp.unreal.get_editor_subsystem.return_value.get_game_world.return_value = object()
    with pytest.raises(RuntimeError, match="PIE"):
        imp.main()
    imp.assets.save_loaded_asset.assert_not_called()
    imp.assets.save_asset.assert_not_called()


def test_retired_studio_reimport_cannot_switch_slots(scripts, tmp_path, monkeypatch):
    imp, _ = scripts
    monkeypatch.setattr(imp, "PROJECT", tmp_path)
    monkeypatch.setattr(imp, "OUTPUT", tmp_path / "output")
    monkeypatch.setattr(imp, "REPORT", tmp_path / "report.json")
    base = Book.load(GOLDEN)
    base.save(imp.OUTPUT / "town_active")
    job = "a" * 32
    work = tmp_path / "Saved/NPCStudio" / job
    work.mkdir(parents=True)
    (work / "request.json").write_text(json.dumps(dict(op="published")))
    (work / "response.json").write_text(json.dumps(dict(ok=True, batch=base.batch)))
    monkeypatch.setattr(imp, "mode_and_slot", Mock())
    with pytest.raises(RuntimeError, match="Expected a publish request"):
        imp.main(job)
    imp.mode_and_slot.assert_not_called()
    assert not (imp.OUTPUT / ".town_active.lock").exists()


def test_failed_studio_commit_restores_source(scripts, tmp_path, monkeypatch):
    imp, _ = scripts
    out = tmp_path / "output"
    monkeypatch.setattr(imp, "PROJECT", tmp_path)
    monkeypatch.setattr(imp, "OUTPUT", out)
    monkeypatch.setattr(imp, "REPORT", tmp_path / "report.json")
    base = Book.load(GOLDEN)
    base.save(out / "town_active")
    unit = base.unit("100001")
    unit.draft["displayName"] = "另一个名字"
    changed = base.edit(unit)
    job = "f" * 32
    work = tmp_path / "Saved/NPCStudio" / job
    changed.save(work / "candidate")
    (work / "request.json").write_text(json.dumps(dict(base=base.batch, op="publish")))
    (work / "response.json").write_text(json.dumps(dict(ok=True, batch=changed.batch)))
    monkeypatch.setattr(imp, "mode_and_slot", lambda: (Mock(), "previous", imp.ROOTS[0]))
    monkeypatch.setattr(imp, "stage", Mock())
    monkeypatch.setattr(imp, "commit", Mock(side_effect=RuntimeError("commit failed")))
    with pytest.raises(RuntimeError, match="commit failed"):
        imp.main(job)
    assert Book.load(out / "town_active").batch == base.batch
    assert Book.load(work / "candidate").batch == changed.batch
    assert not (out / ".town_active.lock").exists()


def test_grants_reject_passive_action_and_bad_parameter_before_writing(scripts):
    imp, _ = scripts
    for target in ("schedule", "reaction", "parameter"):
        _, tables = imp.read_snapshot(GOLDEN)
        if target == "parameter":
            identity = tables[imp.IDENTITY][0]
            identity["GrantedAbilities"].append(dict(TagName="Ability.Disguise",
                                                       Parameters=[dict(Key="TargetFaction", Value=identity["Faction"])]))
        else:
            row = tables[imp.SCHEDULE if target == "schedule" else imp.REACTIONS][0]
            row["RequiredAbilityTag"]["TagName"] = "Ability.Disguise"
        with pytest.raises(RuntimeError, match="Expected active ability|伪装阵营"):
            imp.stage(imp.ROOTS[1], tables, {})
    imp.library.fill_data_table_from_json_string.assert_not_called()
    imp.assets.save_asset.assert_not_called()


def test_grant_parameter_readback_detects_silent_loss(scripts):
    imp, _ = scripts
    source = dict(Name="200001", Faction="Town", GrantedAbilities=[
        dict(TagName="Ability.Disguise", Parameters=[dict(Key="TargetFaction", Value="Bandit")])])
    native = imp.native_identity(source, {"Ability.Disguise": dict(GrantParameters=[
        dict(Key="TargetFaction", Type="Enum", Options=["Town", "Bandit"])])})
    imp.library.get_data_table_row_names.return_value = [source["Name"]]
    imp.library.export_data_table_to_json_string.return_value = json.dumps([native])
    imp.verify(None, imp.IDENTITY, [source])
    native["GrantedAbilities"][0]["Parameters"] = []
    imp.library.export_data_table_to_json_string.return_value = json.dumps([native])
    with pytest.raises(RuntimeError, match="GrantedAbilities differs"):
        imp.verify(None, imp.IDENTITY, [source])


def test_reject_changed_preset_on_ue_readback(scripts):
    imp, _ = scripts
    rows = [{"Name": "200001", "VisualPreset": "Knight"}, {"Name": "200002"}]
    imp.library.get_data_table_row_names.return_value = ["200001", "200002"]
    actual = [rows[0], {"Name": "200002", "VisualPreset": "None"}]
    imp.library.export_data_table_to_json_string.return_value = json.dumps(actual)
    imp.verify(None, imp.IDENTITY, rows)
    actual[0] = dict(rows[0], VisualPreset="Mage")
    imp.library.export_data_table_to_json_string.return_value = json.dumps(actual)
    with pytest.raises(RuntimeError, match="200001.VisualPreset differs"):
        imp.verify(None, imp.IDENTITY, rows)


def test_overnight_once_import_without_alternatives(scripts):
    imp, _ = scripts
    rows = [dict(Name="300001", NPCId="100001", StartMinute=0, EndMinute=240,
                 bContinuesPreviousDay=True, bOncePerSlot=True),
            dict(Name="300002", NPCId="100001", StartMinute=1380, EndMinute=1440, bOncePerSlot=True)]
    imp.check_weighted_schedule(rows)
    rows[1]["bOncePerSlot"] = False
    with pytest.raises(RuntimeError, match="Overnight activities differ"):
        imp.check_weighted_schedule(rows)
    rows[0]["bOncePerSlot"] = 1
    with pytest.raises(RuntimeError, match="Invalid bOncePerSlot"):
        imp.check_weighted_schedule(rows)


def test_verify_candidate_and_reject_invalid_snapshot(scripts):
    imp, _ = scripts
    _, tables = imp.read_snapshot(GOLDEN)
    block = tables[imp.SCHEDULE][0]
    extra = {k: block[k] for k in ("ActivityLabel", "RequiredAbilityTag", "TargetObjectTag", "bUseOwnerFilter")}
    extra.update(Weight=3, TargetBinding="NewBed")
    block.update(Weight=7, Alternatives=[extra], bContinuesPreviousDay=False)
    saved = deepcopy(block)
    imp.library.get_data_table_row_names.return_value = [block["Name"]]
    imp.library.export_data_table_to_json_string.side_effect = lambda dt: json.dumps([saved])
    imp.verify(Mock(), imp.SCHEDULE, [block])
    saved["bOncePerSlot"] = True
    with pytest.raises(RuntimeError, match="bOncePerSlot differs"):
        imp.verify(Mock(), imp.SCHEDULE, [block])
    block["bOncePerSlot"] = True
    imp.verify(Mock(), imp.SCHEDULE, [block])
    saved["Alternatives"][0]["Weight"] = 9
    with pytest.raises(RuntimeError, match="Alternatives differ"):
        imp.verify(Mock(), imp.SCHEDULE, [block])
    extra["Weight"] = 0
    with pytest.raises(RuntimeError, match="Invalid weight"):
        imp.stage("unused", tables, {})
    extra.update(Weight=1, TargetBinding="33613942D38743BEA214CC889ED21994")
    with pytest.raises(RuntimeError, match="Invalid Spawner slot"):
        imp.stage("unused", tables, {})
    imp.assets.save_asset.assert_not_called()

def test_success_continuation_preflight_and_readback(scripts):
    imp,_ = scripts
    rows = [dict(Name="300001", NPCId="100001", StartMinute=0, EndMinute=240,
                 bContinuesPreviousDay=True, bOncePerSlot=True, bStartNextOnSuccess=True),
            dict(Name="300002", NPCId="100001", StartMinute=240, EndMinute=1380),
            dict(Name="300003", NPCId="100001", StartMinute=1380, EndMinute=1440,
                 bOncePerSlot=True, bStartNextOnSuccess=True)]
    imp.check_weighted_schedule(rows)
    rows[-1]["bStartNextOnSuccess"] = False
    with pytest.raises(RuntimeError, match="Overnight"):
        imp.check_weighted_schedule(rows)
    rows[-1]["bStartNextOnSuccess"] = True
    rows[1]["bOncePerSlot"] = True
    with pytest.raises(RuntimeError, match="continuous slot"):
        imp.check_weighted_schedule(rows)
    rows[1]["bOncePerSlot"] = False
    rows[0]["bStartNextOnSuccess"] = 1
    with pytest.raises(RuntimeError, match="Invalid bStartNextOnSuccess"):
        imp.check_weighted_schedule(rows)
    # Mirror current UE export explicitly. A local legacy golden bundle may omit
    # Weight, Alternatives and the default booleans; it is not a native readback.
    row = dict(Name="300001", Weight=1, Alternatives=[], TargetScope="Inherit", TargetBinding="None",
               bContinuesPreviousDay=False, bOncePerSlot=True, bStartNextOnSuccess=True)
    imp.library.get_data_table_row_names.return_value = [row["Name"]]
    imp.library.export_data_table_to_json_string.side_effect = lambda dt: json.dumps([row])
    imp.verify(Mock(), imp.SCHEDULE, [row])
    imp.library.export_data_table_to_json_string.side_effect = lambda dt: json.dumps([dict(row, bStartNextOnSuccess=False)])
    with pytest.raises(RuntimeError, match="bStartNextOnSuccess differs"):
        imp.verify(Mock(), imp.SCHEDULE, [row])
