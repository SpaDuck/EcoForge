"""No network, editor, staging or writes to the live tables."""
import json
from pathlib import Path
from subprocess import TimeoutExpired
from types import SimpleNamespace
from unittest.mock import Mock

import pytest

import ability_studio
from town import independent_review as peer
from town.studio_helpers import Unit


def finding(n=1, verdict="met", evidence="步骤1"):
    return dict(number=n, verdict=verdict, evidence=[evidence], reason="核对实际等待时长")


def evaluate(monkeypatch, reply, prompt="等 3 秒"):
    service = Mock()
    if isinstance(reply, Exception):
        service._request.side_effect = reply
    else:
        service._request.return_value = dict(findings=reply)
    monkeypatch.setattr(peer, "new_reviewer", lambda provider: service)
    result = peer.assess("codex", "ability", prompt, lambda: dict(facts={"步骤1": dict(Op="Wait", Seconds=3)}))
    service._request.assert_called_once()
    return result


@pytest.mark.parametrize("items,status", [
    ([finding(1), finding(2)], "passed"),
    ([finding(1, "external"), finding(2)], "conditional"),
    ([finding(1, "uncertain"), finding(2, "external")], "uncertain"),
    ([finding(2, "unmet"), finding(1, "uncertain")], "blocked"),
    ([finding(1), finding(1)], "failed"),
    ([finding(2)], "failed"),
    ([finding(1), finding(2), finding(3)], "failed"),
    ([finding(1, evidence="步骤99"), finding(2)], "failed"),
    ([finding(1, "approved"), finding(2)], "failed"),
    ([dict(finding(1), edit={"Seconds": 5}), finding(2)], "failed"),
    ([dict(finding(1), reason="  "), finding(2)], "failed"),
    ([], "failed"),
    (TimeoutExpired("private", 90), "failed"),
    (RuntimeError("private"), "failed"),
])
def test_gate(monkeypatch, items, status):
    result = evaluate(monkeypatch, items, "先等 3 秒，然后说「收工了，回家吧！」。")
    assert result["status"] == status
    assert "private" not in str(result)
    if status != "failed":
        assert [r["requirement"] for r in result["items"]] == ["先等 3 秒", "然后说「收工了，回家吧！」"]


def test_npc_includes_final_pauses_candidates_and_only_active_references():
    unit = Unit("100003", dict(displayName="老陈", specialAbilities=["Ability.Patrol"],
        schedule=[dict(requiredAbility="Ability.Move", oncePerSlot=True, weight=7,
            alternatives=[dict(requiredAbility="Ability.Patrol", weight=3)])],
        reactionIds=["400001", "400002"], customReactions=[]), {"400002"})
    library = {k: dict(requiredAbility="Ability.Interact", dialogueText=k)
               for k in ("400001", "400002", "400003")}
    context = peer.npc_evidence(unit, library, None, [], [])
    facts = context["facts"]
    assert facts["时段1"]["alternatives"][0]["weight"] == 3
    assert facts["时段1"]["oncePerSlot"] is True
    assert facts["反应顺序"]["order"] == unit.order
    assert facts["反应400001"]["enabled"] and not facts["反应400002"]["enabled"]
    assert "400003" not in str(context) and "Ability.Patrol" in facts
    assert facts["Ability.Patrol"]["steps"]
    assert library["400002"] == dict(requiredAbility="Ability.Interact", dialogueText="400002")


def test_temporary_session_has_no_self_assessment_or_unrelated_code(monkeypatch, tmp_path):
    calls = []
    def fake_run(argv, **kwargs):
        payload = json.loads(kwargs["input"].split("\n", 1)[1])
        schema = json.loads(Path(argv[argv.index("--output-schema")+1]).read_text(encoding="utf8"))
        calls.append((kwargs["cwd"], payload, schema))
        assert "--ephemeral" in argv and "--sandbox=read-only" in argv and "--ignore-user-config" in argv
        assert "shell_tool" in argv and "plugins" in argv
        reply = [
            dict(actions=["Wait", "Say"], unsupported=""),
            dict(status="full", summary="不能给复评看的自评", gaps=[], defaultTargetScope="Inherit",
                 steps=[dict(Op="Wait", Arg="", Seconds=1, Limit=0, OnFailure=0)]),
            dict(findings=[finding(1, "unmet")]),
        ][len(calls)-1]
        Path(argv[argv.index("-o")+1]).write_text(json.dumps(reply), encoding="utf8")
        return SimpleNamespace(returncode=0)
    monkeypatch.setattr("v3.providers.subprocess.run", fake_run)
    req = dict(prompt="等 3 秒", actions=["Wait", "Say"], hints={"Wait": "等待", "Say": "不应转发的说明"}, provider="codex")
    (tmp_path/"request.json").write_text(json.dumps(req))
    ability_studio.main(tmp_path)
    result = json.loads((tmp_path/"response.json").read_bytes())
    assert len({c[0] for c in calls}) == 3
    assert all(not Path(c[0]).exists() for c in calls)
    _, payload, schema = calls[-1]
    assert payload["request"] == req["prompt"]
    assert payload["facts"]["步骤1"]["Seconds"] == 1
    assert schema["$defs"]["Finding"]["additionalProperties"] is False
    assert set(payload["hints"]) == {"Wait"} and "cpp" in payload
    assert "不能给复评看的自评" not in str(payload) and "不应转发的说明" not in str(payload)
    assert not set(payload) & {"status", "summary", "gaps", "sourceActions", "reply", "checks"}
    assert result["status"] == "full" and result["independentReview"]["status"] == "blocked"
    assert result["steps"][0]["Seconds"] == 1 and "cpp" not in result


def test_no_steps_never_requests_review(monkeypatch, tmp_path):
    generator = Mock()
    generator._request.return_value = dict(actions=[], unsupported="没有可用动作")
    reviewer = Mock(side_effect=AssertionError("Unexpected call"))
    monkeypatch.setattr(peer, "new_reviewer", reviewer)
    result = ability_studio.generate_reviewed(dict(prompt="打开背包", provider="codex",
        actions=["Wait"], hints={"Wait": "等待"}), tmp_path, generator)
    assert result["status"] == "unsupported" and "independentReview" not in result
    reviewer.assert_not_called()
    assert not (tmp_path / "reviewing").exists()
