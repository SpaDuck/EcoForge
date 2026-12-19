import json
import re
import wave
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock

import pytest
from PIL import Image
from pydantic import ValidationError

import schemas
from aigc_media_pipe import EdgeTTSAudioProvider
from asset_validator import run_asset_qa, validate_audio, validate_texture
from config_agent import ConfigAgent, response_format, showcase
from pipeline import TABLE, run_pipeline
from schemas import EcoEntityConfig, EcoReactionRule, EntityBatch, PipelineRunResult
from validator_and_id import (
    EntityIdAllocator, export_ue_datatable_json, find_cycle, repair_entity_ids,
    valid_reference, validate_entities,
)


def codes(issues):
    return {i.code for i in issues}


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def write(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False), encoding="utf-8")


def test_contract_matches_cpp_and_ue_sample():
    root = Path(__file__).resolve().parents[3]
    cpp = (root / "Source/EcoForge/Ecology/EcoTypes.h").read_text(encoding="utf-8")
    for name in ("EcoSpeciesRole", "EcoWeatherType", "EcoTimeOfDay", "EcoVegetationState",
                 "EcoBehaviorState", "EcoPerceptionStimulus"):
        body = re.search(rf"enum class E{name} : uint8\s*{{([^}}]+)}}", cpp)[1]
        assert [(x.name, x.value) for x in getattr(schemas, name)] == [(s.strip(), s.strip()) for s in body.split(",")]
    for struct, model in [("EcoEntityRow", EcoEntityConfig), ("EcoReactionRule", EcoReactionRule),
                          ("EcoPersonalityProfile", schemas.EcoPersonalityProfile),
                          ("EcoDialogueEntry", schemas.EcoDialogueEntry)]:
        body = cpp.split(f"ECOFORGE_API F{struct}", 1)[1].split("};", 1)[0]
        fields = re.findall(r"UPROPERTY[^\n]+\n\s*\S+\s+(\w+)", body)
        assert fields == list(model.model_fields)
    sample = read(root / "Docs/UE_FEcoEntityRow_Sample.json")[0]
    assert set(sample) == {"Name", *EcoEntityConfig.model_fields}
    assert valid_reference(sample["PortraitTexture"], "Texture")


@pytest.mark.parametrize("field,bad", [
    ("BaseMoveSpeed", 119), ("BaseMoveSpeed", 801), ("SenseRadius", 299), ("SenseRadius", 3001),
    ("EntityId", "ECO_RAIN_HERB_02"), ("EntityId", "ECO_rain_HERB_001"),
    ("Role", "Animal"), ("Unknown", "X"), ("Rules", [{}]), ("Dict", None),
])
def test_schema(field, bad):
    row = showcase(False).entities[0].model_dump()
    row[field] = bad
    with pytest.raises(ValidationError):
        EcoEntityConfig.model_validate(row)


def test_numeric_limits_and_nested_mutations():
    row = showcase(False).entities[0]
    for speed, radius, unit in [(120, 300, 0), (800, 3000, 1)]:
        row.BaseMoveSpeed, row.SenseRadius = speed, radius
        row.Personality.Timidity = row.Rules[0].MinHumidity = unit
        assert validate_entities([row]).valid
    for field in schemas.EcoPersonalityProfile.model_fields:
        setattr(row.Personality, field, 1.01)
    row.Rules[0].MinHumidity = -0.1
    row.BaseMoveSpeed = float("nan")
    assert len(validate_entities([row]).issues) == 7
    assert not validate_entities([]).valid


def test_id_allocation_and_repair():
    ids = EntityIdAllocator()
    first = ids.allocate("Rainforest", "Herbivore")
    assert first == "ECO_RAINFOREST_HERB_001"
    with pytest.raises(ValueError):
        ids.reserve(first)
    with pytest.raises(ValueError):
        ids.allocate("Rain_Forest", "Predator")
    assert ids.allocate("Rainforest", "Herbivore").endswith("002")
    assert ids.allocate("Delta2", "CampNPC") == "ECO_DELTA2_NPC_001"
    row = showcase(False).entities[0]
    rows = [row.model_copy(deep=True) for _ in range(4)]
    rows[2].EntityId = first[:-1] + "2"
    rows[3].EntityId = "bad"
    repair_entity_ids(rows)
    assert [r.EntityId[-3:] for r in rows] == ["001", "003", "002", "004"]
    assert validate_entities(rows).valid
    rows[0].Biome = "Delta2"
    assert "id_mismatch" in codes(validate_entities(rows).issues)


