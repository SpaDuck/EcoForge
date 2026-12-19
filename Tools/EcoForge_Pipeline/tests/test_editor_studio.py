"""Offline native editor protocol tests. Never write to the live bundle."""
from copy import deepcopy
import json
from unittest.mock import Mock

import pytest

import editor_studio as studio
from town.studio_helpers import Book, GOLDEN
from town.validator import Rejected


def test_first_load_builds_only_missing_golden(tmp_path, monkeypatch):
    monkeypatch.setattr(studio, "ACTIVE", tmp_path / "town_active")
    monkeypatch.setattr(studio, "GOLDEN", tmp_path / "town_golden")
    data = studio.run({"op": "load"}, tmp_path)
    assert len(data["roster"]) == 8
    assert data["batch"] == Book.load(studio.GOLDEN).batch
    assert not studio.ACTIVE.exists()
    (studio.GOLDEN / "manifest.json").write_text("invalid")
    with pytest.raises(ValueError):
        studio.run({"op": "load"}, tmp_path)


@pytest.mark.parametrize("suffix", ["previous", "lock"])
def test_interrupted_publish_never_falls_back_to_seed(tmp_path, monkeypatch, suffix):
    monkeypatch.setattr(studio, "ACTIVE", tmp_path / "town_active")
    monkeypatch.setattr(studio, "GOLDEN", tmp_path / "town_golden")
    (tmp_path / f".town_active.{suffix}").touch()
    with pytest.raises(ValueError, match="发布未完成"):
        studio.run({"op": "load"}, tmp_path)
    assert not studio.GOLDEN.exists()


@pytest.fixture
def data(tmp_path, monkeypatch):
    monkeypatch.setattr(studio, "ACTIVE", tmp_path / "active")
    # Use the current schema even if the local sample snapshot predates a migration.
    fixture = Book.load(GOLDEN)
    fixture.checked(fixture.tables).save(studio.ACTIVE)
    return studio.run({"op": "load"}, tmp_path)


@pytest.mark.parametrize("weighted", [False, True])
def test_once_per_slot_authoring_and_midnight_roundtrip(data, tmp_path, weighted):
    from town.contracts import SCHEDULE, build_town_draft_json_schema
    from town.validator import validate_bundle
    defs = build_town_draft_json_schema()["$defs"]
    assert "oncePerSlot" in defs["ScheduleDraft"]["required"]
    assert "oncePerSlot" not in defs["ActivityDraft"]["properties"]
    unit = data["roster"][2]
    activity = dict(requiredAbility="Ability.Wait", targetObject="Interact.Bed",
                    useOwnerFilter=False, targetBinding="HomeBed", activityLabel="晚间休息")
    night = dict(activity, start=1260, end=360, oncePerSlot=True)
    if weighted:
        night.update(weight=7, alternatives=[dict(activity, weight=3, activityLabel="夜间小憩")])
    unit["draft"]["schedule"] = [dict(activity, start=360, end=1260), night]
    studio.run(dict(op="publish", base=data["batch"], **unit), tmp_path)
    book = Book.load(tmp_path / "candidate")
    rows = [r for r in book.tables[SCHEDULE] if r["NPCId"] == unit["id"]]
    assert [r.get("bOncePerSlot", False) for r in rows] == [True, False, True]
    assert rows[0]["bContinuesPreviousDay"]
    assert book.unit(unit["id"]).draft["schedule"] == unit["draft"]["schedule"]
    assert book.edit(book.unit(unit["id"])).tables == book.tables
    rows[0]["bOncePerSlot"] = False
    assert "INVALID_CONTINUATION" in {e.code for e in validate_bundle(book.tables).errors}


def test_only_npc_query_program_can_omit_schedule_object(data, tmp_path, monkeypatch):
    from town.contracts import NPC_QUERIES
    unit = data["roster"][2]
    block = unit["draft"]["schedule"][0]
    block.update(requiredAbility="Ability.Wait", targetObject="", targetBinding="", useOwnerFilter=False, oncePerSlot=True)
    with pytest.raises(Rejected):
        studio.run(dict(op="validate", base=data["batch"], **unit), tmp_path)
    monkeypatch.setitem(NPC_QUERIES, "Ability.Patrol", "100001")
    block["requiredAbility"] = "Ability.Patrol"
    studio.run(dict(op="validate", base=data["batch"], **unit), tmp_path)
    block["targetBinding"] = "HomeBed"
    with pytest.raises(Rejected):
        studio.run(dict(op="validate", base=data["batch"], **unit), tmp_path)


def test_object_trigger_survives_a_standalone_reaction(data, tmp_path, monkeypatch):
    from town.contracts import NPC_QUERIES
    unit = deepcopy(data["roster"][2])
    rule = dict(data["library"]["400001"], reactionId="400010", triggerType="ObjectVacant",
                conditionObjectTag="Interact.Forge", targetObject="", targetBinding="", targetScope="Inherit",
                useOwnerFilter=False, requiredAbility="Ability.Patrol")
    unit["draft"].update(reactionIds=["400010"], customReactions=[rule])
    with pytest.raises(Rejected):
        studio.run(dict(op="validate", base=data["batch"], **unit), tmp_path)
    monkeypatch.setitem(NPC_QUERIES, "Ability.Patrol", "")
    studio.run(dict(op="publish", base=data["batch"], **unit), tmp_path)
    saved = Book.load(tmp_path / "candidate").library["400010"]
    assert saved["conditionObjectTag"] == "Interact.Forge" and saved["targetObject"] == ""
    rule["conditionObjectTag"] = ""
    with pytest.raises(Rejected):
        studio.run(dict(op="validate", base=data["batch"], **unit), tmp_path)


def test_once_request_reviews_the_final_draft(data, tmp_path, monkeypatch):
    draft = data["roster"][2]["draft"]
    reply = dict(status="full", satisfied=["保留日程"], gaps=[], alternatives=[])
    result = propose(data, tmp_path, monkeypatch, reply, draft, "每天中午只执行一次")
    assert result["reply"]["status"] == "partial"
    assert any("每时段只执行一次" in check for check in result["reply"]["checks"])


