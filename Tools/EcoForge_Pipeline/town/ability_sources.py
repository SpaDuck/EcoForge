"""Read selected UE implementations. Neither a prompt nor a model supplies paths or symbols."""
import re
from pathlib import Path

TOWN = Path(__file__).resolve().parents[3] / "Source" / "EcoForge" / "Town"

# Only explicitly named dependencies may accompany the Run() dispatch snippets.
FILES = {
    "UNPCAbility_Program": "TownProgram.cpp", "FNPCAbilityDefinitionRow": "TownProgram.cpp",
    "FTownObjectQuery": "TownObjectCatalog.cpp", "UTownWorldSubsystem": "TownWorldSubsystem.cpp",
    "ATownWorldObject": "TownWorldObject.cpp", "UNPCAbility": "NPCAbility.cpp",
    "UNPCAbilityComponent": "NPCAbilityComponent.cpp", "ATownNPCCharacter": "TownNPCCharacter.cpp",
    "ATownAIController": "TownAIController.cpp",
    "UNPCBehaviorSchedulerComponent": "NPCBehaviorScheduler.cpp",
    "FTownVisualClips": "TownVisualClips.cpp",
    "UTownEventBoxComponent": "TownEventBox.cpp",
}


def methods(owner, *names):
    return tuple(f"{owner}::{name}" for name in names)


def program(*names):
    return methods("UNPCAbility_Program", *names)


def objects(*names):
    return methods("ATownWorldObject", *names)


def town(*names):
    return methods("UTownWorldSubsystem", *names)


def component(*names):
    return methods("UNPCAbilityComponent", *names)


COMMON = ("NextPC", *program("Begin", "Advance", "Cleanup", "Release"), *component("BlockedFunction"))
SCOPE = (*town("ResolveScope"), "FNPCAbilityDefinitionRow::ScopeFor")
QUERY = (*SCOPE, *town("SelectTarget"), *program("BindingChanged"))
CLAIM = objects("CanInteract", "CanClaim", "OnDuty", "TryClaimSlotWithPriority", "TryClaimSlot")
RELEASE = objects("EndInteraction", "ReleaseSlot", "RemoveOccupant")
TIMER = (*program("Step"), "UNPCAbility::Delay")
POINT_MOVE = (*program("PointMove", "Timeout", "MoveCompleted"), "UNPCAbility::Navigate")
PERSON = (*program("FindPerson", "Visible"), "UTownEventBoxComponent::RootBox", *town("PublicEventsFor"))
EVENTS = ("UNPCBehaviorSchedulerComponent::LocalEvents", *town("PublicEventsFor"))
AREA = ("LookupTag", *town("IsInsideArea"))
ACTIVITY = (*program("MatchesActivity"), *component("IsAbilityExecuting"))
DEPENDENCIES = {
    "FindLocalNPC": PERSON, "FindVisibleNPC": PERSON,
    "FindPlayer": (), "FindEnemy": (*methods("ATownNPCCharacter", "NearestEnemy", "IsHostileTo"), "ATownAIController::CanSee"),
    "RememberTarget": (), "RecallTarget": (), "HasTarget": (), "SavePosition": (),
    "MoveHome": POINT_MOVE, "ReturnToPosition": POINT_MOVE, "Wander": POINT_MOVE, "MoveAway": POINT_MOVE,
    "FollowTarget": (*program("Follow"), *TIMER, "ATownAIController::CancelNavigation"),
    "SetSpeed": program("RestoreSpeed"), "ResetSpeed": program("RestoreSpeed"),
    "ClearFocus": ("UNPCAbility::Focus",), "Gesture": (*TIMER, *methods("ATownNPCCharacter", "Gesture", "UpdateGesture")),
    "PlayEmote": (*TIMER, *methods("ATownNPCCharacter", "Emotes", "BeginEmote", "EndAttackOnce"), "FTownVisualClips::Fits"),
    "SayRandom": ("ATownNPCCharacter::Say",), "WaitRandom": TIMER,
    "IsVacant": objects("IsVacant", "FreeIndex"), "CanInteract": objects("CanInteract", "CanClaim", "OnDuty"),
    "OwnsSlot": objects("IsOccupiedBy"), "SetDoor": objects("TryOperateDoor", "CanOperateDoor", "SetDoorOpen"),
    "WithinDistance": (), "CanSeeTarget": program("Visible"), "IsHostile": ("ATownNPCCharacter::IsHostileTo",),
    "TargetHasState": ("LookupTag", *component("HasStateTag")), "TargetAbility": ("LookupTag", *component("IsAbilityExecuting")),
    "TargetActivity": ACTIVITY, "InArea": AREA, "TargetInArea": AREA,
    "CheckWeather": EVENTS, "CheckRaid": EVENTS, "TimeWindow": ("ParseWindow",),
    "WaitForVacancy": (*TIMER, *objects("IsVacant", "FreeIndex")), "WaitForTargetNear": TIMER,
    "WaitForTargetArea": (*TIMER, *AREA), "WaitForTargetActivity": (*TIMER, *ACTIVITY),
    "StunTarget": component("ApplyTimedStun", "EndTimedStun", "ActivateState", "RemoveStateTag", "HasStateTag"),
    "Abort": ("UNPCAbility::Fail",),
    "FindObject": (*QUERY, "ObjectType", "LookupTag", *objects("CanInteract")),
    "GetBinding": (*QUERY, "FTownObjectQuery::RoleTag", "FTownObjectQuery::Bind", *town("BindingId")),
    "FindNPC": (), "UseTarget": (),
    "PatrolPoint": (*SCOPE, *town("FindObjects")),
    "NextGuest": objects("NextGuest"),
    "MoveTo": (*program("MoveCompleted", "Timeout", "RemoteReady", "CanTravelBeforeStart"),
               *methods("UNPCAbility", "Navigate", "ApproachRemote", "CheckRemote"), *objects("GetStandLocation")),
    "FaceTarget": ("UNPCAbility::Focus",), "StopMove": ("ATownAIController::CancelNavigation",),
    "Say": ("ATownNPCCharacter::Say",), "PlayAnimation": (),
    "AttackOnce": (*TIMER, "UNPCAbility::Focus",
                   *methods("ATownNPCCharacter", "BeginAttackOnce", "EndAttackOnce", "Gesture")),
    "Wait": TIMER, "WaitUntil": (*TIMER, "LookupTag", *component("HasStateTag")),
    "HasState": ("LookupTag", *component("HasStateTag")),
    "AddState": ("LookupTag", *component("HasStateTag", "AddStateTag", "ActivateState")),
    "RemoveState": ("LookupTag", *component("RemoveStateTag")),
    "SendEvent": town("SendLocalEvent"),
    "ReserveObject": CLAIM,
    "Interact": (*objects("BeginInteraction", "InteractionKind", "ApproachFailed"), *CLAIM, *RELEASE),
    "ReleaseObject": RELEASE, "Serve": objects("TryServe", "CanServe", "NextGuest", "CompleteService"),
    "Loop": (), "Jump": (), "Chance": (), "End": (),
}


