import hashlib
import json
import subprocess
from pathlib import Path
from unittest.mock import Mock

import pytest
from pydantic import ValidationError

from cli_town import main
from town.compiler import publish_bundle, read_bundle, validate_directory
from town.contracts import (
    COMMON, IDENTITIES, MASTER, REACTIONS, SCHEDULE, SLOT, TABLES, TAGS, TownNPCSemanticDraft,
    build_town_draft_json_schema, build_town_repair_schema,
)
from town.pipeline import allocate_next_npc_id, build_golden_town, generate_or_update_npc
from town.providers import CodexCLIProvider, MockTownProvider, OpenAICompatibleProvider, read_seed
from town.validator import Rejected, normalize_schedule, validate_bundle

RESIDENT = "100003"
NEW = "100009"
KEEPER = "100006"
BANDIT = "100007"
SMITH = "100001"
APPRENTICE = "100002"
REQUEST = dict(npcId=NEW, request="新增一名白天喝酒、傍晚散步的居民")


@pytest.fixture
def golden(tmp_path):
    result = build_golden_town(tmp_path / "golden")
    assert result.published and not result.report.issues
    return result.output_dir


@pytest.fixture
def tables(golden):
    return read_bundle(golden)[1]


def row(tables, table, name):
    if table == IDENTITIES and name.startswith("1"):
        name = row(tables, MASTER, name)["IdentityRowId"]
    return next(r for r in tables[table] if r["Name"] == name)


def plan(tables, npc):
    return [s for s in tables[SCHEDULE] if s["NPCId"] == npc]


def codes(tables):
    return {e.code for e in validate_bundle(tables).errors}


def snapshot(path):
    return {p.name: p.read_bytes() for p in path.iterdir()}


def resident():
    return MockTownProvider().generate(REQUEST)


def test_golden_snapshot(golden, tables):
    before = snapshot(golden)
    assert len(before) == 7
    assert build_golden_town(golden).published
    assert snapshot(golden) == before
    manifest, _, report = read_bundle(golden)
    assert report.valid and not report.errors and not report.warnings
    assert manifest.slot_root == SLOT
    assert len(manifest.npcs) == len(set(manifest.npcs)) == 8
    for segment, name in enumerate(TABLES, 1):
        assert [r["Name"] for r in tables[name]] == [
            f"{segment}{i:05d}" for i in range(1, len(tables[name]) + 1)]
    assert [manifest.tables[t].row_count for t in TABLES] == [8, 8, 21, 8]
    for table, (model, struct) in TABLES.items():
        meta = manifest.tables[table]
        assert meta.row_struct == struct and meta.present
        assert meta.sha256 == hashlib.sha256(before[meta.file]).hexdigest()
        for item in tables[table]:
            assert set(item) == set(model.model_fields)
            for field, value in item.items():
                if field.endswith("Tag"):
                    assert set(value) == {"TagName"}
    assert row(tables, IDENTITIES, BANDIT)["OwnerTag"] == {"TagName": ""}
    assert row(tables, IDENTITIES, SMITH)["OwnerTag"] == {"TagName": "Owner.Blacksmith"}
    for npc in read_seed().npcs:
        identity = row(tables, IDENTITIES, npc.npcId)
        assert identity["VisualPreset"] == npc.draft.visualPreset
        assert identity["GrantedAbilities"] == [
            {"TagName": a} for a in COMMON + npc.draft.specialAbilities]
        assert row(tables, MASTER, npc.npcId)["Reactions"] == [
            dict(ReactionId=k, bEnabled=True) for k in npc.draft.reactionIds]
        assert sum(s["EndMinute"] - s["StartMinute"] for s in plan(tables, npc.npcId)) == 1440
    assert len(TAGS["state_tags"]) == 5


