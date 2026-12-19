"""Offline v3 acceptance suite. No login, network, UE or real CLI required."""
import hashlib
import json
import subprocess
from copy import deepcopy
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock

import pytest
from pydantic import ValidationError

from cli_v3 import main
from v3.compiler import (
    Rejected, compile_entity, encode, owner, publish_bundle, read_bundle, validate_directory,
)
from v3.contracts import (
    IDENTITIES, MASTER, SCHEDULE, SLOT, EntityRequest, EntitySemanticDraft,
    build_domain_repair_schema, build_draft_json_schema,
)
from v3.pipeline import build_golden_bundle, generate_or_update_entity, run_batch
from v3.providers import (
    CodexCLIProvider, MockProvider, OpenAICompatibleProvider, check_codex_health, read_seed,
)
from v3.registry import TABLES
from v3.shadow import check_shadowing, decide
from v3.validator import normalize_schedule, validate_bundle, validate_draft

DANGER, WEATHER, SOCIAL = "DT_Adv_Danger", "DT_Adv_Weather", "DT_Adv_Social"
QING = "ECO_CAMP_NPC_002"
REQUEST = dict(entityId=QING, role="CampNPC", request="观测苔鹿")
SNAPSHOT = dict(minute=1199, weather="Sunny", humidity=0.5, affinity=49, PlayerNear=150)


@pytest.fixture
def candidate():
    seed = read_seed()[1]
    draft = EntitySemanticDraft.model_validate(seed.pop("draft"))
    return EntityRequest(**seed), draft


@pytest.fixture
def partition(candidate):
    return compile_entity(*candidate)


@pytest.fixture
def golden(tmp_path):
    path = tmp_path / "golden"
    assert build_golden_bundle(path).published
    return path


def codes(report):
    return {issue.code for issue in report.errors}


def contents(path):
    return {p.name: p.read_bytes() for p in path.iterdir()}


def test_golden_roundtrip(golden):
    original = contents(golden)
    assert main(["build-golden", "--output", str(golden)]) == 0
    assert original == contents(golden)
    manifest, tables, report = read_bundle(golden)
    assert len(original) == 9 and report.valid and len(report.witnesses) == 16
    assert [len(tables[k]) for k in TABLES] == [4, 4, 16, 5, 7, 4]
    assert all(r["ActionState"] == "SeekShelter" for r in tables[WEATHER])
    assert all(r["calls"] == 0 for r in json.loads(original["validation_report.json"])["runs"])
    for entity in manifest.entities:
        minutes = [0] * 1440
        for row in tables[SCHEDULE]:
            if row["EntityId"] == entity:
                for minute in range(row["StartMinute"], row["EndMinute"]):
                    minutes[minute] += 1
        assert set(minutes) == {1}
    for name, item in manifest.tables.items():
        assert item.sha256 == hashlib.sha256(original[item.file]).hexdigest()
        assert item.ue_path == f"{SLOT}/{name}.{name}" and item.present
    assert main(["validate", "--bundle", str(golden)]) == 0


def test_schema_closed_recursive():
    def verify(node):
        if isinstance(node, dict):
            if node.get("type") == "object":
                assert node["additionalProperties"] is False
                assert set(node["properties"]) == set(node["required"])
            for value in node.values():
                verify(value)
        if isinstance(node, list):
            for value in node:
                verify(value)
    schema = build_draft_json_schema()
    assert schema["type"] == "object" and "response_format" not in schema
    assert set(schema["required"]) == {"identity", "schedule", "danger", "weather", "social"}
    verify(schema)
    for key in ("Schedule", "Danger", "Weather", "Social"):
        patch = build_domain_repair_schema(key)
        assert patch["required"] == [key.lower()]
        verify(patch)
    with pytest.raises(ValueError):
        build_domain_repair_schema("identity")