def _read(name):
    path = TOWN / name
    if path.resolve() != path or not path.is_file() or path.stat().st_size > 512_000:
        raise ValueError(f"无法读取指定的动作实现 {name}，请检查工程源码。")
    return path.read_text(encoding="utf-8-sig")


def _function(text, symbol):
    # The allowed definitions are top-level, with the closing brace in column zero.
    # Reject a changed layout instead of falling back to sending the entire file.
    pattern = rf"^\w[\w<>,: *&]*[ \t]{re.escape(symbol)}\([^;{{}}]*\)[ \t]*(?:const[ \t]*)?\n?\{{"
    found = list(re.finditer(pattern, text, re.MULTILINE))
    if len(found) == 1:
        match = found[0]
        body = re.match(r"[^\n}]*\}|[^\n]*\n(?:[ \t].*\n|\n)*\}", text[match.end():])
        if body:
            return text[match.start():match.end() + body.end()]
    raise ValueError(f"未能定位唯一的 C++ 函数 {symbol}，已停止生成。")


def _dispatch(run, selected):
    # Extract complete top-level branches, including the shared query reset and the
    # shared GetBinding/FindObject branch. Loop and Jump are implemented by NextPC.
    starts = list(re.finditer(r'^\t(?:else )?if \((Op(?:==|!=)"\w+"(?: (?:\|\||&&) Op(?:==|!=)"\w+")*)\)',
                              run, re.MULTILINE))
    if not starts or not starts[-1][1].startswith('Op!="Jump"'):
        raise ValueError("无法识别原子动作分派结构，已停止生成。")
    chunks = [run[:starts[0].start()].rstrip()]
    covered = {"Jump", "Loop"}
    # Removing the head of an if/else-if chain must not attach its first
    # retained branch to the independent query reset above it.
    kept_head = False
    for i, match in enumerate(starts):
        if match[0].startswith("\tif "):
            kept_head = False
        names = set(re.findall(r'Op=="(\w+)"', match[1]))
        if names.intersection(selected) or i == len(starts) - 1:
            end = starts[i + 1].start() if i + 1 < len(starts) else len(run)
            branch = run[match.start():end].rstrip()
            if not kept_head and branch.startswith("\telse if "):
                branch = "\t" + branch.removeprefix("\telse ")
            chunks.append(branch)
            kept_head = True
            if i != 0:  # The first shared query reset is not an implementation.
                covered.update(names)
    if missing := set(selected) - covered:
        raise ValueError("缺少原子动作的 C++ 实现 " + "、".join(sorted(missing)))
    return "\n".join(chunks)


def implementation(selected):
    """Extract once per request so that the second pass sees the current source tree."""
    if not selected or set(selected) - DEPENDENCIES.keys():
        raise ValueError("只能读取已登记原子动作的实现")
    files = {}
    snippets = {}

    def extract(symbol):
        filename = FILES[symbol.split("::")[0]] if "::" in symbol else "TownProgram.cpp"
        if filename not in files:
            files[filename] = _read(filename)
        return _function(files[filename], symbol)

    snippets["UNPCAbility_Program::Run (selected branches)"] = _dispatch(
        extract("UNPCAbility_Program::Run"), selected)
    for symbol in (*COMMON, *(dep for op in selected for dep in DEPENDENCIES[op])):
        if symbol not in snippets:
            snippets[symbol] = extract(symbol)
    if sum(len(source) for source in snippets.values()) > 60000:
        raise ValueError("所选源码片段过长，请缩小需求范围。")
    return snippets