def test_golden_behavior(tables):
    assert [s["TargetBinding"] for s in plan(tables, SMITH)] == ["HomeBed", "WorkForge", "None", "HomeBed"]
    assert row(tables, REACTIONS, "400001")["TargetBinding"] == "HomeBed"
    assert [(s["StartMinute"], s["EndMinute"], s["TargetObjectTag"]["TagName"],
             s["bUseOwnerFilter"]) for s in plan(tables, SMITH)] == [
        (0, 360, "Interact.Bed", False), (360, 1020, "Interact.Forge", False),
        (1020, 1260, "Interact.TavernSeat", False), (1260, 1440, "Interact.Bed", False)]
    assert [r["ReactionId"] for r in row(tables, MASTER, APPRENTICE)["Reactions"]] == [
        "400001", "400004"]
    assert [r["ReactionId"] for r in row(tables, MASTER, KEEPER)["Reactions"]] == [
        "400003", "400005", "400006", "400007"]
    for key, start, end, text in [
        ("400004", 360, 1260, "师父去喝酒了，我来继续打铁！"),
        ("400005", 420, 1320, "早安！酒馆开门迎客！"),
        ("400006", 1320, 420, "打烊了，锁好大门！"),
        ("400007", 420, 1320, "收您2枚铜币，麦酒满上！"),
        ("400002", 0, 1440, "强盗来了，守住小镇！"),
        ("400001", 0, 1440, "快回屋躲起来！"),
        ("400003", 0, 1440, "大家别慌，关紧门！"),
        ("400008", 0, 1440, "弟兄们，冲进镇子！"),
    ]:
        r = row(tables, REACTIONS, key)
        assert (r["TimeWindowStart"], r["TimeWindowEnd"], r["DialogueText"]) == (start, end, text)


def test_structured_outputs():
    def check(node):
        if isinstance(node, list):
            for child in node:
                check(child)
        elif isinstance(node, dict):
            if node.get("type") == "object":
                assert node["additionalProperties"] is False
                assert set(node["required"]) == set(node["properties"])
            for child in node.values():
                check(child)
    full = build_town_draft_json_schema()
    assert full["type"] == "object"
    check(full)
    fields = set()
    for domain in ("identity", "schedule", "reactions"):
        patch = build_town_repair_schema(domain)
        check(patch)
        assert fields.isdisjoint(patch["required"])
        fields.update(patch["required"])
    assert fields == set(full["required"])
    with pytest.raises(ValueError):
        build_town_repair_schema("all")
    for change in (dict(ownerTag="Owner.Fake"), dict(specialAbilities=["Ability.Wait"]),
                   dict(senseRadius="1000"), dict(visualColorHex="FF0000"), dict(extra=True)):
        with pytest.raises(ValidationError):
            TownNPCSemanticDraft.model_validate({**resident(), **change})


def test_required_abilities(tables):
    row(tables, MASTER, RESIDENT)["ReactionRowIds"][0] = "400002"
    row(tables, MASTER, RESIDENT)["Reactions"][0]["ReactionId"] = "400002"
    row(tables, IDENTITIES, RESIDENT)["GrantedAbilities"] = []
    errors = validate_bundle(tables).errors
    assert len(errors) == 2
    assert {e.code for e in errors} == {"MISSING_REQUIRED_ABILITY"}
    assert {e.expected for e in errors} == {"Ability.Combat", "Ability.Patrol"}
    assert all(RESIDENT in e.path and e.path.endswith("RequiredAbilityTag.TagName") for e in errors)
    assert any("Reactions[0]" in e.path and "400002" in e.path for e in errors)


@pytest.mark.parametrize("fault,domain,code", [
    ("ability", "reactions", "MISSING_REQUIRED_ABILITY"),
    ("schedule", "schedule", "SCHEDULE_OVERLAP"),
])
def test_local_repair(tmp_path, fault, domain, code):
    result = generate_or_update_npc(REQUEST, provider=MockTownProvider(fault), output_dir=tmp_path)
    assert result.published and result.report.valid
    run, = result.runs
    assert run["calls"] == 2 and run["repair"]["domain"] == domain
    assert run["repair"]["errors"][0]["code"] == code
    tables = read_bundle(tmp_path)[1]
    assert row(tables, MASTER, NEW)["Reactions"] == [dict(ReactionId="400001", bEnabled=True)]
    assert row(tables, IDENTITIES, NEW)["GrantedAbilities"][-1] == {"TagName": "Ability.Patrol"}