def test_generate_detached_edit_and_stage(data, tmp_path):
    base = data["batch"]
    assert len(data["roster"]) == 8
    assert data["blank"]["id"] == "100009"
    result = studio.run(dict(op="generate", base=base, provider="mock", id="100009",
                             faction="Town", prompt="新增一名住客"), tmp_path)
    unit = result["unit"]
    assert result["reply"]["status"] == "mock"
    unit["draft"]["displayName"] = "旅客·南风"
    assert not (tmp_path / "candidate").exists()
    validated = studio.run(dict(op="validate", base=base, **unit), tmp_path)
    assert not (tmp_path / "candidate").exists()
    published = studio.run(dict(op="publish", base=base, **unit), tmp_path)
    book = Book.load(tmp_path / "candidate")
    assert book.batch == published["batch"] == validated["batch"]
    assert book.unit("100009").draft["displayName"] == "旅客·南风"
    assert Book.load(studio.ACTIVE).batch == base
    assert len(book.manifest.npcs) == 9


def propose(data, job, monkeypatch, reply, draft, prompt="保持作息", *, provider="codex", npc="100003"):
    auditor = Mock()
    auditor._request.side_effect = lambda context, schema: dict(findings=[
        dict(number=c["number"], verdict="met", evidence=["身份与授予"], reason="已核对身份")
        for c in context["clauses"]])
    monkeypatch.setattr(studio.independent_review, "new_reviewer", lambda name: auditor)
    transport = Mock(return_value=dict(reply=reply, draft=draft))
    monkeypatch.setattr(studio.PROVIDERS[provider], "_request", transport)
    if provider == "openai":
        monkeypatch.setenv("OPENAI_MODEL", "fixture")
        monkeypatch.setenv("OPENAI_API_KEY", "fixture")
    request = dict(op="generate", base=data["batch"], id=npc, provider=provider,
                   faction="Town", prompt=prompt)
    (job / "request.json").write_text(json.dumps(request))
    studio.main(job)
    transport.assert_called_once()
    if json.loads((job / "response.json").read_bytes()).get("unit"):
        auditor._request.assert_called_once()
        blind, contract = auditor._request.call_args.args
        assert blind["request"] == prompt and contract["title"] == "Assessment"
        assert not set(blind) & {"reply", "summary", "gaps", "status", "checks", "alternatives", "satisfied"}
        candidate = json.loads((job / "response.json").read_bytes())["unit"]
        for i, block in enumerate(candidate["draft"]["schedule"], 1):
            assert blind["facts"][f"时段{i}"] == block
        assert blind["facts"]["反应顺序"]["paused"] == candidate["paused"]
        assert blind["references"] == transport.call_args.args[0]["referenceNPCs"]
    else:
        auditor._request.assert_not_called()
    context, schema = transport.call_args.args
    assert context["request"] == prompt and "TownUnderAttack" in context["triggers"]
    assert set(schema["required"]) == {"draft", "reply"}
    assert "missingAbilities" in schema["$defs"]["Reply"]["required"]
    assert set(schema["$defs"]["MissingAbility"]["required"]) == {"name", "requirement"}
    assert not (job / "candidate").exists()
    assert Book.load(studio.ACTIVE).batch == data["batch"]
    return json.loads((job / "response.json").read_bytes())


@pytest.mark.parametrize("provider", ["codex", "openai"])
def test_reply_does_not_enter_tables(data, tmp_path, monkeypatch, provider):
    reply = dict(status="full", satisfied=["保留完整日程"], gaps=[], alternatives=[])
    result = propose(data, tmp_path, monkeypatch, reply, data["roster"][2]["draft"], provider=provider)
    assert result["ok"] and result["reply"] == dict(**reply, missingAbilities=[], checks=[])
    assert "reply" not in result["unit"]["draft"]
    studio.run(dict(op="publish", base=data["batch"], **result["unit"]), tmp_path)
    assert Book.load(tmp_path / "candidate").batch == data["batch"]


def test_disguised_spy_round_trip_and_area(data, tmp_path):
    from town.studio_reply import review, Reply, Proposal, strict_schema
    unit = deepcopy(data["roster"][6])
    draft = unit["draft"]
    assert draft["faction"] == "Bandit" and "disguiseFaction" not in draft and not draft["abilityParameters"]
    rule = dict(data["library"]["400001"], reactionId="400010", triggerType="BanditRaidActive",
                timeWindowStart=0, timeWindowEnd=1440, extraCondition="OutsideArea", extraValue="Area.Town",
                targetObject="World.Camp.Bandit", targetScope="HomeTown", useOwnerFilter=False, targetBinding="",
                requiredAbility="Ability.Move", displayName="镇外回营")
    draft["specialAbilities"].append("Ability.Disguise")
    parameters = [dict(ability="Ability.Disguise", key="TargetFaction", value="Town")]
    draft.update(abilityParameters=parameters, reactionIds=["400010"], customReactions=[rule])
    studio.run(dict(op="publish", base=data["batch"], **unit), tmp_path)
    book = Book.load(tmp_path / "candidate")
    spy = book.unit(unit["id"])
    assert spy.draft["abilityParameters"] == parameters
    assert book.edit(spy).tables == book.tables
    assert book.library["400010"]["extraCondition"] == "OutsideArea"
    assert book.library["400010"]["extraValue"] == "Area.Town"
    schema = strict_schema(Proposal)["$defs"]
    assert "abilityParameters" in schema["TownNPCSemanticDraft"]["required"]
    assert "Ability.Disguise" in data["passive"]
    assert "Ability.Disguise" not in schema["ReactionDraft"]["properties"]["requiredAbility"]["enum"]
    assert "Ability.Disguise" not in schema["ScheduleDraft"]["properties"]["requiredAbility"]["enum"]
    reply = Reply(status="full", satisfied=["已伪装"], gaps=[], alternatives=[])
    assert review(reply, "强盗探子在攻城时不在小镇就回营地", spy, book.library, "Bandit")["status"] == "full"
    for change in ({"triggerType": "Raining"}, {"extraValue": "Area.Town.Tavern"}):
        wrong = deepcopy(book.library)
        wrong["400010"].update(change)
        result = review(reply.model_copy(), "攻城时不在小镇就回营地", spy, wrong, "Bandit")
        assert result["status"] == "partial" and "实际所在区域" in result["checks"][0]
    assert review(reply, "探子被识破时暴露身份", spy, book.library, "Bandit")["status"] == "partial"
    for invalid in ([], parameters * 2, [dict(parameters[0], value="Bandit")],
                    [dict(parameters[0], value="Elf")], [dict(parameters[0], key="Wrong")]):
        spy.draft["abilityParameters"] = invalid
        with pytest.raises(Rejected, match="INVALID_GRANT"):
            book.edit(spy)
    spy.draft["specialAbilities"].remove("Ability.Disguise")
    spy.draft["abilityParameters"] = parameters
    with pytest.raises(Rejected, match="UNGRANTED_PARAMETER"):
        book.edit(spy)
    spy.draft["abilityParameters"] = []
    assert not book.edit(spy).unit(unit["id"]).draft["abilityParameters"]


