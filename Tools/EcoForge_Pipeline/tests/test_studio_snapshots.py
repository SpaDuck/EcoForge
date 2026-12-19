"""Data-level regressions shared by NPC Studio and offline candidate generation."""
from copy import deepcopy
from pathlib import Path

import pytest

from town import compiler, studio_helpers as studio
from town.compiler import read_bundle
from town.contracts import IDENTITIES, MASTER, REACTIONS
from town.pipeline import GOLDEN
from town.studio_helpers import Book
from town.validator import Rejected

NPC = "100002"
NEW = "100009"
FLEE, FORGE = "400001", "400004"


@pytest.mark.parametrize("exists", [False, True])
def test_only_ue_can_promote_to_active(tmp_path, monkeypatch, exists):
    target = tmp_path / "town_active"
    book = Book.load(GOLDEN)
    unit = studio.manual(NEW, "Town")
    unit.draft["displayName"] = "测试新居民"
    current = book.edit(unit)
    if exists:
        current.save(target)
    monkeypatch.setattr(compiler, "ACTIVE", target)
    for path in (target, tmp_path / "old" / ".." / "town_active", target / "candidate"):
        with pytest.raises(ValueError, match="NPC Studio"):
            book.save(path)
        with pytest.raises(ValueError, match="NPC Studio"):
            compiler.publish_bundle(book.tables, path)
    assert target.exists() == exists
    if exists:
        assert Book.load(target).tables == current.tables
    assert not (target / "candidate").exists()
    assert not (tmp_path / ".town_active.previous").exists()
    book.save(tmp_path / "candidate")
    assert Book.load(tmp_path / "candidate").batch == book.batch


def test_reorder_disable_and_reject_incompatible_reaction(tmp_path):
    book = Book.load(GOLDEN)
    unit = book.unit(NPC)
    assert unit.order == [FLEE, FORGE]
    unit.change(FLEE, 1)
    unit.change(FLEE, "toggle")
    saved = book.edit(unit)
    saved.save(tmp_path / "draft")
    assert Book.load(tmp_path / "draft").unit(NPC) == unit
    assert unit.order == [FORGE, FLEE] and unit.paused == {FLEE}
    unit.change(FLEE, "remove")
    assert unit.order == [FORGE] and not unit.paused
    unit.change("400002", "mount")
    with pytest.raises(Rejected, match="MISSING_REQUIRED_ABILITY"):
        saved.edit(unit)
    assert Book.load(tmp_path / "draft").tables == saved.tables


def test_edit_clone_and_delete_without_mutating_source(tmp_path):
    book = Book.load(GOLDEN)
    unit = book.unit(NPC)
    unit.draft.update(displayName="试作学徒", baseMoveSpeed=277.)
    edited = book.edit(unit)
    edited.save(tmp_path / "draft")
    assert Book.load(tmp_path / "draft").unit(NPC) == unit
    clone = deepcopy(unit)
    clone.entity = edited.next_id("Town")
    assert clone.entity == NEW
    created = edited.edit(clone)
    assert created.unit(NEW).draft["schedule"] == unit.draft["schedule"]
    assert created.checked(created.without(NEW)).tables == edited.tables
    unit.draft["schedule"][0]["end"] = 361
    with pytest.raises(Rejected, match="SCHEDULE_OVERLAP"):
        edited.edit(unit)
    assert book.tables == Book.load(GOLDEN).tables


def test_passive_parameters_are_opt_in():
    book = Book.load(GOLDEN)
    unit = book.unit("100007")
    unit.draft["specialAbilities"].append("Ability.Disguise")
    unit.draft["abilityParameters"] = [dict(ability="Ability.Disguise", key="TargetFaction", value="Town")]
    masked = book.edit(unit)
    restored = masked.unit(unit.entity)
    assert restored.draft["abilityParameters"] == unit.draft["abilityParameters"]
    restored.draft["specialAbilities"].remove("Ability.Disguise")
    restored.draft["abilityParameters"] = []
    assert not masked.edit(restored).unit(unit.entity).draft["abilityParameters"]