def test_identity_repair_and_budget(tmp_path):
    raw = resident()
    provider = Mock(source="test")
    provider.generate.return_value = dict(raw, ownerTag="Owner.MadeUp")
    fields = build_town_repair_schema("identity")["required"]
    provider.repair.return_value = {k: raw[k] for k in fields}
    result = generate_or_update_npc(REQUEST, provider=provider, output_dir=tmp_path)
    assert result.published and result.runs[0]["calls"] == 2
    domain, fragment, errors = provider.repair.call_args.args
    assert domain == "identity" and set(fragment) == set(fields)
    assert errors[0]["code"] == "UNKNOWN_TAG"


@pytest.mark.parametrize("escape", [False, True])
def test_failed_repair_preserves_release(golden, escape):
    original = snapshot(golden)
    provider = Mock(source="test")
    bad = dict(reactionIds=["400002"], customReactions=[])
    provider.generate.return_value = dict(resident(), **bad)
    provider.repair.return_value = dict(bad, specialAbilities=["Ability.Combat"]) if escape else bad
    result = generate_or_update_npc(REQUEST, provider=provider, base=golden, output_dir=golden)
    assert not result.published and not result.report.valid
    assert result.report.errors[0].code == ("SCHEMA" if escape else "MISSING_REQUIRED_ABILITY")
    provider.generate.assert_called_once()
    provider.repair.assert_called_once()
    assert snapshot(golden) == original


def test_multiple_domains_no_repair(tmp_path):
    provider = Mock(source="test")
    raw = resident()
    raw["schedule"][0]["end"] -= 1
    raw["reactionIds"] = ["400002"]
    provider.generate.return_value = raw
    result = generate_or_update_npc(REQUEST, provider=provider, output_dir=tmp_path)
    assert {e.domain for e in result.report.errors} == {"reactions", "schedule"}
    provider.repair.assert_not_called()
    assert not list(tmp_path.iterdir())


def test_midnight_split():
    item = TownNPCSemanticDraft.model_validate(resident()).schedule[-1]
    assert [(s.start, s.end) for s in normalize_schedule([item])] == [(0, 480), (1260, 1440)]
    assert [(s.start, s.end) for s in normalize_schedule(
        [item.model_copy(update={"end": 0})])] == [(1260, 1440)]
    with pytest.raises(Rejected, match="ZERO_DURATION"):
        normalize_schedule([item.model_copy(update={"end": item.start})])
    with pytest.raises(Rejected, match="SCHEDULE_OVERLAP"):
        normalize_schedule([item, item.model_copy(update={"start": 0})])


@pytest.mark.parametrize("delta,code", [(-1, "SCHEDULE_GAP"), (1, "SCHEDULE_OVERLAP")])
def test_one_minute(tables, delta, code):
    plan(tables, RESIDENT)[0]["EndMinute"] += delta
    assert codes(tables) == {code}


@pytest.mark.parametrize("name,field", [
    (IDENTITIES, "OwnerTag"), (SCHEDULE, "RequiredAbilityTag"),
    (SCHEDULE, "TargetObjectTag"), (REACTIONS, "ConditionObjectTag"), (REACTIONS, "TargetObjectTag"),
    (REACTIONS, "RequiredAbilityTag"),
])
def test_hallucinated_tags(tables, name, field):
    tables[name][0][field]["TagName"] = "Fake.Tag"
    assert "UNKNOWN_TAG" in codes(tables)
    tables[name][0][field] = "Ability.Move"
    assert "SCHEMA" in codes(tables)


def test_owner_and_condition(tables):
    row(tables, IDENTITIES, RESIDENT)["OwnerTag"]["TagName"] = ""
    assert not validate_bundle(tables).errors
    plan(tables, RESIDENT)[1]["bUseOwnerFilter"] = True
    row(tables, REACTIONS, "400001").update(bUseOwnerFilter=True, TargetBinding="None")
    row(tables, REACTIONS, "400007")["ConditionObjectTag"]["TagName"] = ""
    errors = validate_bundle(tables).errors
    assert {e.code for e in errors} == {"MISSING_OWNER_TAG", "MISSING_CONDITION"}
    assert {SCHEDULE, MASTER} == {e.path.split("[")[0] for e in errors if e.code == "MISSING_OWNER_TAG"}