@pytest.mark.parametrize("edges,cycle", [
    ([], None), (["Idle Idle"], None), (["Forage Idle", "Idle Idle"], None),
    (["Forage Forage"], "Forage -> Forage"),
    (["Forage Alert", "Alert Forage"], "Forage -> Alert -> Forage"),
    (["Idle Rest", "Rest Idle"], "Idle -> Rest -> Idle"),
    (["Idle Idle", "Idle Rest", "Rest Idle"], "Idle -> Rest -> Idle"),
    (["Rest Idle", "Alert Idle", "Alert Hunt", "Hunt Flee", "Flee Alert"], "Alert -> Hunt -> Flee -> Alert"),
    (["Greet Idle", "Greet Alert", "Alert Idle", "Rest Alert"], None),
])
def test_dfs(edges, cycle):
    rules = [EcoReactionRule(RuleId=str(i), TargetState=e.split()[0], NextFallbackState=e.split()[1])
             for i, e in enumerate(edges)]
    assert find_cycle(rules) == cycle


def test_keys_are_fname_and_references_required(tmp_path):
    row = showcase(False).entities[2]
    row.Rules[0].DialogueKey = "alert"
    assert validate_entities([row]).valid
    with pytest.raises(ValueError):
        export_ue_datatable_json([row], tmp_path / TABLE)
    row.Rules[0].RuleId = row.Rules[1].RuleId.lower()
    row.Dialogues[1].DialogueKey = "ALERT"
    assert codes(validate_entities([row]).issues) == {"rule_id", "dialogue_key", "dangling_dialogue"}
    row.Rules = row.Rules[:1]
    assert not validate_entities([row]).valid


def test_showcase_rules_and_self_correction():
    agent = ConfigAgent()
    fixed = agent.generate()
    assert fixed == showcase(False).entities
    initial, final = agent.attempts
    assert not initial.passed and final.passed
    assert codes(initial.issues) == {"fallback_cycle", "duplicate_id", "dangling_dialogue"}
    assert "Forage -> Alert -> Forage" in initial.feedback
    assert all(i.path in initial.feedback for i in initial.issues)
    agent = ConfigAgent(inject_demo_defect=False)
    assert agent.generate() == fixed and len(agent.attempts) == 1
    deer, cat, npc = fixed
    assert [r.EntityId for r in fixed] == [f"ECO_RAINFOREST_{c}_001" for c in ("HERB", "PRED", "NPC")]
    assert deer.Personality.Timidity > .8
    assert cat.Personality.NocturnalPreference > .8 and cat.Personality.Aggression > .8
    assert npc.Personality.Sociability > .8
    assert all(r.DialogueKey in {d.DialogueKey for d in npc.Dialogues} for r in npc.Rules)

    def conditions(row):
        return {(r.TargetState, r.RequiredWeather if r.bMatchWeather else None,
                 r.RequiredTime if r.bMatchTime else None,
                 r.RequiredStimulus if r.bMatchStimulus else None, r.MinHumidity) for r in row.Rules}

    for animal in (deer, npc):
        for w in ("Rainy", "Stormy"):
            assert ("SeekShelter", w, None, None, 0) in conditions(animal)
    assert ("Forage", None, None, "BerryReady", .75) in conditions(deer)
    for stim in ("PredatorNear", "PlayerNear"):
        assert ("Flee", None, None, stim, 0) in conditions(deer)
    assert ("Alert", None, None, "PredatorNear", 0) in conditions(npc)
    assert ("Greet", None, None, "PlayerNear", 0) in conditions(npc)
    assert conditions(cat) == {("Hunt", None, "Night", "PreyNear", 0),
                               ("SeekShelter", "Stormy", None, None, 0), ("Rest", None, "Day", None, 0)}


def api_agent(*responses):
    client = Mock()
    client.chat.completions.create.side_effect = [
        SimpleNamespace(choices=[SimpleNamespace(message=SimpleNamespace(content=r))]) for r in responses]
    return ConfigAgent("api", client=client, model="fixture")


def test_api_schema_feedback_and_limit():
    agent = api_agent("broken", showcase(True).model_dump_json(), showcase(False).model_dump_json())
    assert agent.generate("雨林") == showcase(False).entities
    assert len(agent.attempts) == 3
    params = agent.client.chat.completions.create.call_args.kwargs
    assert [m["content"] for m in params["messages"][3::2]] == [a.feedback for a in agent.attempts[:2]]
    assert params["response_format"] == response_format()
    schema = response_format()["json_schema"]["schema"]
    for item in [schema, *schema["$defs"].values()]:
        if "properties" in item:
            assert set(item["required"]) == set(item["properties"]) and not item["additionalProperties"]
    agent = api_agent("{}", "{}", "{}")
    with pytest.raises(ValueError, match="三轮"):
        agent.generate()
    assert len(agent.attempts) == 3


