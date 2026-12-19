"""Two pass Ability Studio protocol. No external model calls or asset writes."""
import json
import re
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock

import pytest

from ability_studio import AbilityCodex, generate
from town import ability_sources as source


def request(*names):
    return dict(prompt="实际占床休息，不要只播放动作", actions=list(names),
                hints={name: "简述 " + name for name in names})


def screening(*ops):
    return dict(actions=list(ops), unsupported="" if ops else "不支持背包操作")


def result(op):
    return dict(status="full", summary="候选", gaps=[], defaultTargetScope="Inherit",
                steps=[dict(Op=op, Arg="", Seconds=1 if op == "Wait" else 0, OnFailure=0, Limit=0)])


def test_source_coverage_matches_ue_registry():
    text = (source.TOWN / "TownProgram.cpp").read_text(encoding="utf-8")
    registry = text.split("FTownProgram::Actions()", 1)[1].split("return Map;", 1)[0]
    names = set(re.findall(r'\{"(\w+)","\w+"\}', registry))
    assert set(source.DEPENDENCIES) == names
    for name in names:
        snippets = source.implementation([name])
        branch = snippets["NextPC"] if name in ("Loop", "Jump") else next(iter(snippets.values()))
        assert f'Op=="{name}"' in branch
        assert all(body in (source.TOWN / "TownProgram.cpp").read_text(encoding="utf-8")
                   for key, body in snippets.items() if key.startswith("UNPCAbility_Program::") and "Run" not in key)
    assert len(source.implementation(sorted(names))) > 25


def test_atom_library_and_query_roles_match_runtime():
    from town.contracts import needs_schedule_object
    cpp = (source.TOWN / "TownProgram.cpp").read_text(encoding="utf-8")
    groups = {key: re.findall(r'"(\w+)"', names) for key, names in
              re.findall(r'const TSet<FName> (Source|Select|Uses)=\{([^}]+)\}', cpp)}
    assert groups.keys() == {"Source", "Select", "Uses"}
    def needs(*names):
        return needs_schedule_object([dict(Op=op) for op in names])
    assert needs() and not needs("SavePosition", "Wander", "ReturnToPosition")
    for name in source.DEPENDENCIES:
        assert needs(name) == (name in groups["Source"] + groups["Uses"])
        assert needs("FindPlayer", name) == (name in groups["Source"])
        assert needs(name, "MoveTo") == (name not in groups["Select"])


def test_two_pass_multi_target_sequence():
    sequence = [("FindLocalNPC", "100001", 0), ("RememberTarget", "铁匠", 0),
                ("FindObject", "Interact.Forge", 0), ("MoveTo", "", 15),
                ("RecallTarget", "铁匠", 0), ("WaitForTargetArea", "Area.Town.Smithy", 15),
                ("MoveTo", "", 10), ("StunTarget", "", 5), ("End", "", 0)]
    names = list(dict.fromkeys(name for name, *_ in sequence))
    model = Mock()
    proposal = result("End")
    proposal["steps"] = [dict(Op=op, Arg=arg, Seconds=t, OnFailure=0, Limit=0) for op, arg, t in sequence]
    model._request.side_effect = [screening(*names), proposal]
    out = generate(request(*source.DEPENDENCIES), model)
    refs = model._request.call_args_list[1].args[0]["cpp"]
    assert out["steps"] == proposal["steps"] and out["sourceActions"] == names
    assert "UNPCAbilityComponent::ApplyTimedStun" in refs and "UTownWorldSubsystem::IsInsideArea" in refs
    assert "ATownNPCCharacter::BeginEmote" not in refs and "ATownNPCCharacter::BeginAttackOnce" not in refs


def test_find_npc_and_attack_source_preserves_independent_dispatch_chains():
    ops = ["FindNPC", "MoveTo", "FaceTarget", "AttackOnce", "Say", "End"]
    refs = source.implementation(ops)
    run = next(iter(refs.values()))
    assert '\n\tif (Op=="FindNPC")' in run and 'else if (Op=="FindNPC")' not in run
    assert 'else if (Op=="MoveTo")' in run and "Ref->NPCId==FName(*S.Arg)" in run
    assert 'else if (Op=="AttackOnce")' in run
    assert 'PlayAnimation(AnimAction, false)' in refs["ATownNPCCharacter::BeginAttackOnce"]
    assert "ATownNPCCharacter::EndAttackOnce" in refs
    for op in ("MoveTo", "AttackOnce", "Say", "End", "Loop", "Jump"):
        code = next(iter(source.implementation([op]).values()))
        assert '\n\telse if ' not in code.split('\n\tif (Op')[0]
        assert '\n\tif (Op' in code
    mixed = next(iter(source.implementation(["PatrolPoint", "FindNPC"]).values()))
    assert 'else if (Op=="FindNPC")' in mixed