def test_keys_and_factions(tables):
    row(tables, MASTER, BANDIT)["ReactionRowIds"][0] = "400002"
    row(tables, MASTER, BANDIT)["Reactions"][0]["ReactionId"] = "400002"
    row(tables, MASTER, SMITH)["ReactionRowIds"][0] = "400008"
    row(tables, MASTER, SMITH)["Reactions"][0]["ReactionId"] = "400008"
    assert [e.code for e in validate_bundle(tables).errors] == ["FACTION_CONFLICT"] * 2
    row(tables, MASTER, SMITH)["Reactions"] *= 2
    row(tables, MASTER, BANDIT)["ReactionRowIds"][0] = "499999"
    row(tables, MASTER, BANDIT)["Reactions"][0]["ReactionId"] = "499999"
    assert {"UNKNOWN_REACTION", "DUPLICATE_REACTION"} <= codes(tables)
    tables[MASTER].append(tables[MASTER][0])
    assert "DUPLICATE_KEY" in codes(tables)


@pytest.mark.parametrize("start,end,shadowed", [
    (1320, 420, True), (1380, 120, True), (0, 420, True), (1319, 120, False), (420, 1320, False)])
def test_shadow_across_midnight(tables, start, end, shadowed):
    original = row(tables, REACTIONS, "400006")
    tables[REACTIONS].append(dict(original, Name="400009", TimeWindowStart=start,
                                  TimeWindowEnd=end))
    bindings = row(tables, MASTER, KEEPER)["Reactions"]
    row(tables, MASTER, KEEPER)["ReactionRowIds"].append("400009")
    bindings.append(dict(ReactionId="400009", bEnabled=True))
    assert codes(tables) == ({"SHADOWED_REACTION"} if shadowed else set())
    bindings[2]["bEnabled"] = False
    assert not codes(tables)


def test_filtered_reaction_order(tables):
    original = row(tables, REACTIONS, "400006")
    second = dict(original, Name="400009", ExtraCondition="InArea", ExtraValue="Area.Town")
    tables[REACTIONS].append(second)
    master = row(tables, MASTER, KEEPER)
    master["ReactionRowIds"].append("400009")
    master["Reactions"].append(dict(ReactionId="400009", bEnabled=True))
    assert codes(tables) == {"SHADOWED_REACTION"}
    original.update(ExtraCondition="OutsideArea", ExtraValue="Area.Town")
    assert not codes(tables)
    second.update(ExtraCondition="Always", ExtraValue="None")
    assert not codes(tables)


def test_warning_can_publish(tables, tmp_path):
    abilities = tables[IDENTITIES][0]["GrantedAbilities"]
    abilities.append(abilities[0])
    _, report = publish_bundle(tables, tmp_path / "warning")
    assert report.valid and report.warnings[0].code == "DUPLICATE_ABILITY"


def test_merge_ninth_and_update(golden, tables, tmp_path):
    ids = [m["Name"] for m in tables[MASTER]]
    assert allocate_next_npc_id("Town", ids) == NEW
    assert allocate_next_npc_id("Bandit", ids) == "100009"
    result = generate_or_update_npc(REQUEST, base=golden, output_dir=tmp_path / "nine")
    assert result.published and len(result.manifest.npcs) == 9
    merged = read_bundle(result.output_dir)[1]
    for table in TABLES:
        assert [r for r in merged[table] if r.get("NPCId", r["Name"]) not in (NEW, "200009")] == tables[table]
    provider = Mock(source="test")
    custom = read_seed().reactions[0].model_dump(mode="json")
    custom.update(reactionId="400009", triggerType="EnemyInSight")
    provider.generate.return_value = dict(resident(), displayName="居民·小云",
                                          customReactions=[custom], reactionIds=["400009"])
    updated = generate_or_update_npc(REQUEST, provider=provider, base=result.output_dir,
                                     output_dir=tmp_path / "updated")
    assert updated.published and len(updated.manifest.npcs) == 9
    final = read_bundle(updated.output_dir)[1]
    assert row(final, IDENTITIES, NEW)["DisplayName"] == "居民·小云"
    assert row(final, REACTIONS, "400009")["TriggerType"] == "EnemyInSight"
    assert len(final[REACTIONS]) == 9
    for name in TABLES:
        assert all(r in final[name] for r in tables[name])