@pytest.mark.parametrize("name,size,mode,fmt,errors", [
    ("T_Eco_Test.png", (1024,256), "RGB", "PNG", set()),
    ("bad.png", (601,128), "L", "PNG", {"texture_name", "resolution", "color"}),
    ("T_Eco_Test.png", (512,2048), "RGBA", "PNG", {"resolution"}),
    ("T_Eco_Test.png", (32,32), "RGB", "JPEG", {"png"}),
])
def test_texture(tmp_path, name, size, mode, fmt, errors):
    path = tmp_path / name
    assert "missing" in codes(validate_texture(path))
    Image.new(mode, size).save(path, fmt)
    assert codes(validate_texture(path)) == errors
    path.write_bytes(b"invalid")
    assert "invalid_image" in codes(validate_texture(path))


@pytest.mark.parametrize("rate,width,seconds,errors", [
    (22050,2,1,set()), (24000,2,.101,set()), (44100,2,15,set()), (48000,2,1,set()),
    (16000,1,1,{"pcm","rate"}), (48000,2,.1,{"duration"}), (48000,2,15.01,{"duration"}),
])
def test_audio(tmp_path, rate, width, seconds, errors):
    path = tmp_path / "S_Eco_Line.wav"
    with wave.open(str(path), "wb") as wav:
        wav.setparams((1, width, rate, 0, "NONE", "pcm"))
        wav.writeframes(bytes(int(rate * seconds) * width))
    assert codes(validate_audio(path)) == errors
    path.write_bytes(path.read_bytes()[:-40])
    assert "truncated" in codes(validate_audio(path))


def test_invalid_wav(tmp_path):
    path = tmp_path / "bad.wav"
    assert codes(validate_audio(path)) == {"missing", "audio_name"}
    path.write_bytes(b"not wav")
    assert codes(validate_audio(path)) == {"invalid_wav", "audio_name"}
    path.write_bytes(bytes(5*1024*1024+1))
    assert "size" in codes(validate_audio(path))


def test_wav_bit_depth_not_rounded_to_16(tmp_path):
    path = tmp_path / "S_Eco_12bit.wav"
    with wave.open(str(path), "wb") as wav:
        wav.setparams((1, 2, 48000, 0, "NONE", "pcm"))
        wav.writeframes(bytes(96000))
    raw = bytearray(path.read_bytes())
    raw[34:36] = (12).to_bytes(2, "little")
    path.write_bytes(raw)
    assert codes(validate_audio(path)) == {"pcm"}


def test_sdk_request_with_local_transport(monkeypatch, tmp_path):
    import httpx2
    import openai

    requests = []

    def respond(request):
        requests.append((str(request.url), json.loads(request.content)))
        data = showcase(inject_demo_defect=len(requests) == 1)
        return httpx2.Response(200, json={
            "id": "fixture", "object": "chat.completion", "created": 0, "model": "eco-model",
            "choices": [{"index": 0, "finish_reason": "stop",
                         "message": {"role": "assistant", "content": data.model_dump_json()}}],
        })

    monkeypatch.setenv("OPENAI_API_KEY", "local-test-key")
    monkeypatch.setenv("OPENAI_BASE_URL", "https://example.invalid/v1")
    monkeypatch.setenv("OPENAI_MODEL", "eco-model")
    create_client = openai.OpenAI
    with httpx2.Client(transport=httpx2.MockTransport(respond)) as client:
        monkeypatch.setattr(openai, "OpenAI", lambda **kwargs: create_client(http_client=client, **kwargs))
        result = run_pipeline("雨林测试", mode="api", audio="tone", out=tmp_path)
    assert result.success, result.error
    assert len(requests) == 2 and requests[0][0] == "https://example.invalid/v1/chat/completions"
    assert requests[0][1]["model"] == "eco-model"
    assert requests[0][1]["response_format"] == response_format()
    assert requests[1][1]["messages"][-1]["content"] == result.attempts[0].feedback
    assert "local-test-key" not in result.model_dump_json()