@pytest.mark.parametrize("key,value", [
    ("senseRadius", "650"), ("initialAffinity", True), ("initialAffinity", 1.0),
    ("initialAffinity", 101), ("baseMoveSpeed", float("inf")), ("senseRadius", float("nan")),
    ("homeLocationId", None), ("displayName", "a"*33), ("occupation", ""), ("Name", QING),
])
def test_strict_contract(key, value):
    data = read_seed()[1]["draft"]
    data["identity"][key] = value
    with pytest.raises(ValidationError):
        EntitySemanticDraft.model_validate(data)
    del data["social"]
    with pytest.raises(ValidationError):
        EntitySemanticDraft.model_validate(data)


@pytest.mark.parametrize("offset,code,interval", [
    (0, None, None), (1, "SCHEDULE_GAP", "02:00-02:01"), (-1, "SCHEDULE_OVERLAP", "01:59-02:00"),
])
def test_schedule_boundaries(candidate, offset, code, interval):
    req, draft = candidate
    a, b = draft.schedule[:2]
    a.start, a.end, b.start, b.end = 1380, 120, 120 + offset, 1380
    draft.schedule = [a, b]
    report = validate_draft(req, draft)
    if code:
        assert codes(report) == {code} and report.errors[0].actual["interval"] == interval
    else:
        assert report.valid
        assert [(r.start, r.end) for r in normalize_schedule([a, b])] == [
            (0, 120), (120, 1380), (1380, 1440)]
        a.end = 0
        assert len(normalize_schedule([a])) == 1
        a.start = 0
        assert "ZERO_DURATION" in codes(validate_draft(req, draft))


@pytest.mark.parametrize("domain,index,field,value,code", [
    ("identity", None, "workLocationId", "Loc_Fake", "UNKNOWN_LOCATION"),
    ("identity", None, "homeLocationId", "Loc_Fake", "UNKNOWN_LOCATION"),
    ("schedule", 0, "locationId", "Loc_Fake", "UNKNOWN_LOCATION"),
    ("schedule", 0, "action", "Forage", "BASE_ACTION"),
    ("schedule", 1, "start", 660, "SCHEDULE_OVERLAP"),
    ("danger", 0, "triggerRadius", 0, "RADIUS_ORDER"),
    ("danger", 0, "safeRadius", 650, "RADIUS_ORDER"),
    ("danger", 0, "safeRadius", 600, "RADIUS_ORDER"),
    ("danger", 0, "safeRadius", 1651, "RADIUS_ORDER"),
    ("danger", 0, "action", "Hunt", "DANGER_ACTION"),
    ("danger", 0, "stimulus", "PlayerNear", "DANGER_ACTION"),
    ("weather", 0, "weather", "Sunny", "WEATHER_TYPE"),
    ("weather", 0, "weather", "Stormy", "DUPLICATE_WEATHER"),
    ("weather", 0, "minHumidity", 1.01, "HUMIDITY"),
    ("weather", 0, "minHumidity", -0.01, "HUMIDITY"),
    ("social", 0, "maxAffinityExclusive", 51, "AFFINITY_OVERLAP"),
    ("social", 0, "minAffinity", -1, "AFFINITY_RANGE"),
    ("social", 1, "maxAffinityExclusive", 102, "AFFINITY_RANGE"),
    ("social", 0, "interactRadius", 1651, "INTERACT_RADIUS"),
    ("social", 0, "interactRadius", 0, "INTERACT_RADIUS"),
    ("social", 0, "dialogue", "  ", "DIALOGUE"),
    ("social", 0, "dialogue", "鹿"*41, "DIALOGUE"),
])
def test_policy(candidate, domain, index, field, value, code):
    req, draft = candidate
    rows = getattr(draft, domain)
    setattr(rows if index is None else rows[index], field, value)
    report = validate_draft(req, draft)
    assert code in codes(report)
    if code == "SCHEDULE_OVERLAP":
        assert "11:00-12:00" in report.errors[0].message


