"""Shared authoring / review evidence and schedule round-trips, without model or UE calls."""
from copy import deepcopy
from unittest.mock import Mock

import pytest
from pydantic import ValidationError

import ability_studio
import editor_studio
from town import ability_sources, independent_review, studio_skill
from town.contracts import ABILITY_ROWS, SCHEDULE, TownNPCSemanticDraft, build_town_draft_json_schema
from town.pipeline import build_golden_town
from town.studio_helpers import Book
from town.validator import Rejected, validate_bundle


@pytest.fixture
def book(tmp_path, monkeypatch):
    root = tmp_path / "source"
    assert build_golden_town(root).published
    monkeypatch.setattr(editor_studio, "ACTIVE", root)
    return Book.load(root)


def slot(start, end, once=False, follow=False):
    return dict(start=start, end=end, activityLabel="活动", requiredAbility="Ability.Move",
                useOwnerFilter=False, targetBinding="", targetObject="World.WalkPoint.Town",
                oncePerSlot=once, startNextOnSuccess=follow)


def test_success_option_is_per_slot_and_strict():
    models = build_town_draft_json_schema()["$defs"]
    assert "startNextOnSuccess" in models["ScheduleDraft"]["required"]
    assert "startNextOnSuccess" not in models["ActivityDraft"]["properties"]


@pytest.mark.parametrize("wrap", [True, False])
def test_success_setting_roundtrip_and_midnight_consistency(book, tmp_path, wrap):
    u = book.unit("100001")
    timed = slot(1260, 360 if wrap else 1440, True, True)
    u.draft["schedule"] = [slot(360 if wrap else 0, 1260), timed]
    edited = book.edit(u)
    edited.save(tmp_path/"candidate")
    loaded = Book.load(tmp_path/"candidate")
    restored = loaded.unit(u.entity)
    assert len(restored.draft["schedule"]) == 2
    assert restored.draft["schedule"][-1]["startNextOnSuccess"] is True
    assert loaded.edit(restored).tables == edited.tables
    owned = [r for r in loaded.tables[SCHEDULE] if r["NPCId"] == u.entity]
    assert sum(bool(r["bStartNextOnSuccess"]) for r in owned) == (2 if wrap else 1)
    if wrap:
        owned[0]["bStartNextOnSuccess"] = False
        assert "INVALID_CONTINUATION" in {issue.code for issue in validate_bundle(loaded.tables).errors}


@pytest.mark.parametrize("schedule", [
    [slot(0, 100, False, True), slot(100, 1440)],
    [slot(0, 100, True, True), slot(100, 300, True), slot(300, 1440)],
    [slot(0, 1440, True, True)],
    [slot(1200, 300, True, True), slot(300, 1200, True)],
])
def test_bad_continuations_are_rejected(book, schedule):
    u = book.unit("100001")
    u.draft["schedule"] = schedule
    with pytest.raises(Rejected, match="INVALID_SUCCESS_CONTINUATION"):
        book.edit(u)


def test_legacy_mixed_rows_preserve_bytes(book):
    snap = deepcopy(book.tables)
    for row in snap[SCHEDULE]:
        row.pop("bStartNextOnSuccess", None)
    old = Book(snap, book.report)
    for k in old.manifest.npcs:
        assert old.edit(old.unit(k)).tables == snap
    u = old.unit("100001")
    u.draft["schedule"][0]["startNextOnSuccess"] = "false"
    with pytest.raises(ValidationError):
        TownNPCSemanticDraft.model_validate(u.draft)


def test_shared_skill_covers_native_sources_without_allowing_arbitrary_names():
    all_native = studio_skill.npc_author_context({"request": "所有能力"})["nativeAbilities"]
    assert len(all_native) == len([r for r in ABILITY_ROWS if not r["Steps"]])
    for card in all_native.values():
        assert card["implementation"] == "native" and card["behavior"]
        assert "steps" not in card
    assert studio_skill.type_aliases()["Bed"] == "Interact.Bed"
    assert "HomeBed" not in studio_skill.type_aliases()
    src = ability_sources.native_implementation(ability_sources.NATIVE, bindings=True, schedule=True)
    assert "bOpenDoor = false" in src["FNPCAbilityContext::bOpenDoor"]
    assert "DoorNeedsOpen" in src["reactionDoorDirection"]
    assert "TryOperateDoor" in src["UNPCAbility_DoorControl::Arrived"]
    assert "NextContinuousSlot" in src["UNPCBehaviorSchedulerComponent::StartNextSlot"]
    assert "FTownObjectQuery::RoleTag" in src
    with pytest.raises(ValueError):
        ability_sources.native_implementation({"../arbitrary"})
    assert "TryOperateDoor" not in str(studio_skill.npc_author_context({"request":"定点移动"})["nativeCpp"])