def test_v3_workspace_priority_roundtrip(tmp_path):
    from v3.compiler import read_bundle
    from v3.pipeline import build_golden_bundle
    from v3.studio_helpers import Book

    seed, workspace = tmp_path / "seed", tmp_path / "v3_workspace"
    assert build_golden_bundle(seed).report.valid
    book = Book.load(seed)
    unit = book.unit("ECO_CAMP_NPC_001")
    assert unit.order[:2] == ["Danger", "Weather"]
    unit.order[0], unit.order[1] = unit.order[1], unit.order[0]
    updated = book.edit(unit)
    updated.save(workspace, workspace=True)
    manifest, tables, report = read_bundle(workspace)
    assert report.valid and len(manifest.entities) == 4 and len(tables) == 6
    assert tables == updated.tables
    assert "Weather" in next(r for r in tables["DT_EcoEntityMaster"]
                             if r["Name"] == "ECO_CAMP_NPC_001")["AdvancedBehaviorTables"][0]["BehaviorTable"]


@pytest.fixture(scope="module")
def demo(tmp_path_factory):
    folder = tmp_path_factory.mktemp("rainforest")
    result = run_pipeline(out=folder)
    assert result.success, result.error
    return folder


def test_end_to_end(demo, tmp_path):
    result = PipelineRunResult.model_validate_json((demo/"PipelineRunResult.json").read_bytes())
    assert result.success and result.qa.passed and result.qa.references == 6
    assert result.qa.textures == result.qa.audio == 3
    assert [a.passed for a in result.attempts] == [False, True]
    table = read(demo/TABLE)
    assert [r.pop("Name") for r in table] == [e.EntityId for e in result.entities]
    assert EntityBatch(entities=table).entities == result.entities
    assert set(table[0]["BodyTintColor"]) == set("RGBA")
    for entry in result.manifest.assets:
        path = demo / entry.file
        assert valid_reference(entry.ue_path, entry.kind)
        if entry.kind == "Texture":
            with Image.open(path) as im:
                assert im.size == (512,512) and im.mode == "RGBA" and im.getpixel((0,0))[3] == 0
        else:
            with wave.open(str(path), "rb") as wav:
                assert (wav.getframerate(), wav.getsampwidth(), wav.getnchannels()) == (48000, 2, 1)
    assert run_pipeline(out=tmp_path).success
    for path in demo.rglob("*"):
        if path.is_file():
            assert path.read_bytes() == (tmp_path / path.relative_to(demo)).read_bytes()


def test_reference_integrity(demo, tmp_path):
    from shutil import copytree
    copytree(demo, tmp_path, dirs_exist_ok=True)
    rows = read(tmp_path / TABLE)
    rows[0]["PortraitTexture"] = r"C:\temp\T_Eco_local.png"
    rows[1]["Name"] = "WRONG"
    a,b,c = rows[2]["Dialogues"]
    a["AudioAsset"], b["AudioAsset"] = b["AudioAsset"], a["AudioAsset"]
    c["AudioAsset"] = "/Game/EcoForge/Generated/Audio/S_Eco_Rain.S_Eco_Other"
    write(tmp_path / "wrong.json", rows)
    qa = run_asset_qa(tmp_path, "wrong.json")
    assert not qa.passed
    assert {"row_name", "invalid_reference", "table_name", "extra_binding", "missing_binding"} <= codes(qa.issues)
    assert any("Greet" in i.message for i in qa.issues)
    manifest = read(tmp_path/"AssetManifest.json")
    manifest["assets"][0]["file"] = "../secret.png"
    manifest["assets"].append(manifest["assets"][1])
    write(tmp_path/"AssetManifest.json", manifest)
    assert codes(run_asset_qa(tmp_path).issues) == {"manifest_path", "extra_binding"}
    (tmp_path/"AssetManifest.json").unlink()
    assert "invalid_manifest" in codes(run_asset_qa(tmp_path).issues)


def test_offline_fallback(monkeypatch, tmp_path):
    def offline(*args):
        raise TimeoutError
    monkeypatch.setattr(EdgeTTSAudioProvider, "generate", offline)
    result = run_pipeline(out=tmp_path, audio="edge")
    assert result.success
    for item in result.manifest.assets:
        if item.kind == "Audio":
            assert "TimeoutError" in item.fallback_reason
            assert item.provider == "SyntheticToneAudioProvider"


def test_failed_qa_keeps_existing_table(monkeypatch, tmp_path):
    from aigc_media_pipe import ProceduralPortraitProvider
    (tmp_path/TABLE).write_bytes(b"existing")
    monkeypatch.setattr(ProceduralPortraitProvider, "generate", lambda *_: None)
    result = run_pipeline(out=tmp_path)
    assert not result.success and codes(result.qa.issues) == {"missing"}
    assert not read(tmp_path/"AssetQAReport.json")["passed"]
    assert (tmp_path/TABLE).read_bytes() == b"existing"