@pytest.mark.parametrize("kind,options,valid,bad", [
    ("Boolean", [], "true", "1"),
    ("Integer", [], "-36", "2147483648"),
    ("Float", [], "1.25", "nan"),
    ("Enum", ["Town", "Bandit"], "Town", "Other"),
    ("GameplayTag", ["Interact.Bed"], "Interact.Bed", "Interact.Forge"),
])
def test_grant_type_checks(kind, options, valid, bad):
    from town.grants import parameter_error
    specs = [dict(Key="X", Type=kind, Options=options)]
    def check(value):
        return parameter_error("Ability.Test", specs, [dict(Key="X", Value=value)], "Town")
    assert not check(valid)
    assert check(bad)


def test_retired_spawn_target_is_read_only_legacy_data(data, tmp_path):
    from town.contracts import IDENTITIES, build_town_draft_json_schema, build_town_repair_schema
    assert "spawnObjectTag" not in build_town_draft_json_schema()["properties"]
    assert "spawnObjectTag" not in build_town_repair_schema("identity")["properties"]
    assert all("spawnObjectTag" not in entry["draft"] for entry in [data["blank"], *data["roster"]])
    original = Book.load(studio.ACTIVE)
    legacy = deepcopy(original)
    for row in legacy.tables[IDENTITIES]:
        row["SpawnObjectTag"] = {"TagName": "Interact.Forge"}
    before = legacy.batch
    legacy.save(tmp_path / "backup")
    assert Book.load(tmp_path / "backup").batch == before
    smith = legacy.unit("100001")
    assert smith.draft == original.unit("100001").draft
    upgraded = legacy.edit(smith)
    upgraded.save(tmp_path / "upgraded")
    fresh = Book.load(tmp_path / "upgraded")
    assert before == legacy.batch
    assert fresh.batch == upgraded.batch == original.batch
    assert all("SpawnObjectTag" not in row for row in fresh.tables[IDENTITIES])
    assert fresh.tables == original.tables


def test_legacy_disguise_conversion_does_not_mutate_snapshot():
    from town.grants import upgrade_identity
    old = dict(Faction="Bandit", DisguiseFaction="Town", GrantedAbilities=[dict(TagName="Ability.Wait")])
    result = upgrade_identity(old)
    assert len(old["GrantedAbilities"]) == 1 and old["DisguiseFaction"] == "Town"
    assert "DisguiseFaction" not in result and upgrade_identity(result) == result
    assert result["GrantedAbilities"][-1]["Parameters"] == [dict(Key="TargetFaction", Value="Town")]


def test_spy_location_and_faction_override_false_success(data, tmp_path, monkeypatch):
    draft = deepcopy(data["roster"][2]["draft"])
    draft["occupation"] = "强盗探子"
    rule = dict(data["library"]["400001"], reactionId="400009", timeWindowStart=1020,
                timeWindowEnd=420, targetObject="World.Camp.Bandit", useOwnerFilter=False, targetBinding="",
                requiredAbility="Ability.Move", displayName="按时段返回营地")
    draft.update(reactionIds=["400009"], customReactions=[rule])
    result = propose(data, tmp_path, monkeypatch,
                     dict(status="full", satisfied=["安排返回营地"], gaps=[], alternatives=[]),
                     draft, "强盗探子在攻城时如果正在镇上就继续工作，不在小镇就回营地")
    assert result["ok"] and result["reply"]["status"] == "partial"
    checks = " ".join(result["reply"]["checks"])
    assert "强盗会将其视为敌人" in checks and "实际所在区域" in checks
    assert "17:00–07:00" in checks and "400009" in checks


@pytest.mark.parametrize("status", ["partial", "unsupported"])
def test_handoff_only_sends_distinct_analyzed_abilities(data, tmp_path, monkeypatch, status):
    prompt = "生成小偷，平时散步，老铁匠回到铺子时打晕他五秒再去喝酒，还要隐身。"
    stun = dict(name="眩晕后喝酒", requirement="让老铁匠眩晕5秒，随后由施放者去酒馆入座喝酒。")
    hide = dict(name="隐身", requirement="使施放者进入隐身状态。")
    reply = dict(status=status, satisfied=["多点散步"], alternatives=["用炉子空闲近似判断"],
                 gaps=["缺少返回事件", "没有眩晕及后续动作", "无法隐身"],
                 missingAbilities=[stun, hide, stun, dict(name="原文", requirement="需求  " + prompt)])
    draft = data["roster"][2]["draft"] if status == "partial" else None
    result = propose(data, tmp_path, monkeypatch, reply, draft, prompt)
    assert result["ok"] == (status == "partial")
    assert result["reply"]["missingAbilities"] == [stun, hide]
    assert result["reply"]["gaps"] == reply["gaps"]
    assert "missingAbilities" not in json.dumps(result.get("unit"))