def test_no_shared_redefinition(golden, tmp_path):
    provider = Mock(source="test")
    reaction = read_seed().reactions[0].model_dump(mode="json")
    reaction["dialogueText"] = "篡改"
    provider.generate.return_value = dict(resident(), customReactions=[reaction])
    provider.repair.return_value = dict(customReactions=[reaction], reactionIds=[])
    result = generate_or_update_npc(REQUEST, provider=provider, base=golden, output_dir=tmp_path / "bad")
    assert result.published and result.runs[0]["calls"] == 1
    merged = read_bundle(result.output_dir)[1]
    assert row(merged, REACTIONS, "400001")["DialogueText"] == "快回屋躲起来！"
    assert row(merged, REACTIONS, "400009")["DialogueText"] == "篡改"
    assert row(merged, MASTER, NEW)["ReactionRowIds"] == ["400009"]
    assert validate_directory(golden).valid


@pytest.mark.parametrize("file", ["manifest", MASTER, "bundle_state", "validation_report"])
def test_tampering_blocks_before_call(golden, file):
    path = golden / (file + ".json")
    path.write_bytes(path.read_bytes() + b" ")
    assert not validate_directory(golden).valid
    provider = Mock()
    assert not generate_or_update_npc(REQUEST, provider=provider, base=golden).published
    provider.generate.assert_not_called()


def test_codex_subprocess(monkeypatch, tmp_path):
    calls = []
    def fake_run(args, **kwargs):
        calls.append(args)
        assert args[:5] == [r"D:\codex\codex.exe", "exec", "--sandbox=read-only",
                            "--ephemeral", "--output-schema"]
        assert args[6] == "-o"
        assert Path(kwargs["cwd"]) == Path(args[5]).parent == Path(args[7]).parent
        assert args[8:] == ["--skip-git-repo-check", "--ignore-user-config",
                            "-m", "gpt-6.3-astra", "-c", 'model_reasoning_effort="low"', "-"]
        assert kwargs["timeout"] == 90 and kwargs["encoding"] == "utf-8"
        data = json.loads(kwargs["input"].split("\n", 1)[1])
        schema = json.loads(Path(args[5]).read_text(encoding="utf-8"))
        if len(calls) == 1:
            assert schema == build_town_draft_json_schema()
            assert data["request"] == REQUEST["request"] and len(data["reactionLibrary"]) == 8
            response = dict(resident(), reactionIds=["400002"])
        else:
            assert schema == build_town_repair_schema("reactions")
            assert data["errors"][0]["code"] == "MISSING_REQUIRED_ABILITY"
            response = dict(reactionIds=["400001"], customReactions=[])
        Path(args[7]).write_text(json.dumps(response), encoding="utf-8")
        return subprocess.CompletedProcess(args, 0)
    monkeypatch.delenv("CODEX_EXE", raising=False)
    monkeypatch.delenv("CODEX_MODEL", raising=False)
    monkeypatch.setattr(subprocess, "run", fake_run)
    result = generate_or_update_npc(REQUEST, provider=CodexCLIProvider(), output_dir=tmp_path)
    assert result.published and len(calls) == 2
    assert all(not Path(args[7]).exists() for args in calls)


def test_openai_protocol(tmp_path):
    client = Mock()
    client.chat.completions.create.return_value.choices = [Mock(message=Mock(content=json.dumps(resident())))]
    provider = OpenAICompatibleProvider(client=client, model="test")
    assert generate_or_update_npc(REQUEST, provider=provider, output_dir=tmp_path).published
    schema = client.chat.completions.create.call_args.kwargs["response_format"]["json_schema"]
    assert schema["strict"] and schema["schema"] == build_town_draft_json_schema()


def test_cli(golden, tmp_path, capsys):
    output = str(tmp_path / "cli")
    assert main(["generate", "--faction", "Town", "--request", "居民", "--base", str(golden),
                 "--fault", "ability", "--output", output]) == 0
    assert "MISSING_REQUIRED_ABILITY" in capsys.readouterr().out
    assert main(["validate", "--bundle", output]) == 0


def test_health_offline(monkeypatch):
    run = Mock(side_effect=[subprocess.CompletedProcess([], 0, "codex-cli test", ""),
                            subprocess.CompletedProcess([], 0, "", "Logged in using ChatGPT")])
    monkeypatch.setattr(subprocess, "run", run)
    assert main(["health", "--codex-exe", "codex-test"]) == 0
    assert [c.args[0] for c in run.call_args_list] == [
        ["codex-test", "--version"], ["codex-test", "login", "status"]]