def test_ahua_request_offline():
    ops = ["FindNPC", "MoveTo", "FaceTarget", "AttackOnce", "Say", "End"]
    req = dict(request(*ops), prompt="阿花每天中午找到100001的铁匠，攻击一次，并说你这个负心汉！")
    reply = result("End")
    reply["steps"] = [result(op)["steps"][0] for op in ops]
    reply["steps"][0]["Arg"] = "100001"
    reply["steps"][4]["Arg"] = "你这个负心汉！"
    model = Mock()
    model._request.side_effect = [screening(*ops), reply]
    assert generate(req, model)["steps"] == reply["steps"]
    first, second = [call.args[0] for call in model._request.call_args_list]
    assert "AttackOnce" in first["constraints"] and "每时段只执行一次" in second["constraints"]
    reply["steps"][3]["Arg"] = "damage=50"
    model._request.side_effect = [screening(*ops), reply]
    with pytest.raises(ValueError, match="仅播放表现"):
        generate(req, model)


def test_screen_first_then_only_selected_source_and_dependencies():
    req = request("Interact", "PlayAnimation", "Wait", "Serve")
    chosen = ["Interact", "Wait"]
    model = Mock()
    model._request.side_effect = [screening(*chosen), result("Interact")]
    reply = generate(req, model)
    first, second = [call.args for call in model._request.call_args_list]
    assert set(first[0]) == {"request", "constraints", "hints"}
    assert first[1]["properties"]["actions"]["items"]["enum"] == req["actions"]
    data, schema = second
    assert schema["$defs"]["Step"]["properties"]["Op"]["enum"] == chosen == data["actions"]
    assert list(data["hints"]) == chosen
    refs = data["cpp"]
    assert "Object->BeginInteraction" in next(iter(refs.values()))
    assert "TryClaimSlotWithPriority" in refs["ATownWorldObject::BeginInteraction"]
    assert "CanClaim" in refs["ATownWorldObject::TryClaimSlotWithPriority"]
    assert 'Op=="PlayAnimation"' not in next(iter(refs.values()))
    assert "ATownWorldObject::TryServe" not in refs
    assert "cpp" not in reply and reply["sourceActions"] == chosen


@pytest.mark.parametrize("bad", [
    screening("../../../private"), screening("ExecutePython"), screening("Say"),
    screening("Wait", "Wait"), dict(screening("Wait"), path="config.ini"),
])
def test_no_model_selected_file_or_inactive_action(bad, monkeypatch):
    model = Mock()
    model._request.return_value = bad
    reader = Mock(side_effect=AssertionError("should not read a file"))
    monkeypatch.setattr(source, "_read", reader)
    with pytest.raises(ValueError):
        generate(request("Wait"), model)
    reader.assert_not_called()
    model._request.assert_called_once()


@pytest.mark.parametrize("bad", [result("Say"), result("ExecutePython"),
                                  dict(result("Wait"), publish=True), dict(result("Wait"), sourceActions=["Say"]),
                                  dict(result("Wait"), patch="change.cpp")])
def test_composition_cannot_escape_screening_or_publish(bad):
    model = Mock()
    model._request.side_effect = [screening("Wait"), bad]
    with pytest.raises(ValueError):
        generate(request("Wait", "Say"), model)


def test_unsupported_skips_source_and_second_call(monkeypatch):
    model = Mock()
    model._request.return_value = screening()
    monkeypatch.setattr(source, "_read", Mock(side_effect=AssertionError("no source needed")))
    reply = generate(request("Wait"), model)
    assert reply["status"] == "unsupported" and not reply["steps"]
    model._request.assert_called_once()


def test_missing_function_fails_closed(monkeypatch):
    model = Mock()
    model._request.return_value = screening("Interact")
    original = source._read
    monkeypatch.setattr(source, "_read", lambda filename:
                        original(filename).replace("ATownWorldObject::BeginInteraction(", "Removed("))
    with pytest.raises(ValueError, match="BeginInteraction"):
        generate(request("Interact"), model)
    model._request.assert_called_once()


def test_codex_runs_in_read_only_temp_without_project_or_shell(monkeypatch):
    calls = []
    def run(argv, **kwargs):
        calls.append(argv)
        cwd = Path(kwargs["cwd"])
        assert cwd != source.TOWN and not cwd.is_relative_to(source.TOWN.parents[2])
        assert "--sandbox=read-only" in argv and "--ignore-user-config" in argv
        assert 'approval_policy="never"' in argv and 'web_search="disabled"' in argv
        disabled = {argv[i + 1] for i, arg in enumerate(argv) if arg == "--disable"}
        assert {"shell_tool", "unified_exec", "multi_agent", "apps", "plugins"} <= disabled
        assert ("bWaiting=true" in kwargs["input"]) == (len(calls) == 2)
        assert str(source.TOWN) not in kwargs["input"]
        assert not any("bWaiting=true" in arg for arg in argv)
        out = Path(argv[argv.index("-o") + 1])
        assert out.parent == cwd
        out.write_text(json.dumps(screening("Wait") if len(calls) == 1 else result("Wait")), encoding="utf-8")
        return SimpleNamespace(returncode=0)

    monkeypatch.setattr("v3.providers.subprocess.run", run)
    reply = generate(request("Wait"), AbilityCodex("fixture.exe", "fixture-model"))
    assert len(calls) == 2 and reply["sourceActions"] == ["Wait"]