def test_no_handoff_when_no_capability_is_missing(data, tmp_path, monkeypatch):
    reply = dict(status="full", satisfied=["在镇上散步"], gaps=[], alternatives=[],
                 missingAbilities=[dict(name="散步", requirement="在镇内多个点之间巡逻。")])
    result = propose(data, tmp_path, monkeypatch, reply, data["roster"][2]["draft"])
    assert result["reply"]["missingAbilities"] == []
    reply.update(status="partial", gaps=["无法监听返店事件"], missingAbilities=[])
    result = propose(data, tmp_path, monkeypatch, reply, data["roster"][2]["draft"])
    assert result["reply"]["missingAbilities"] == []


def test_partial_keeps_alternative_and_unsupported_has_no_candidate(data, tmp_path, monkeypatch):
    reply = dict(status="partial", satisfied=["按时到达酒馆"], gaps=["无法飞行"], alternatives=["改为步行"])
    result = propose(data, tmp_path, monkeypatch, reply, data["roster"][2]["draft"])
    assert result["ok"] and result["reply"] == dict(**reply, missingAbilities=[], checks=[])
    reply.update(status="unsupported", satisfied=[], alternatives=["调整飞行要求"])
    result = propose(data, tmp_path, monkeypatch, reply, None)
    assert not result["ok"] and "unit" not in result and result["reply"]["gaps"] == ["无法飞行"]


def test_no_silent_acceptance_of_incomplete_reply(data, tmp_path, monkeypatch):
    result = propose(data, tmp_path, monkeypatch,
                     dict(status="partial", satisfied=["保留日程"], gaps=[], alternatives=[]),
                     data["roster"][2]["draft"])
    assert not result["ok"] and "unit" not in result and "未说明" in result["error"]


def test_invalid_configuration_preserves_explanation_without_adoption(data, tmp_path, monkeypatch):
    draft = deepcopy(data["roster"][2]["draft"])
    draft["schedule"][0]["end"] -= 1
    draft["reactionIds"] = ["400002"]  # Missing combat plus a schedule gap prevents repair.
    reply = dict(status="partial", satisfied=["保留酒馆日程"], gaps=["无法飞行"], alternatives=["步行"])
    result = propose(data, tmp_path, monkeypatch, reply, draft)
    assert not result["ok"] and "unit" not in result
    assert result["reply"]["gaps"] == reply["gaps"]
    assert "SCHEDULE_GAP" in " ".join(result["reply"]["checks"])


def test_fallback_and_shadow(data, tmp_path):
    unit = data["roster"][0]
    unit["draft"]["reactionIds"] = ["400002", "400001"]
    studio.run(dict(op="validate", base=data["batch"], **unit), tmp_path)
    duplicate = deepcopy(data["library"]["400002"])
    duplicate["reactionId"] = "400009"
    unit["draft"]["customReactions"] = [duplicate]
    unit["draft"]["reactionIds"].append("400009")
    with pytest.raises(Rejected, match="SHADOWED_REACTION"):
        studio.run(dict(op="validate", base=data["batch"], **unit), tmp_path)


def test_stale_or_invalid_draft(data, tmp_path):
    unit = data["roster"][0]
    with pytest.raises(ValueError, match="重新加载"):
        studio.run(dict(op="publish", base="stale", **unit), tmp_path)
    unit["draft"]["schedule"][0]["end"] -= 1
    (tmp_path / "request.json").write_text(json.dumps(dict(op="publish", base=data["batch"], **unit)))
    studio.main(tmp_path)
    result = json.loads((tmp_path / "response.json").read_bytes())
    assert not result["ok"] and "SCHEDULE" in result["error"]
    assert not (tmp_path / "candidate").exists()
    assert studio.run({"op": "load"}, tmp_path)["batch"] == data["batch"]


def test_retired_reimport_is_rejected(tmp_path):
    with pytest.raises(ValueError, match="未知操作"):
        studio.run({"op": "published"}, tmp_path)
    assert not (tmp_path / "candidate").exists()


def test_ability_catalog_matches_runtime_and_tooltips(data):
    from town.contracts import ABILITY_ROWS, TAGS
    from town.definitions import ability_catalog

    common, special = ability_catalog(ABILITY_ROWS, TAGS["state_tags"])
    assert data["common"] == common and data["abilities"] == special
    assert "State.Disarmed" in data["abilityInfo"]["Ability.Combat"]
    assert "State.Disarmed" not in data["abilityInfo"]["Ability.Move"]
    rows = deepcopy(ABILITY_ROWS)
    rows[0]["bDefaultGranted"] = False
    assert "Ability.Move" in ability_catalog(rows, TAGS["state_tags"])[1]
    rows[0]["AbilityTag"] = rows[1]["AbilityTag"]
    with pytest.raises(ValueError):
        ability_catalog(rows, TAGS["state_tags"])


def test_visual_preset_roundtrip_and_copy(data, tmp_path):
    from town.contracts import IDENTITIES
    from town.definitions import CONTENT, VISUALS
    from pydantic import ValidationError

    assert data["visuals"] == VISUALS
    assert list(data["visualMeshes"]) == VISUALS
    assert data["visualMeshes"]["Quinn"].endswith("/SKM_Quinn.SKM_Quinn")
    for mesh in data["visualMeshes"].values():
        package = mesh.removeprefix("/Game/").split(".")[0]
        assert (CONTENT / (package + ".uasset")).is_file()
    unit = deepcopy(data["roster"][0])
    assert unit["draft"]["visualPreset"] == "Barbarian"
    unit["draft"]["visualPreset"] = "UnknownPreset"
    with pytest.raises(ValidationError, match="visualPreset"):
        studio.run(dict(op="publish", base=data["batch"], **unit), tmp_path)
    assert not (tmp_path / "candidate").exists()
    unit["draft"]["visualPreset"] = "Mage"
    studio.run(dict(op="publish", base=data["batch"], **unit), tmp_path)
    saved = Book.load(tmp_path / "candidate")
    assert saved.unit(unit["id"]).draft == unit["draft"]
    assert saved.tables[IDENTITIES][0]["VisualPreset"] == "Mage"
    clone = saved.unit(unit["id"])
    clone.entity = data["blank"]["id"]
    assert saved.edit(clone).unit(clone.entity).draft["visualPreset"] == "Mage"
    assert Book.load(studio.ACTIVE).batch == data["batch"]