def test_preflight_and_existing_directory(golden):
    original = snapshot(golden)
    provider = Mock()
    for request, root in [(dict(REQUEST, npcId="NPC_BAD_1"), SLOT), (REQUEST, "/Game/Other")]:
        result = generate_or_update_npc(request, base=golden, slot_root=root, provider=provider)
        assert not result.published
    provider.generate.assert_not_called()
    result = generate_or_update_npc(REQUEST, base=golden, output_dir=golden)
    assert not result.published and result.report.errors[0].code == "FileExistsError"
    assert snapshot(golden) == original


def test_invalid_identity_and_orphan(tables):
    row(tables, MASTER, SMITH)["IdentityRowId"] = "299999"
    plan(tables, RESIDENT)[0]["NPCId"] = "199999"
    row(tables, MASTER, KEEPER)["IdentityTable"] = "/Game/Wrong.Wrong"
    assert {"NPC_FOREIGN_KEY", "ORPHAN_SCHEDULE", "TABLE_REFERENCE"} <= codes(tables)

@pytest.mark.parametrize("table", TABLES)
@pytest.mark.parametrize("key", ["bad", "12345", "1000000", "１２３４５６", "500001", 100001])
def test_numeric_names_only(tables, table, key):
    tables[table][0]["Name"] = key
    assert not validate_bundle(tables).valid


@pytest.mark.parametrize("key", ["IdentityRowId", "ScheduleRowIds", "ReactionRowIds"])
@pytest.mark.parametrize("value", ["x", "100001", "200000"])
def test_numeric_links_only(tables, key, value):
    tables[MASTER][0][key] = value if key == "IdentityRowId" else [value]
    assert not validate_bundle(tables).valid


def test_auto_ids_and_local_aliases(golden, tmp_path):
    provider = Mock(source="test")
    custom = read_seed().reactions[0].model_dump(mode="json")
    raw = dict(resident(), npcId="100001", identityRowId="temp",
               reactionIds=["临时", "400001"], customReactions=[
                   dict(custom, reactionId="临时", triggerType="EnemyInSight"),
                   dict(custom, reactionId="400001")])
    raw["schedule"][0]["Name"] = "300001"
    provider.generate.return_value = raw
    result = generate_or_update_npc(dict(request="新增居民"), provider=provider, base=golden,
                                    output_dir=tmp_path / "new")
    assert result.published and result.runs[0]["calls"] == 1
    tables = read_bundle(result.output_dir)[1]
    master = row(tables, MASTER, NEW)
    assert master["IdentityRowId"] == "200009"
    assert master["ScheduleRowIds"] == ["300022", "300023", "300024", "300025"]
    assert master["ReactionRowIds"] == ["400009", "400010"]
    assert [b["ReactionId"] for b in master["Reactions"]] == master["ReactionRowIds"]

def test_faction_is_independent_of_number(golden, tmp_path):
    result = generate_or_update_npc(dict(request="新强盗", faction="Bandit"),
                                    base=golden, output_dir=tmp_path / "bandit")
    assert result.published and result.runs[0]["npcId"] == NEW
    tables = read_bundle(result.output_dir)[1]
    assert row(tables, IDENTITIES, NEW)["Faction"] == "Bandit"
    assert row(tables, MASTER, NEW)["ReactionRowIds"] == ["400008"]


def test_repeated_aliases_in_repair(golden, tmp_path):
    provider = Mock(source="test")
    provider.generate.return_value = dict(resident(), reactionIds=["400002"])
    first = read_seed().reactions[0].model_dump(mode="json")
    first["reactionId"] = "local"
    second = dict(first, displayName="警觉", triggerType="EnemyInSight")
    provider.repair.return_value = dict(customReactions=[first, second], reactionIds=["local", "local"])
    result = generate_or_update_npc(REQUEST, provider=provider, base=golden, output_dir=tmp_path / "new")
    assert result.published and result.runs[0]["calls"] == 2
    tables = read_bundle(result.output_dir)[1]
    assert row(tables, MASTER, NEW)["ReactionRowIds"] == ["400009", "400010"]
    assert row(tables, REACTIONS, "400010")["DisplayName"] == "警觉"
