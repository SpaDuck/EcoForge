"""Pure transport doubles for multi-round generation. No UE asset writes or online calls."""
import json
from copy import deepcopy
from unittest.mock import Mock

import pytest

import ability_studio as abilities
import editor_studio as studio
from town import independent_review as peer
from town.pipeline import build_golden_town
from town.studio_dialogue import Dialogue
from town.studio_helpers import Book


def finding(n, evidence, verdict="met"):
    return dict(number=n, verdict=verdict, evidence=[evidence], reason="本轮复评用的私有评语")


def assess_all(data, schema):
    return dict(findings=[finding(c["number"], next(iter(data["facts"]))) for c in data["clauses"]])


@pytest.fixture
def reviewer(monkeypatch):
    model = Mock()
    model._request.side_effect = assess_all
    monkeypatch.setattr(peer, "new_reviewer", lambda _: model)
    return model


@pytest.fixture
def npc(tmp_path, monkeypatch):
    root = tmp_path / "source"
    build_golden_town(root)
    monkeypatch.setattr(studio, "ACTIVE", root)
    author = Mock()
    monkeypatch.setattr(studio.PROVIDERS["codex"], "_request", author)
    book = Book.load(root)
    request = dict(op="generate", provider="codex", base=book.batch, id="100001", faction="Town",
                   prompt="速度设成 310")
    return author, book, request


def reply(draft):
    return dict(reply=dict(status="full", satisfied=["生成方专用说明"], alternatives=[], gaps=[]),
                draft=deepcopy(draft))


def test_npc_candidate_not_published_base_and_new_review(tmp_path, npc, reviewer):
    author, book, req = npc
    draft = book.unit("100001").draft
    first = reply(dict(draft, baseMoveSpeed=310))
    second = reply(dict(first["draft"], baseMoveSpeed=370))
    third = reply(dict(second["draft"], displayName="临时角色"))
    author.side_effect = [first, second, third]
    r1 = studio.run(req, tmp_path)
    req2 = dict(req, prompt="改为 370", conversation=r1["conversation"])
    r2 = studio.run(req2, tmp_path)
    r3 = studio.run(dict(req, prompt="只改名字", conversation=r2["conversation"]), tmp_path)
    sent = author.call_args_list[-1].args[0]
    assert sent["revision"]["basis"] == r2["unit"]
    assert "currentNPC" not in sent and sent["request"] == "只改名字"
    assert "移速 310 → 370" in r2["changes"] and "姓名" in r3["changes"]
    assert r3["unit"]["draft"]["baseMoveSpeed"] == 370
    assert r1["unit"]["draft"]["baseMoveSpeed"] == 310
    assert len(r3["conversation"]["turns"]) == 3
    assert reviewer._request.call_count == 3
    blind = reviewer._request.call_args.args[0]
    assert blind["turns"] == ["速度设成 310", "改为 370", "只改名字"]
    assert blind["comparisonBase"] == r2["unit"]
    assert "生成方专用说明" not in str(blind) and "本轮复评用的私有评语" not in str(blind)
    assert "feedback" not in str(blind) and "conversation" not in str(r3["unit"])
    assert not (tmp_path / "candidate").exists()
    assert book.batch == Book.load(studio.ACTIVE).batch
    studio.run(dict(op="publish", base=book.batch, **r3["unit"]), tmp_path)
    for path in (tmp_path / "candidate").glob("*.json"):
        assert "生成方专用说明" not in path.read_text(encoding="utf8")
    assert not any(k in author.call_args_list[0].args[0] for k in ("revision", "turns"))


def test_unmet_previous_findings_only_go_to_author(tmp_path, npc, reviewer):
    author, book, req = npc
    draft = book.unit(req["id"]).draft
    author.side_effect = [reply(draft), reply(dict(draft, baseMoveSpeed=310))]
    reviewer._request.side_effect = [
        dict(findings=[finding(1, "身份与授予", "unmet")]),
        dict(findings=[finding(1, "身份与授予"), finding(2, "身份与授予")])]
    bad = studio.run(req, tmp_path)
    assert bad["independentReview"]["status"] == "blocked"
    original = deepcopy(bad)
    good = studio.run(dict(req, conversation=bad["conversation"], prompt="修正复评指出的问题"), tmp_path)
    assert "本轮复评用的私有评语" in str(author.call_args.args[0]["revision"])
    assert "本轮复评用的私有评语" not in str(reviewer._request.call_args.args[0])
    assert bad == original and good["independentReview"]["status"] == "passed"