def test_legacy_appearance_roundtrip_preserves_snapshot(data, tmp_path):
    from town.contracts import IDENTITIES
    from town.definitions import DEFAULT_VISUAL, legacy_visual
    book = Book.load(studio.ACTIVE)
    for row in book.tables[IDENTITIES]:
        row.pop("VisualPreset", None)
    book.save(tmp_path / "legacy")
    legacy = Book.load(tmp_path / "legacy")
    for npc in legacy.manifest.npcs:
        unit = legacy.unit(npc)
        assert unit.draft["visualPreset"] == legacy_visual(npc)
        assert legacy.edit(unit).batch == legacy.batch
    assert legacy_visual("100009") == DEFAULT_VISUAL


def test_character_library_animation_assets():
    from town.definitions import ANIMATION_SETS, ANIMATION_SLOTS, CONTENT, VISUAL_ROWS

    library = {row["Name"]: row for row in VISUAL_ROWS}
    for preset, group in (("Skeleton_Mage", "Local"), ("Farmer_A", "Medium"), ("BlackKnight", "Large")):
        assert library[preset]["AnimationSet"] == group
    assert library["BlackKnight"]["Mesh"].endswith(".BlackKnight1")
    for row in VISUAL_ROWS:
        if row["AnimBlueprint"] != "None":
            continue
        assert "/SharedAnimations/" not in row["Mesh"]
        for slot in ANIMATION_SLOTS:
            path = ANIMATION_SETS[row["AnimationSet"]][slot]
            if not path.startswith("/"):
                path = row["Mesh"].rsplit("/", 1)[0] + "/" + path
            package = path.removeprefix("/Game/").split(".")[0]
            assert (CONTENT / (package + ".uasset")).is_file(), (row["Name"], slot)


def test_visual_catalog_rejects_invalid_animation_bindings():
    from town.definitions import VISUAL_ROWS, visual_catalog

    rows = deepcopy(VISUAL_ROWS)
    next(r for r in rows if r["Name"] == "Farmer_A")["AnimationSet"] = "Missing"
    with pytest.raises(ValueError, match="Farmer_A"):
        visual_catalog(rows)
    rows = deepcopy(VISUAL_ROWS)
    next(r for r in rows if r["Name"] == "Quinn")["AnimationSet"] = "Large"
    with pytest.raises(ValueError, match="Quinn"):
        visual_catalog(rows)


def test_activity_slots_share_split_and_survive_rename(data, tmp_path):
    from town.contracts import SCHEDULE
    from town.validator import Rejected
    from pydantic import ValidationError
    book = Book.load(GOLDEN)
    unit = book.unit("100001")
    schedule = unit.draft["schedule"]
    assert schedule[0]["targetBinding"] == schedule[-1]["targetBinding"] == "HomeBed"
    schedule[0]["activityLabel"] = "夜班结束"
    schedule[0]["end"] = schedule[1]["start"] = 355
    unit.draft["ownerTag"] = ""
    result = book.edit(unit)
    result.save(tmp_path / "bound")
    assert Book.load(tmp_path / "bound").unit("100001").draft["schedule"] == schedule
    assert result.tables[SCHEDULE][0]["TargetBinding"] == "HomeBed"
    schedule[0]["targetBinding"] = "NapBed"
    assert book.edit(unit).tables[SCHEDULE][0]["TargetBinding"] == "NapBed"
    schedule[0]["targetBinding"] = "铁匠备用床"
    book.edit(unit).save(tmp_path / "named")
    loaded = Book.load(tmp_path / "named").unit("100001").draft["schedule"]
    assert (loaded[0]["targetBinding"], loaded[-1]["targetBinding"]) == ("铁匠备用床", "HomeBed")
    assert loaded[0]["requiredAbility"] == "Ability.Interact"
    for invalid in ("33613942D38743BEA214CC889ED21994", "Interact.Bed", "Bed", "workforge"):
        schedule[0]["targetBinding"] = invalid
        with pytest.raises(Rejected):
            book.edit(unit)
    schedule[0].update(targetBinding="HomeBed", useOwnerFilter=True)
    with pytest.raises(Rejected):
        book.edit(unit)
    schedule[0]["targetBinding"] = "bad/path"
    with pytest.raises(ValidationError):
        book.edit(unit)


def test_same_bed_activity_keeps_distinct_numbered_bindings(data, tmp_path):
    unit = next(item for item in data["roster"] if item["id"] == "100001")
    rows = unit["draft"]["schedule"]
    assert rows[0]["activityLabel"] == rows[-1]["activityLabel"]
    assert rows[0]["targetObject"] == rows[-1]["targetObject"] == "Interact.Bed"
    rows[0]["targetBinding"], rows[-1]["targetBinding"] = "HomeBed222", "HomeBed111"
    studio.run(dict(op="publish", base=data["batch"], **unit), tmp_path)
    result = Book.load(tmp_path / "candidate").unit("100001").draft["schedule"]
    assert [(row["start"], row["targetBinding"]) for row in (result[0], result[-1])] == [
        (0, "HomeBed222"), (1260, "HomeBed111")]


def test_native_definitions_mirrored():
    from town.definitions import CONTENT, load_rows
    for name in ("DT_AbilityDefinitions", "DT_StateDefinitions", "DT_NPCVisuals", "DT_NPCAnimationSets"):
        assert (CONTENT / "EcoForge/DataTown/Definitions" / (name+".uasset")).is_file()
        assert load_rows(name)
    rows = load_rows("DT_AbilityDefinitions")
    assert all(row["RequiredFunctions"] and "ActivationFunctions" in row for row in rows if row["Steps"])
    programs = {r["Name"]: r["Steps"] for r in rows}
    assert programs["Patrol"][-1]["Op"] == "Loop"
    assert any(s["Op"] == "Serve" for s in programs["ServeCustomer"])