def test_role_and_duplicates(candidate):
    req, draft = candidate
    req.role, req.entityId = "Herbivore", "ECO_CAMP_HERB_001"
    draft.danger *= 2
    assert codes(validate_draft(req, draft)) >= {
        "ROLE_SLOT", "DANGER_ACTION", "DUPLICATE_DANGER", "BASE_ACTION"}
    req.entityId = QING
    assert "ENTITY_ID" in codes(validate_draft(req, draft))


def test_replay_hysteresis_and_independent_targets(partition):
    held = set()
    for distance, expected in [(650, True), (700, True), (950, False), (700, False)]:
        row, held = decide(partition[DANGER] + partition[SOCIAL], partition[SCHEDULE],
                           dict(SNAPSHOT, PredatorNear=distance), held)
        assert (row.get("ActionState") == "Alert") is expected
        assert bool(held) is expected


def test_affinity_and_current_minute_fallback(partition):
    rows = partition[DANGER] + partition[WEATHER] + partition[SOCIAL]
    def choose(**updates):
        return decide(rows, partition[SCHEDULE], {**SNAPSHOT, **updates})[0]
    names = [choose(affinity=v)["Name"] for v in (49, 50, 100)]
    assert names[0] != names[1] == names[2]
    assert choose(weather="Rainy", PredatorNear=650)["ActionState"] == "Alert"
    assert choose(weather="Rainy", minute=1201)["ActionState"] == "SeekShelter"
    assert choose(PlayerNear=None, minute=1201)["ActionState"] == "Rest"
    assert choose(PlayerNear=-1, minute=1201)["ActionState"] == "Rest"
    rows[:] = partition[SOCIAL] + partition[WEATHER]
    assert choose(weather="Rainy")["Name"] == names[0]
    rows.clear()
    assert choose(minute=360)["ActionState"] == "Patrol"
    assert choose(minute=1200)["ActionState"] == "Rest"


def test_exact_shadow_union_and_winning_sliver(candidate, tmp_path):
    req, draft = candidate
    template = draft.danger[0]
    draft.danger = [template.model_copy(update={"timeGate": t})
                    for t in ("Day", "Dusk", "Night", "Any")]
    tables = compile_entity(req, draft)
    report = validate_bundle(tables)
    assert codes(report) == {"SHADOWED"}
    assert report.errors[0].actual == [r["Name"] for r in tables[DANGER][:3]]
    with pytest.raises(Rejected):
        publish_bundle(tables, tmp_path / "bad")
    assert not (tmp_path / "bad").exists()
    draft.danger[-1].triggerRadius = 650.01
    result = validate_bundle(compile_entity(req, draft))
    assert result.valid
    witness = result.witnesses[tables[DANGER][-1]["Name"]]
    assert 650 < witness["PredatorNear"] <= 650.01
    winning = compile_entity(req, draft)
    row, _ = decide(winning[DANGER], winning[SCHEDULE], witness)
    assert row["Name"] == tables[DANGER][-1]["Name"]


def test_cross_table_coverage_and_unknown(partition):
    # Synthetic predicates isolate the solver from the independent role whitelist.
    danger = dict(partition[DANGER][0], Stimulus="PlayerNear")
    social = partition[SOCIAL][0]
    assert codes(check_shadowing([danger, social], 1650)) == {"SHADOWED"}
    assert check_shadowing([*partition[WEATHER], social], 1650).valid
    assert codes(check_shadowing([dict(social, MinAffinity=101)], 1650)) == {"UNSAT"}
    unknown = check_shadowing([danger, social], 1650, runtime_unknown=[danger["Name"]])
    assert unknown.valid and {i.code for i in unknown.issues} == {"UNKNOWN"}
    assert all(i.severity == "warning" for i in unknown.issues)


