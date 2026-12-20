"""One local job per process. Only UE may apply a validated candidate to the project."""
import json
import sys
from pathlib import Path

from town.definitions import SCOPES, VISUALS, VISUAL_ROWS, blocking_states
from town.contracts import ABILITY_ROWS, COMMON, PASSIVE, PARAMETERS, SPECIAL, OBJECTS, OWNERS
from town.pipeline import PROVIDERS as PIPELINE_PROVIDERS, build_golden_town
from town.providers import ReadOnlyStudioCodex
from town.studio_helpers import ACTIVE, GOLDEN, Book, Unit, generate, manual
from town.studio_references import check_walk, resolve_references
from town.studio_dialogue import Dialogue, NPCBasis
from town.studio_reply import StudioProvider, review
from town import independent_review, studio_skill
from town.validator import Rejected, require_valid


PROVIDERS = {**PIPELINE_PROVIDERS, "codex": ReadOnlyStudioCodex}


def serialize(unit):
    return dict(id=unit.entity, draft=unit.draft, paused=sorted(unit.paused))


def run(request, directory):
    op = request["op"]
    if op not in {"load", "generate", "validate", "publish"}:
        raise ValueError("未知操作")
    if not ACTIVE.exists():
        if ACTIVE.with_name(f".{ACTIVE.name}.previous").exists() or ACTIVE.with_name(f".{ACTIVE.name}.lock").exists():
            raise ValueError("四表发布未完成，请先检查发布锁及上次备份。")
        # The output directory is untracked. Bootstrap only the bundled starting data.
        if op == "load" and not GOLDEN.exists():
            require_valid(build_golden_town(GOLDEN).report)
    book = Book.load(ACTIVE if ACTIVE.exists() else GOLDEN)
    if op == "load":
        info = {}
        for row in ABILITY_ROWS:
            tag = row["AbilityTag"]["TagName"]
            if tag in PASSIVE:
                info[tag] = f"{tag}  ·  被动，授予后持续生效，不占用日程或反应"
                if tag == "Ability.Disguise":
                    info[tag] += "。同伴认得本人，目标阵营也视其为友方。"
                continue
            blocked = "、".join(blocking_states(row)) or "无"
            used = "、".join(row["RequiredFunctions"]) or "无"
            info[tag] = f"{tag}  ·  {row['AbilityClass'].split('.')[-1]}\n所需功能  {used}\n全程阻塞状态  {blocked}"
            scope = row.get("DefaultTargetScope", "Inherit")
            info[tag] += "\n默认匹配  " + ("按目标类型" if scope == "Inherit" else SCOPES[scope])
            roles = dict.fromkeys(step["Arg"] for step in row["Steps"] if step["Op"] == "GetBinding")
            if roles:
                info[tag] += "\n交互目标（同类型沿用日程选择）  " + "、".join(roles)
        from town.contracts import CONDITIONS, TRIGGER_LABELS
        from town.validator import CONDITIONAL
        return dict(extraConditions={key: dict(label=name, values=values)
                                     for key, (name, values) in CONDITIONS.items()},
                    triggerLabels=TRIGGER_LABELS, objectTriggers=sorted(CONDITIONAL),
                    abilityInfo=info, passive=PASSIVE, parameters=PARAMETERS, batch=book.batch, roster=[serialize(book.unit(key)) for key in book.manifest.npcs],
                    library=book.library, common=COMMON, abilities=SPECIAL, visuals=VISUALS, objects=OBJECTS, owners=["", *OWNERS],
                    visualMeshes={row["Name"]: row["Mesh"] for row in VISUAL_ROWS},
                    blank=serialize(manual(book.next_id("Town"), "Town")))
    if request["base"] != book.batch:
        raise ValueError("源数据已更改，请重新加载后再编辑。")
    key = request["id"]
    existing = key in book.manifest.npcs
    if key != book.next_id("Town") and not existing:
        raise ValueError("无效的 NPC ID，请重新加载。")
    if op == "generate":
        provider = request["provider"]
        online = provider != "mock"
        prompt, faction = request["prompt"], request["faction"]
        if online:
            dialogue = Dialogue(request, "npc", NPCBasis)
            if dialogue.basis:
                faction = dialogue.basis["draft"]["faction"]
            examples, issues = resolve_references(book, "\n".join([*dialogue.prior_text, prompt]))
            provider = StudioProvider(PROVIDERS[provider](), examples, issues, dialogue)
        elif "conversation" in request:
            raise ValueError("离线模板不能继续在线对话。")
        result, changed = generate(book, key, prompt, provider, faction=faction)
        if online and provider.reply and not result.report.valid:
            unsupported = provider.reply.status == "unsupported"
            if not unsupported and any(e.path == "pipeline" for e in result.report.errors):
                # A failed repair transport is not a new turn. Do not send CLI diagnostics
                # back to the model through the transcript.
                return dict(ok=False, error="生成或修复未完成，原方案和输入已保留。请检查服务后重试。")
            checks = issues + ([] if unsupported else [
                f"{e.path} · {e.code} · {e.message}" for e in result.report.errors[:6]])
            rejected = dict(ok=False, skillRevision=studio_skill.revision(), error="需求无法满足" if unsupported else "生成的配置未通过校验",
                            reply=dict(**provider.reply.model_dump(), checks=checks))
            notes = [rejected["error"], *provider.reply.gaps, *provider.reply.alternatives, *checks]
            return dialogue.attach(rejected, None, notes)
        require_valid(result.report)
        if changed is None:
            raise ValueError("生成失败，未发布数据。")
        unit = changed.unit(key)
        # A normalized unit holds only bindings. Keep new definitions until publish.
        unit.draft["customReactions"] = [row for id_, row in changed.library.items()
                                         if id_ not in book.library]
        assessments = {}
        if online:
            notes = issues + check_walk(prompt, unit.draft, examples, issues)
            if notes:
                # Validate the exact proposed unit again after any local correction.
                book.edit(unit)
            # Assess only the repaired, normalized and locally corrected proposal.
            assessments["selfStatus"] = provider.reply.status
            (directory / "reviewing").touch()
            assessments["independentReview"] = independent_review.assess(
                request["provider"], "npc", prompt,
                lambda: independent_review.npc_evidence(
                    unit, changed.library, serialize(book.unit(key)) if existing else None, examples, issues),
                dialogue=dialogue)
            reply = review(provider.reply, prompt, unit, changed.library, faction,
                           repaired="repair" in result.runs[0], notes=notes)
            if examples:
                reply["checks"].insert(0, "已提供参考配置  " + "、".join(
                    f"{r['npcId']} {r['displayName']}" for r in examples))
        else:
            reply = dict(status="mock", satisfied=[], gaps=[], alternatives=[], missingAbilities=[],
                         checks=["离线模板未调用 AI，不会判断自然语言需求。"])
        response = dict(unit=serialize(unit), library=changed.library, reply=reply,
                        visualMeshes={row['Name']: row['Mesh'] for row in VISUAL_ROWS}, **assessments)
        if online:
            response["skillRevision"] = studio_skill.revision()
            dialogue.attach(response, response["unit"], [
                *reply["gaps"], *reply["alternatives"], *reply["satisfied"], *reply["checks"]])
        return response
    unit = Unit(key, request["draft"], set(request["paused"]))
    if not unit.paused.issubset(unit.order):
        raise ValueError("停用列表含未挂载的反应")
    changed = book.edit(unit)
    if op == "publish":
        changed.save(directory / "candidate")
    return dict(batch=changed.batch, warnings=[e.message for e in changed.report.warnings])


def main(job):
    try:
        data = run(json.loads((job / "request.json").read_text(encoding="utf-8-sig")), job)
        result = {"ok": True, **data}
    except Rejected as error:
        result = dict(ok=False, error="\n".join(
            f"{e.path} · {e.code} · {e.message}" for e in error.report.errors[:6]))
    except Exception as error:
        result = dict(ok=False, error=f"{type(error).__name__} · {str(error)[:1200]}")
    (job / "response.json").write_text(json.dumps(result, ensure_ascii=False), encoding="utf-8")


if __name__ == "__main__":
    main(Path(sys.argv[1]))