def screened_provider(req):
    req["hints"] = {op: f"简述 {op}" for op in req["actions"]}
    provider = Mock()
    def request(payload, schema):
        if schema["title"] == "Selection":
            assert "cpp" not in payload
            return dict(actions=req["actions"], unsupported="")
        return provider._request.return_value
    provider._request.side_effect = request
    return provider


def test_ai_ability_proposal_is_data_only():
    from ability_studio import generate
    req = dict(actions=["Wait", "Say"], prompt="等待一秒")
    provider = screened_provider(req)
    step = dict(Op="Wait", Arg="", Seconds=1, OnFailure=0, Limit=0)
    provider._request.return_value = dict(status="full", summary="等待", gaps=[], steps=[step])
    assert generate(req, provider)["steps"] == [step]
    schema = provider._request.call_args.args[1]
    assert schema["$defs"]["Step"]["properties"]["Op"]["enum"] == req["actions"]
    provider._request.return_value.update(status="partial", gaps=["无法读背包"])
    assert generate(req, provider)["gaps"] == ["无法读背包"]
    provider._request.return_value.update(status="unsupported", steps=[])
    assert not generate(req, provider)["steps"]


@pytest.mark.parametrize("bad", [dict(Op="ExecutePython"), dict(OnFailure=1), dict(Limit=500), dict(Seconds=-1)])
def test_ability_rejects_unsupported_or_invalid_steps(bad):
    from ability_studio import generate
    req = dict(actions=["Wait"], prompt="等待")
    provider = screened_provider(req)
    step = dict(Op="Wait", Arg="", Seconds=1, OnFailure=0, Limit=0) | bad
    provider._request.return_value = dict(status="full", summary="测试", gaps=[], steps=[step])
    with pytest.raises(ValueError):
        generate(req, provider)


def test_object_queries_in_generated_abilities():
    from ability_studio import generate
    req = dict(actions=["FindObject", "GetBinding"], prompt="回自己的床")
    provider = screened_provider(req)
    step = dict(Op="FindObject", Arg="Interact.Bed,SelfOwner", Seconds=0, OnFailure=0, Limit=0)
    provider._request.return_value = dict(status="full", summary="自动匹配", gaps=[], steps=[step])
    assert generate(req, provider)["steps"][0] == step
    assert "GetBinding(Interact.Bed)" in provider._request.call_args.args[0]["constraints"]
    step.update(Arg="Interact.Bed,Other")
    with pytest.raises(ValueError, match="SelfOwner"):
        generate(req, provider)
    step.update(Op="GetBinding", Arg="Interact.NoSuchObject")
    with pytest.raises(ValueError, match="未登记"):
        generate(req, provider)
    for arg in ("Interact.Bed", "Bed", "家"):
        step.update(Arg=arg)
        assert generate(req, provider)["steps"][0]["Arg"] == arg


def test_weighted_day_authoring_and_overnight_roundtrip(data, tmp_path, monkeypatch):
    unit = data["roster"][2]
    draft = unit["draft"]
    alt = dict(weight=3, requiredAbility="Ability.Wait", targetObject="Interact.Bed",
               useOwnerFilter=False, targetBinding="NapBed", activityLabel='午休, "备用床"')
    draft["schedule"] = [
        dict(alt, start=1260, end=360, targetBinding="HomeBed", activityLabel="睡觉",
             weight=7, alternatives=[alt]),
        dict(alt, start=360, end=1260, weight=1, alternatives=[])]
    reply = dict(status="full", satisfied=["夜间按权重选择床铺"], gaps=[], alternatives=[])
    proposal = propose(data, tmp_path, monkeypatch, reply, draft, "七成回家，三成在备用床休息")
    assert proposal["ok"]
    result = proposal["unit"]
    night = result["draft"]["schedule"][-1]
    assert night == draft["schedule"][0]
    studio.run(dict(op="publish", base=data["batch"], **result), tmp_path)
    book = Book.load(tmp_path/"candidate")
    from town.contracts import SCHEDULE
    from town.validator import validate_bundle
    rows = [row for row in book.tables[SCHEDULE] if row["NPCId"] == result["id"]]
    assert [row["StartMinute"] for row in rows] == [0, 360, 1260]
    assert rows[0]["bContinuesPreviousDay"] and not rows[-1]["bContinuesPreviousDay"]
    assert rows[0]["Alternatives"] == rows[-1]["Alternatives"]
    assert rows[0]["Alternatives"][0]["TargetBinding"] == "NapBed"
    assert book.edit(book.unit(result["id"])).tables == book.tables
    rows[0]["Alternatives"][0]["Weight"] = 9
    assert "INVALID_CONTINUATION" in {e.code for e in validate_bundle(book.tables).errors}


@pytest.mark.parametrize("change,expected", [
    (dict(weight=0), "SCHEMA"), (dict(weight=-1), "SCHEMA"), (dict(weight=1.3), "SCHEMA"),
    (dict(weight=True), "SCHEMA"), (dict(weight=2147483648), "SCHEMA"),
    (dict(requiredAbility="Ability.Combat"), "MISSING_REQUIRED_ABILITY"),
    (dict(targetBinding="HomeBed", targetObject="Interact.Forge"), "BINDING_TYPE_CONFLICT"),
    (dict(targetBinding="HomeBed", useOwnerFilter=True), "BINDING_MODE_CONFLICT"),
    (dict(targetBinding="HomeBed", targetScope="HomePlace"), "BINDING_MODE_CONFLICT"),
])
def test_candidate_validation(data, tmp_path, change, expected):
    unit = data["roster"][2]
    choice = dict(requiredAbility="Ability.Wait", targetObject="Interact.Bed",
                  targetBinding="HomeBed", activityLabel="备选", useOwnerFilter=False, weight=2)
    unit["draft"]["schedule"][0].update(weight=7, alternatives=[choice | change])
    if expected == "SCHEMA":
        from pydantic import ValidationError
        with pytest.raises(ValidationError, match=r"schedule\.0\.alternatives\.0\.weight"):
            studio.run(dict(op="publish", base=data["batch"], **unit), tmp_path)
    else:
        with pytest.raises(Rejected) as exc:
            studio.run(dict(op="publish", base=data["batch"], **unit), tmp_path)
        assert expected in {e.code for e in exc.value.report.errors}
    assert not (tmp_path/"candidate").exists()