def test_npc_unsupported_turn_and_custom_reaction_survive(tmp_path, npc, reviewer):
    author, book, req = npc
    draft = deepcopy(book.unit(req["id"]).draft)
    custom = dict(book.library["400001"], reactionId="499999", displayName="测试专用反应")
    draft.update(reactionIds=["499999"], customReactions=[custom])
    unsupported = dict(reply=dict(status="unsupported", satisfied=[], gaps=["不支持飞行"], alternatives=[]),
                       draft=None)
    author.side_effect = [reply(draft), unsupported, reply(draft)]
    first = studio.run(req, tmp_path)
    failed = studio.run(dict(req, prompt="再加飞行", conversation=first["conversation"]), tmp_path)
    assert not failed["ok"] and "unit" not in failed
    conversation = failed["conversation"]
    assert conversation["basisTurn"] == 1 and conversation["basis"] == first["unit"]
    assert "不支持飞行" in conversation["turns"][1]["feedback"]
    last = studio.run(dict(req, prompt="取消飞行", conversation=conversation), tmp_path)
    basis = author.call_args.args[0]["revision"]["basis"]
    assert basis["draft"]["customReactions"][0]["displayName"] == "测试专用反应"
    assert last["unit"]["draft"]["customReactions"] == first["unit"]["draft"]["customReactions"]
    assert reviewer._request.call_count == 2
    assert last["conversation"]["basisTurn"] == 3


def test_unsupported_first_round_is_revisable_without_candidate(tmp_path, npc, reviewer):
    author, book, req = npc
    author.side_effect = [dict(reply=dict(status="unsupported", satisfied=[], gaps=["没有飞行"], alternatives=[]),
                               draft=None), reply(book.unit(req["id"]).draft)]
    first = studio.run(dict(req, prompt="飞起来"), tmp_path)
    assert not first["ok"] and first["conversation"]["basis"] is None
    assert first["conversation"]["basisTurn"] == 0
    result = studio.run(dict(req, prompt="不飞了，改成走路", conversation=first["conversation"]), tmp_path)
    context = author.call_args.args[0]
    assert "currentNPC" in context and context["revision"]["basis"] is None
    assert result["conversation"]["basisTurn"] == 2 and reviewer._request.call_count == 1


@pytest.mark.parametrize("patch", [
    {"provider": "openai"}, {"provider": "mock"}, {"base": "changed"}, {"id": "100003"},
    {"prompt": " \n "},
])
def test_scope_change_or_empty_followup_is_rejected_before_any_call(tmp_path, npc, reviewer, patch):
    author, book, req = npc
    author.return_value = reply(book.unit(req["id"]).draft)
    first = studio.run(req, tmp_path)
    update = dict(req, conversation=first["conversation"])
    with pytest.raises(ValueError):
        studio.run({**update, **patch}, tmp_path)
    assert author.call_count == reviewer._request.call_count == 1


def ability(prompt, **options):
    return dict(prompt=prompt, provider="codex", actions=["Wait", "Say", "End"],
                hints={"Say":"台词", "Wait":"等待", "End":"结束"}, **options)


def plan(seconds):
    return dict(status="full", summary="仅给生成方的上一版说明", gaps=[], defaultTargetScope="HomeTown",
                steps=[dict(Op="Wait", Arg="", Seconds=seconds, Limit=0, OnFailure=0)])


def test_ability_rescreens_and_allows_explicitly_replaced_condition(tmp_path, reviewer):
    transport = Mock()
    select = dict(actions=["Wait"], unsupported="")
    transport._request.side_effect = [select, plan(2), select, plan(5)]
    reviewer._request.side_effect = [
        dict(findings=[finding(1,"步骤1")]),
        dict(findings=[finding(1,"步骤1","replaced"), finding(2,"步骤1")])]
    r1 = abilities.generate_reviewed(ability("等2秒"), tmp_path, transport)
    r2 = abilities.generate_reviewed(ability("改成5秒", conversation=r1["conversation"]), tmp_path, transport)
    first_pass, second_pass = [call.args[0] for call in transport._request.call_args_list[-2:]]
    assert first_pass["revision"] == second_pass["revision"]
    assert first_pass["revision"]["basis"]["steps"][0]["Seconds"] == 2
    assert "cpp" not in first_pass and "cpp" in second_pass
    assert "仅给生成方的上一版说明" not in str(reviewer._request.call_args.args[0])
    assert r2["steps"][0]["Seconds"] == 5 and "步骤 1" in r2["changes"]
    assert r2["independentReview"]["status"] == "passed"
    assert [x["turn"] for x in r2["independentReview"]["items"]] == [1,2]
    assert r2["conversation"]["basis"]["defaultTargetScope"] == "HomeTown"