def test_bundle_guards(partition):
    master = partition[MASTER][0]
    slots = master["AdvancedBehaviorTables"]
    slots[0]["bEnabled"] = False
    report = validate_bundle(partition)
    assert "ORPHAN_DOMAIN" in codes(report)
    assert partition[DANGER][0]["Name"] not in report.witnesses
    slots.append(slots[-1])
    master["IdentityTable"] = "/Game/Bad"
    slots[1]["BehaviorTable"] = "unknown"
    partition[SOCIAL][1]["SubPriority"] = 2
    partition[DANGER][0]["EntityId"] = "ECO_TEST_NPC_003"
    partition[SCHEDULE][1]["Name"] = partition[SCHEDULE][0]["Name"].lower()
    assert codes(validate_bundle(partition)) >= {
        "DUPLICATE_SLOT", "SLOT_PATH", "DUPLICATE_NAME", "REFERENCE", "FOREIGN_KEY",
        "SUBPRIORITY", "ROW_NAME"}
    slots[0]["bEnabled"] = 1
    assert "ROW_SCHEMA" in codes(validate_bundle(partition))


@pytest.mark.parametrize("tamper", ["table", "struct", "path", "order", "state", "report"])
def test_disk_corruption(golden, tamper):
    path = golden / "manifest.json"
    manifest = json.loads(path.read_bytes())
    meta = manifest["tables"][MASTER]
    if tamper == "table":
        (golden / meta["file"]).write_bytes(b"[]")
    if tamper == "struct":
        meta["row_struct"] = "FUnknown"
    if tamper == "path":
        meta["ue_path"] = "/Game/Other"
    if tamper == "order":
        file = golden / meta["file"]
        data = json.loads(file.read_bytes())
        data[0]["AdvancedBehaviorTables"].reverse()
        file.write_bytes(encode(data))
        meta["sha256"] = hashlib.sha256(file.read_bytes()).hexdigest()
    if tamper == "state":
        (golden / "bundle_state.json").write_text("{}")
    if tamper == "report":
        (golden / "validation_report.json").unlink()
    path.write_bytes(encode(manifest))
    assert not validate_directory(golden).valid


def test_partition_merge_then_remove_final_social(golden, tmp_path):
    previous = read_bundle(golden)[1]
    first = generate_or_update_entity(dict(REQUEST, slots=["Weather", "Danger"]),
                                      base=golden, output_dir=tmp_path / "updated")
    assert first.published
    updated = read_bundle(first.output_dir)[1]
    for name in TABLES:
        assert [r for r in updated[name] if owner(r) != QING] == [
            r for r in previous[name] if owner(r) != QING]
    assert not [r for r in updated[SOCIAL] if owner(r) == QING]
    second = generate_or_update_entity(
        dict(REQUEST, entityId="ECO_CAMP_NPC_001", slots=[]), base=first.output_dir,
        output_dir=tmp_path / "no-social")
    assert second.published
    manifest, final, report = read_bundle(second.output_dir)
    assert report.valid and not manifest.tables[SOCIAL].present
    assert manifest.tables[SOCIAL].sha256 is None and not final[SOCIAL]
    assert not (second.output_dir / f"{SOCIAL}.json").exists()
    assert SOCIAL not in str(final[MASTER])


def test_unknown_warning_publish_and_float32_limits(candidate, tmp_path):
    req, draft = candidate
    night = draft.danger[0].model_copy(update={"timeGate": "Night", "safeRadius": 1050.0})
    draft.danger.append(night)
    target = tmp_path / "warning"
    publish_bundle(compile_entity(req, draft), target)
    report = validate_directory(target)
    assert report.valid and [i.code for i in report.issues] == ["UNKNOWN"]
    night.safeRadius = 950.0
    night.triggerRadius = 650.0000001
    assert codes(validate_bundle(compile_entity(req, draft))) == {"SHADOWED"}
    night.safeRadius = 650.0000002
    assert "RADIUS_ORDER" in codes(validate_draft(req, draft))