def test_weighted_structured_outputs():
    from town.contracts import build_town_draft_json_schema, build_town_repair_schema
    for schema in (build_town_draft_json_schema(), build_town_repair_schema("schedule")):
        for kind in ("ScheduleDraft", "ActivityDraft"):
            model = schema["$defs"][kind]
            assert set(model["required"]) == set(model["properties"])
            assert not any("default" in f for f in model["properties"].values())
            assert model["properties"]["weight"]["minimum"] == 1
        assert "alternatives" not in schema["$defs"]["ActivityDraft"]["properties"]


def test_simple_reaction_on_generated_copy(data, tmp_path, monkeypatch):
    from town.contracts import build_town_draft_json_schema, build_town_repair_schema
    assert data["extraConditions"]["Always"]["values"] == []
    assert "Area.Town" in data["extraConditions"]["OutsideArea"]["values"]
    assert "Raining" in data["triggerLabels"]
    assert "DoorNeedsOpen" in data["objectTriggers"]
    for schema in (build_town_draft_json_schema(), build_town_repair_schema("reactions")):
        rule = schema["$defs"]["ReactionDraft"]
        assert set(rule["required"]) == set(rule["properties"])
    draft = deepcopy(data["roster"][2]["draft"])
    original = data["library"]["400001"]
    copy = dict(original, reactionId="400011", displayName="镇外返回营地", extraCondition="OutsideArea",
                extraValue="Area.Town", targetObject="World.Camp.Bandit", targetBinding="", requiredAbility="Ability.Move")
    draft.update(reactionIds=["400011"], customReactions=[copy])
    reply = dict(status="full", satisfied=["按实际区域决定是否回营"], gaps=[], alternatives=[])
    proposal = propose(data, tmp_path, monkeypatch, reply, draft, "攻城时若不在小镇就回营地，在镇上继续日程")
    assert proposal["ok"] and proposal["reply"]["status"] == "full"
    # The generator reserves the first free ID locally, independent of the model's suggestion.
    copy["reactionId"] = "400009"
    assert proposal["unit"]["draft"]["customReactions"] == [copy]
    studio.run(dict(op="publish", base=data["batch"], **proposal["unit"]), tmp_path)
    candidate = Book.load(tmp_path / "candidate")
    assert candidate.library["400009"] == copy
    assert candidate.library["400001"] == original
    assert candidate.unit("100003").order == ["400009"]
    assert Book.load(studio.ACTIVE).batch == data["batch"]


@pytest.mark.parametrize("mode, value, code", [
    ("OutsideArea", "Ability.Combat", "INVALID_FILTER"),
    ("InArea", "", "INVALID_FILTER"),
    ("Always", "Area.Town", "INVALID_FILTER"),
    ("NoState", "Area.Town", "INVALID_FILTER"),
    ("Safe", "", "IMPOSSIBLE_FILTER"),
    ("CannotUseAbility", "Ability.Interact", "IMPOSSIBLE_FILTER"),
])
def test_reject_impossible_reactions(data, tmp_path, mode, value, code):
    unit = data["roster"][2]
    rule = dict(data["library"]["400001"], reactionId="400011", extraCondition=mode, extraValue=value)
    unit["draft"].update(reactionIds=["400011"], customReactions=[rule])
    with pytest.raises(Rejected) as exc:
        studio.run(dict(op="publish", base=data["batch"], **unit), tmp_path)
    assert code in {e.code for e in exc.value.report.errors}
    assert not (tmp_path / "candidate").exists()


def test_missing_probability_is_disclosed(data, tmp_path, monkeypatch):
    reply = dict(status="full", satisfied=["安排日程"], gaps=[], alternatives=[])
    result = propose(data, tmp_path, monkeypatch, reply, data["roster"][2]["draft"], "七成喝酒，三成散步")
    assert result["ok"] and result["reply"]["status"] == "partial"
    assert "概率日程" in result["reply"]["checks"][0]


@pytest.mark.parametrize("name", ["居民阿花", "阿花", "居民·阿花", "100004"])
def test_blacksmith_can_reference_resident_walk(data, tmp_path, monkeypatch, name):
    smith = deepcopy(data["roster"][0]["draft"])
    evening = next(b for b in smith["schedule"] if b["start"] == 1020)
    evening.update(weight=7, alternatives=[dict(
        activityLabel="小镇散步", weight=3, requiredAbility="Ability.Move",
        targetObject="World.WalkPoint.Town", targetBinding="", useOwnerFilter=False)])
    reply = dict(status="full", satisfied=["已安排喝酒和散步"], gaps=[], alternatives=[])
    result = propose(data, tmp_path, monkeypatch, reply, smith,
                     f"黄昏七成喝酒三成散步，参考{name}的散步", npc="100001")
    assert result["ok"]
    context = studio.PROVIDERS["codex"]._request.call_args.args[0]
    ref, = context["referenceNPCs"]
    assert ref["npcId"] == "100004" and ref["displayName"] == "居民·阿花"
    assert "ownerTag" not in ref and "visualPreset" not in ref and "faction" not in ref
    assert any(a["requiredAbility"] == "Ability.Patrol" and a["targetObject"] == "World.WalkPoint.Town"
               for a in ref["schedule"])
    assert "Ability.Move仅前往单个目标" in context["constraints"]
    assert result["reply"]["status"] == "partial"
    assert "100004" in result["reply"]["checks"][0]
    assert "Ability.Patrol" in result["reply"]["checks"][1]
    unit = result["unit"]
    assert unit["draft"]["specialAbilities"].count("Ability.Patrol") == 1
    block = next(b for b in unit["draft"]["schedule"] if b["start"] == 1020)
    assert block["weight"] == 7 and block["alternatives"][0]["weight"] == 3
    assert block["alternatives"][0]["requiredAbility"] == "Ability.Patrol"
    assert unit["draft"]["reactionIds"] == smith["reactionIds"]
    studio.run(dict(op="publish", base=data["batch"], **unit), tmp_path)
    candidate = Book.load(tmp_path / "candidate")
    assert candidate.unit("100004").draft == data["roster"][3]["draft"]
    assert candidate.unit("100001").draft == unit["draft"]