def test_ability_unavailable_then_available_and_retry(tmp_path, reviewer):
    transport = Mock()
    transport._request.side_effect = [dict(actions=[], unsupported="没有扣钱能力"),
                                      dict(actions=["Wait"], unsupported=""), plan(2)]
    blocked = abilities.generate_reviewed(ability("扣钱"), tmp_path, transport)
    assert not blocked["steps"] and "independentReview" not in blocked
    r2 = abilities.generate_reviewed(ability("取消扣钱，改为等两秒", conversation=blocked["conversation"]),
                                      tmp_path, transport)
    assert r2["steps"] and r2["conversation"]["basisTurn"] == 2
    assert "没有扣钱能力" in str(transport._request.call_args.args[0]["revision"])
    assert reviewer._request.call_count == 1
    tampered = deepcopy(r2["conversation"])
    tampered["basis"]["steps"][0]["Op"] = "unregistered"
    with pytest.raises(ValueError, match="未登记"):
        abilities.generate(ability("新要求", conversation=tampered), transport)
    assert transport._request.call_count == 3


@pytest.mark.parametrize("findings, expected", [
    ([finding(1, "步骤1")], "failed"),
    ([finding(1, "步骤1"), finding(2, "步骤1", "replaced")], "failed"),
    ([finding(1, "步骤1", "unmet"), finding(2, "步骤1")], "blocked"),
    ([finding(1, "步骤1", "replaced"), finding(2, "步骤1", "uncertain")], "uncertain"),
])
def test_previous_requirements_cannot_silently_disappear(reviewer, findings, expected):
    reviewer._request.side_effect = None
    reviewer._request.return_value = dict(findings=findings)
    request = ability("不改台词")
    initial = Dialogue(request, "ability", abilities.AbilityBasis)
    prev = initial.attach({}, None, ["旧说明"])["conversation"]
    latest = Dialogue(ability("改为5秒", conversation=prev), "ability", abilities.AbilityBasis)
    result = peer.assess("codex", "ability", latest.prompt,
                         lambda: dict(facts={"步骤1": {}}), dialogue=latest)
    assert result["status"] == expected


def test_no_dialogue_for_mock(tmp_path, npc, reviewer):
    author, _, req = npc
    result = studio.run(dict(req, provider="mock"), tmp_path)
    assert "conversation" not in result
    author.assert_not_called()
    reviewer._request.assert_not_called()


def test_technical_repair_error_does_not_become_chat_history(tmp_path, npc, reviewer):
    author, book, req = npc
    draft = book.unit(req["id"]).draft
    author.return_value = reply(draft)
    initial = studio.run(req, tmp_path)
    draft["schedule"][0]["end"] -= 1
    author.side_effect = [reply(draft), RuntimeError("simulated private transport diagnostics")]
    result = studio.run(dict(req, prompt="调整日程", conversation=initial["conversation"]), tmp_path)
    assert not result["ok"] and "conversation" not in result
    assert "simulated private" not in str(result)
    assert reviewer._request.call_count == 1


def test_preserve_old_candidate_but_review_again_after_timeout(tmp_path, reviewer):
    transport = Mock()
    select = dict(actions=["Wait"], unsupported="")
    transport._request.side_effect = [select, plan(2), select, plan(3)]
    reviewer._request.side_effect = [TimeoutError("private credentials"),
                                    dict(findings=[finding(1, "步骤1", "replaced"), finding(2, "步骤1")])]
    first = abilities.generate_reviewed(ability("等2秒"), tmp_path, transport)
    assert first["independentReview"]["status"] == "failed"
    assert "private credentials" not in str(first["conversation"])
    second = abilities.generate_reviewed(ability("改成3秒", conversation=first["conversation"]), tmp_path, transport)
    assert second["independentReview"]["status"] == "passed"
    assert second["conversation"]["basis"]["steps"][0]["Seconds"] == 3
    assert reviewer._request.call_count == 2