def test_empty_advanced_tables_and_overnight_hunt(golden, tmp_path):
    tables = read_bundle(golden)[1]
    entity = "ECO_CAMP_PRED_001"
    def select(name):
        return [r for r in tables[name] if owner(r) == entity]
    slots = select(MASTER)[0]["AdvancedBehaviorTables"]
    assert [s["BehaviorTable"].split(".")[-1] for s in slots] == [WEATHER, DANGER]
    rules = select(WEATHER) + select(DANGER)
    snapshot = dict(SNAPSHOT, minute=1200, PreyNear=500)
    assert decide(rules, select(SCHEDULE), snapshot)[0]["ActionState"] == "Hunt"
    snapshot["weather"] = "Stormy"
    assert decide(rules, select(SCHEDULE), snapshot)[0]["ActionState"] == "SeekShelter"
    target = tmp_path / "base-only"
    assert main(["generate", "--entity-id", QING, "--request", "仅日程", "--slots",
                 "--provider", "mock", "--output", str(target)]) == 0
    manifest, only, _ = read_bundle(target)
    assert not only[MASTER][0]["AdvancedBehaviorTables"]
    for name in [DANGER, WEATHER, SOCIAL]:
        assert not manifest.tables[name].present and not (target / f"{name}.json").exists()


@pytest.mark.parametrize("fault", ["danger", "schedule"])
def test_local_repair(fault, tmp_path):
    provider = MockProvider(fault)
    provider.repair = Mock(wraps=provider.repair)
    result = generate_or_update_entity(REQUEST, provider, output_dir=tmp_path / "fixed")
    assert result.published and result.report.valid
    run, = result.runs
    assert run["calls"] == 2 and run["source"] == "fault_injected"
    repair = run["repair"]
    assert repair["domain"] == fault and repair["before"] != repair["after"]
    assert repair["diff"] and any(line.startswith("+ ") for line in repair["diff"])
    assert len(repair["unchanged_sha256"]) == 4
    for hashes in repair["unchanged_sha256"].values():
        assert hashes["before"] == hashes["after"] and len(hashes["after"]) == 64
    domain, _, feedback = provider.repair.call_args.args
    assert domain == fault and set(feedback[0]) == {"path", "actual", "expected", "code"}
    assert validate_directory(result.output_dir).valid


@pytest.mark.parametrize("failure", ["retry", "bad_patch", "drift", "timeout", "location"])
def test_reject_budget_and_drift(failure, golden, tmp_path):
    old = contents(golden)
    provider = MockProvider("danger")
    bad = provider.generate(EntityRequest(**REQUEST, slots=["Danger", "Weather", "Social"]))
    if failure == "location":
        bad["schedule"][0]["locationId"] = "Loc_Fake"
    events = [bad]
    if failure == "retry":
        events.insert(0, subprocess.TimeoutExpired("mock", 90))
    elif failure == "timeout":
        events = [TimeoutError(), TimeoutError()]
    provider.generate = Mock(side_effect=events)
    patch = {"danger": bad["danger"]}
    if failure == "drift":
        patch = {"danger": [dict(bad["danger"][0], safeRadius=950)], "weather": []}
    provider.repair = Mock(return_value=patch)
    result = generate_or_update_entity(REQUEST, provider, base=golden,
                                       output_dir=tmp_path / "rejected")
    assert not result.published and not result.report.valid
    assert not (tmp_path / "rejected").exists() and contents(golden) == old
    count = provider.generate.call_count + provider.repair.call_count
    assert count == result.runs[0]["calls"] == (1 if failure == "location" else 2)


def test_interrupted_publish(golden, tmp_path, monkeypatch):
    old = contents(golden)
    target = tmp_path / "interrupted"
    write = Path.write_bytes

    def fail(path, data):
        if path.name == f"{WEATHER}.json":
            raise OSError("simulated interruption")
        return write(path, data)
    monkeypatch.setattr(Path, "write_bytes", fail)
    result = generate_or_update_entity(REQUEST, base=golden, output_dir=target)
    assert not result.published and not target.exists()
    assert contents(golden) == old and not list(tmp_path.glob(".eco-stage-*"))