@pytest.mark.parametrize("prompt, expected", [
    ("黄昏去小镇散步", "Ability.Patrol"),
    ("只到一个固定的散步点停留", "Ability.Move"),
    ("保留散步不变，修改姓名", "Ability.Move"),
    ("让居民去酒馆喝酒", "Ability.Move"),
])
def test_plain_walk_and_fixed_destination(data, tmp_path, monkeypatch, prompt, expected):
    draft = deepcopy(data["roster"][2]["draft"])
    walk = next(b for b in draft["schedule"] if b["targetObject"] == "World.WalkPoint.Town")
    walk["requiredAbility"] = "Ability.Move"
    reply = dict(status="full", satisfied=["安排日程"], gaps=[], alternatives=[])
    result = propose(data, tmp_path, monkeypatch, reply, draft, prompt)
    assert result["ok"]
    context = studio.PROVIDERS["codex"]._request.call_args.args[0]
    assert not context["referenceNPCs"]
    after = next(b for b in result["unit"]["draft"]["schedule"] if b["start"] == walk["start"])
    assert after["requiredAbility"] == expected


def test_reference_resolution_is_explicit_and_unambiguous(data, tmp_path, monkeypatch):
    book = Book.load(studio.ACTIVE)
    refs, issues = studio.resolve_references(book, "铁匠和阿花一样散步")
    assert not issues and [r["npcId"] for r in refs] == ["100004"]
    refs, issues = studio.resolve_references(book, "喝酒和散步参考一下阿花的日程，沿用原来的床")
    assert not issues and [r["npcId"] for r in refs] == ["100004"]
    assert studio.resolve_references(book, "阿花来酒馆找铁匠")[0] == []
    refs, issues = studio.resolve_references(book, "参考100099的散步")
    assert not refs and issues
    other = book.unit("100003")
    other.draft["displayName"] = "店员·阿花"
    renamed = book.edit(other)
    refs, issues = studio.resolve_references(renamed, "参考阿花的散步")
    assert not refs and "100004" in issues[0] and "100003" in issues[0]
    refs, issues = studio.resolve_references(renamed, "参考居民阿花的散步")
    assert not issues and [r["npcId"] for r in refs] == ["100004"]
    reply = dict(status="full", satisfied=["已参考"], gaps=[], alternatives=[])
    result = propose(data, tmp_path, monkeypatch, reply, data["roster"][2]["draft"], "参考100099的散步")
    assert result["reply"]["status"] == "partial" and "未找到" in result["reply"]["checks"][0]


@pytest.mark.parametrize("has_walk", [True, False])
def test_reference_in_review_is_not_proof_of_matching(data, tmp_path, monkeypatch, has_walk):
    reply = dict(status="full", satisfied=["参考了阿花"], gaps=[], alternatives=[])
    npc = data["roster"][2 if has_walk else 0]
    result = propose(data, tmp_path, monkeypatch, reply, npc["draft"],
                     "散步参考阿花", npc=npc["id"], provider="openai")
    assert result["ok"] and result["unit"]["draft"] == npc["draft"]
    assert "100004" in result["reply"]["checks"][0]
    assert result["reply"]["status"] == ("full" if has_walk else "partial")


def test_venue_scope_roundtrip_and_legacy(data, tmp_path):
    from town.contracts import SCHEDULE, REACTIONS
    from town.definitions import SCOPES
    from town.contracts import build_town_draft_json_schema
    for model in ("ActivityDraft", "ScheduleDraft", "ReactionDraft"):
        props = build_town_draft_json_schema()["$defs"][model]["properties"]
        assert set(props["targetScope"]["enum"]) == set(SCOPES)
    original = Book.load(studio.ACTIVE)
    for row in original.tables[SCHEDULE] + original.tables[REACTIONS]:
        row.pop("TargetScope", None)
    assert all(original.edit(original.unit(npc)).tables == original.tables for npc in original.manifest.npcs)
    unit = data["roster"][2]
    block = next(x for x in unit["draft"]["schedule"] if x["targetObject"] == "Interact.TavernSeat")
    alt = {k: v for k, v in block.items() if k not in ("start", "end")}
    block.update(targetScope="HomeTown", weight=7, alternatives=[dict(alt, targetScope="CurrentPlace", weight=3)])
    studio.run(dict(op="publish", base=data["batch"], **unit), tmp_path)
    book = Book.load(tmp_path/"candidate")
    saved = next(x for x in book.unit(unit["id"]).draft["schedule"] if x.get("alternatives"))
    assert saved == block
    copy = dict(book.library["400007"], targetScope="HomePlace")
    edited = book.edit_reaction(copy, "400007")
    assert edited.library["400007"] == copy
    assert book.library["400007"].get("targetScope", "Inherit") == "Inherit"


def test_ability_scope_proposal():
    from ability_studio import generate
    req = dict(actions=["FindObject"], prompt="找本店柜台")
    provider = screened_provider(req)
    step = dict(Op="FindObject", Arg="Interact.TavernCounter", Seconds=0, OnFailure=0, Limit=0)
    provider._request.return_value = dict(status="full", summary="本店", gaps=[], steps=[step],
                                          defaultTargetScope="HomePlace")
    assert generate(req, provider)["defaultTargetScope"] == "HomePlace"
    schema = provider._request.call_args.args[1]
    assert "defaultTargetScope" in schema["required"]
    assert "default" not in schema["properties"]["defaultTargetScope"]
    provider._request.return_value["defaultTargetScope"] = "MissingTown"
    with pytest.raises(ValueError):
        generate(req, provider)