def test_skill_and_native_evidence_in_both_npc_passes(book, tmp_path, monkeypatch):
    prompt = "安排外来顾客去茶馆关门一次，然后散步。"
    req = editor_studio.run({"op":"load"}, tmp_path)["blank"]
    draft = dict(req["draft"], displayName="测试来访者", specialAbilities=["Ability.Patrol","Ability.DoorControl"],
                 schedule=[dict(slot(0, 780), requiredAbility="Ability.Patrol"),
                           dict(slot(780, 840, True, True), requiredAbility="Ability.DoorControl",
                                targetObject="Interact.TavernDoor", targetScope="HomeTown"),
                           dict(slot(840, 1440), requiredAbility="Ability.Patrol")])
    author = Mock(return_value=dict(draft=draft, reply=dict(status="full", satisfied=["自评私有文字"], gaps=[], alternatives=[])))
    monkeypatch.setattr(editor_studio.PROVIDERS["codex"], "_request", author)
    reviewer = Mock()
    reviewer._request.side_effect = lambda d, _: dict(findings=[
        dict(number=item["number"], verdict="external", evidence=["Ability.DoorControl"], reason="确认店门开启且可达")
        for item in d["clauses"]])
    monkeypatch.setattr(independent_review, "new_reviewer", lambda _:reviewer)
    r = editor_studio.run(dict(**req, op="generate", base=book.batch, prompt=prompt,
                               provider="codex", faction="Town"), tmp_path)
    p, q = author.call_args.args[0], reviewer._request.call_args.args[0]
    for ctx in (p,q):
        assert ctx["request"] == prompt
        assert "startNextOnSuccess" in ctx["constraints"]
        assert studio_skill.revision() in ctx["constraints"]
        assert "UNPCAbility_DoorControl::Step" in ctx["nativeCpp"]
        assert ctx["typeAliases"]["Bed"] == "Interact.Bed"
    assert q["facts"]["Ability.DoorControl"] == dict(p["nativeAbilities"]["Ability.DoorControl"],
                                                     blockedBy=q["facts"]["Ability.DoorControl"]["blockedBy"])
    assert q["facts"]["Ability.Patrol"]["implementation"] == "program"
    assert q["facts"]["时段2"]["startNextOnSuccess"]
    assert r["independentReview"]["status"] == "conditional"
    assert "自评私有文字" not in str(q) and "cpp" not in str(r).lower()
    assert r["skillRevision"] == studio_skill.revision()
    assert "skillRevision" not in r["unit"] and book.batch == Book.load(editor_studio.ACTIVE).batch


def test_ability_passes_get_same_skill_and_only_selected_cpp(tmp_path, monkeypatch):
    reviewer = Mock()
    reviewer._request.return_value = dict(findings=[
        dict(number=1, verdict="met", evidence=["步骤1"], reason="实际等待两秒")])
    monkeypatch.setattr(independent_review, "new_reviewer", lambda _:reviewer)
    model = Mock()
    model._request.side_effect = [
        dict(actions=["Wait"], unsupported=""),
        dict(status="full", summary="自评内容", gaps=[],
             steps=[dict(Op="Wait", Arg="", Seconds=2, OnFailure=0, Limit=0)])]
    r = ability_studio.generate_reviewed(dict(provider="codex",prompt="等两秒",
        actions=["Wait","SetDoor"],hints={"Wait":"等待","SetDoor":"关门"}),tmp_path,model)
    a,b = [call.args[0] for call in model._request.call_args_list]
    c = reviewer._request.call_args.args[0]
    for ctx in (a,b,c):
        assert r["skillRevision"] in ctx["constraints"] and "startNextOnSuccess" in ctx["constraints"]
    assert "cpp" not in a and b["cpp"] == c["cpp"]
    assert "ATownWorldObject::TryOperateDoor" not in b["cpp"]
    assert "自评内容" not in str(c)
    assert r["independentReview"]["status"] == "passed"


def test_missing_skill_fails_closed(tmp_path, monkeypatch):
    studio_skill.sections.cache_clear()
    monkeypatch.setattr(studio_skill, "SKILL", tmp_path/"SKILL.md")
    with pytest.raises(ValueError, match="缺失"):
        studio_skill.instructions()
    (tmp_path/"SKILL.md").write_text("## 通用\nunrelated",encoding="utf8")
    with pytest.raises(ValueError, match="缺少"):
        studio_skill.instructions()
    studio_skill.sections.cache_clear()