def test_batch_file_and_atomic_failure(tmp_path):
    tasks = [REQUEST, dict(REQUEST, entityId="ECO_CAMP_NPC_003", slots=[])]
    batch = tmp_path / "tasks.json"
    batch.write_bytes(encode(tasks))
    target = tmp_path / "ready"
    assert main(["batch", "--input", str(batch), "--output", str(target)]) == 0
    assert len(read_bundle(target)[0].entities) == 2
    old = contents(target)
    assert not run_batch(tasks, output_dir=target).published and contents(target) == old
    failed = tmp_path / "failed"
    result = run_batch(tasks, MockProvider("danger"), output_dir=failed)
    assert [r["valid"] for r in result.runs] == [True, False]
    assert not result.published and not failed.exists()
    untouched = Mock()
    assert not run_batch([REQUEST, REQUEST], untouched, output_dir=failed).published
    untouched.generate.assert_not_called()


def test_codex_transport_and_repair(monkeypatch, tmp_path):
    paths = []
    draft = read_seed()[1]["draft"]

    def fake(args, **opts):
        assert args[0] == "fixture.exe" and opts["encoding"] == "utf-8"
        if args[1] == "--version":
            return subprocess.CompletedProcess(args, 0, "codex-cli 0.177.4", "")
        if args[1] == "login":
            assert args[2] == "status"
            return subprocess.CompletedProcess(args, 0, "", "Logged in using ChatGPT")
        assert args[1:5] == ["exec", "--sandbox=read-only",
                             "--ephemeral", "--output-schema"]
        assert Path(opts["cwd"]) == Path(args[5]).parent == Path(args[7]).parent
        assert args[6] == "-o" and args[8:] == ["--skip-git-repo-check", "--ignore-user-config",
                                              "-m", "fixture-model", "-c", 'model_reasoning_effort="low"', "-"]
        assert opts["timeout"] <= 90 and "禁止执行任何命令" in opts["input"]
        schema = json.loads(Path(args[5]).read_bytes())
        out = Path(args[7])
        assert out not in paths and not out.exists()
        paths.append(out)
        body = json.loads(opts["input"].split("\n", 1)[1])
        if len(paths) == 1:
            assert schema == build_draft_json_schema() and body["request"] == REQUEST["request"]
            response = deepcopy(draft)
            response["danger"][0]["safeRadius"] = 600
        else:
            assert schema == build_domain_repair_schema("danger")
            assert set(body) == {"domain", "fragment", "errors"}
            response = {"danger": draft["danger"]}
        out.write_bytes(encode(response))
        return subprocess.CompletedProcess(args, 0, "events, not JSON", "")
    monkeypatch.setattr(subprocess, "run", fake)
    provider = CodexCLIProvider("fixture.exe", "fixture-model")
    assert provider.check_codex_health()["ok"]
    result = generate_or_update_entity(REQUEST, provider, output_dir=tmp_path / "codex")
    assert result.published and len(paths) == 2 and all(not p.exists() for p in paths)
    assert result.runs[0]["source"] == "codex_live"


@pytest.mark.parametrize("returncode", [0, 1])
def test_codex_refusal_without_output(monkeypatch, candidate, returncode):
    monkeypatch.setattr(subprocess, "run", lambda *a, **k:
                        subprocess.CompletedProcess([], returncode, "{}", "not logged in"))
    assert not check_codex_health()["ok"]
    with pytest.raises(RuntimeError):
        CodexCLIProvider().generate(candidate[0])


def test_openai_envelope(candidate):
    req, draft = candidate
    client = Mock()
    client.chat.completions.create.return_value.choices = [
        SimpleNamespace(message=SimpleNamespace(content=draft.model_dump_json()))]
    provider = OpenAICompatibleProvider(client, "fixture-model")
    assert provider.generate(req) == draft.model_dump(mode="json")
    envelope = client.chat.completions.create.call_args.kwargs["response_format"]
    assert envelope["json_schema"]["schema"] == build_draft_json_schema()
    assert envelope["json_schema"]["strict"] is True