@pytest.mark.parametrize("fault,domain", [("ability", "reactions"), ("schedule", "schedule")])
def test_mock_repair_only_changes_the_rejected_domain(fault, domain):
    book = Book.load(GOLDEN)
    result, updated = studio.generate(book, NEW, "新增一名住客", "mock", faction="Town")
    assert result.published and updated.unit(NEW).draft["ownerTag"] == "Owner.Guest"
    result, repaired = studio.generate(updated, NEW, "继续编辑", "mock", fault=fault)
    assert result.published and repaired.report.valid
    audit = result.runs[0]["repair"]
    assert audit["diff"] and audit["domain"] == domain
    hashes = audit["unchanged_sha256"]
    assert len(hashes) == 2 and all(h["before"] == h["after"] for h in hashes.values())


def test_full_roundtrip_midnight_and_library(tmp_path):
    book = Book.load(GOLDEN)
    expected = deepcopy(book.tables)
    for identity in expected[IDENTITIES]:
        identity.pop("SpawnObjectTag", None)
    for npc in book.manifest.npcs:
        assert book.edit(book.unit(npc)).tables == expected
    unit = book.unit(NPC)
    first, second, _ = unit.draft["schedule"]
    unit.draft["schedule"] = [dict(first, start=1200, end=360), dict(second, start=360, end=1200)]
    unit.paused.add(FLEE)
    saved = book.edit(unit)
    assert len(saved.unit(NPC).draft["schedule"]) == 3
    updated = saved.edit_reaction(dict(book.library[FLEE], reactionId="400009"))
    assert len(updated.tables[REACTIONS]) == 9
    with pytest.raises(Rejected, match="MISSING_REQUIRED_ABILITY"):
        saved.edit_reaction(dict(book.library[FLEE], requiredAbility="Ability.Combat"), FLEE)
    target = tmp_path/"snapshot"
    for snapshot in (book, saved):
        snapshot.save(target)
        assert read_bundle(target)[1] == snapshot.tables
    with pytest.raises(ValueError, match="其他会话"):
        updated.save(target, expected=book.batch)
    assert Book.load(target).unit(NPC).paused == {FLEE}


def test_publish_rollback(tmp_path, monkeypatch):
    book = Book.load(GOLDEN)
    target = tmp_path / "town_active"
    book.save(target)
    unit = book.unit(NPC)
    unit.draft["displayName"] = "未提交的修改"
    original = Path.rename

    def fail_stage(path, dest):
        if path.name == "snapshot" and dest == target:
            raise PermissionError("locked")
        return original(path, dest)

    monkeypatch.setattr(Path, "rename", fail_stage)
    with pytest.raises(PermissionError):
        book.edit(unit).save(target)
    assert Book.load(target).tables == book.tables
    assert not (tmp_path / ".town_active.lock").exists()


def test_faction_change_preserves_keys():
    book = Book.load(GOLDEN)
    unit = book.unit(NPC)
    unit.draft["faction"] = "Bandit"
    unit.draft["reactionIds"] = []
    updated = book.edit(unit)
    assert updated.manifest.npcs == book.manifest.npcs
    assert updated.unit(NPC).draft["schedule"] == unit.draft["schedule"]


def test_weighted_edit_round_trip(tmp_path):
    book = Book.load(GOLDEN)
    unit = book.unit(NPC)
    first = unit.draft["schedule"][0]
    first.update(weight=7, alternatives=[dict(weight=3, activityLabel="休息", targetBinding="SecondBed",
                 targetObject="Interact.Bed", requiredAbility="Ability.Wait", useOwnerFilter=False)])
    book.edit(unit).save(tmp_path / "draft")
    assert Book.load(tmp_path / "draft").unit(NPC).draft["schedule"][0] == first
