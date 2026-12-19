#include "TownProgram.h"
#include "NPCBehaviorScheduler.h"
#include "TownEventBox.h"
#include "NavigationSystem.h"
#include "Navigation/PathFollowingComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "TownTags.h"
#include "NPCAbilityComponent.h"
#include "TownAIController.h"
#include "TownNPCCharacter.h"
#include "TownWorldObject.h"
#include "TownWorldSubsystem.h"
#include "Engine/World.h"
#include "TimerManager.h"

const TMap<FName,FName>& FTownProgram::Actions()
{
	static const TMap<FName,FName> Map={
		{"FindObject","Query"},{"FindNPC","Query"},{"GetBinding","Query"},{"UseTarget","Query"},
		{"PatrolPoint","Query"},{"NextGuest","Query"},{"MoveTo","Move"},{"FaceTarget","Pose"},
		{"AttackOnce","Pose"},
		{"StopMove","Move"},{"PlayAnimation","Pose"},{"Say","Speech"},{"Wait","Time"},
		{"ReserveObject","Interact"},{"Interact","Interact"},{"ReleaseObject","Interact"},
		{"Serve","Interact"},{"HasState","Query"},{"WaitUntil","Time"},{"AddState","State"},
		{"RemoveState","State"},{"SendEvent","Event"},{"Loop","Flow"},{"Jump","Flow"},
		{"FindLocalNPC","Query"},
		{"FindVisibleNPC","Query"},
		{"FindEnemy","Query"},
		{"FindPlayer","Query"},
		{"RememberTarget","Query"},
		{"RecallTarget","Query"},
		{"MoveHome","Move"},
		{"SavePosition","Query"},
		{"ReturnToPosition","Move"},
		{"Wander","Move"},
		{"MoveAway","Move"},
		{"FollowTarget","Move"},
		{"SetSpeed","Move"},
		{"ResetSpeed","Move"},
		{"ClearFocus","Pose"},
		{"Gesture","Pose"},
		{"PlayEmote","Pose"},
		{"SayRandom","Speech"},
		{"IsVacant","Query"},
		{"CanInteract","Query"},
		{"OwnsSlot","Query"},
		{"SetDoor","Interact"},
		{"HasTarget","Query"},
		{"WithinDistance","Query"},
		{"CanSeeTarget","Query"},
		{"IsHostile","Query"},
		{"TargetHasState","Query"},
		{"TargetAbility","Query"},
		{"TargetActivity","Query"},
		{"InArea","Query"},
		{"TargetInArea","Query"},
		{"CheckWeather","Query"},
		{"CheckRaid","Query"},
		{"TimeWindow","Query"},
		{"WaitRandom","Time"},
		{"WaitForVacancy","Time"},
		{"WaitForTargetNear","Time"},
		{"WaitForTargetArea","Time"},
		{"WaitForTargetActivity","Time"},
		{"StunTarget","State"},
		{"Abort","Flow"},
		{"Chance","Flow"},{"End","Flow"}
	};
	return Map;
}

const TArray<FString>& FTownProgram::Options(FName Op)
{
	static const TMap<FName,TArray<FString>> Choices=[] {
		TMap<FName,TArray<FString>> List={
			{"PlayAnimation",{"Work","Sit","Sleep","Interact","Idle"}},
			{"Gesture",{"Bow","Nod","Shake","LookAround"}},
			{"SetDoor",{"Open","Close"}}, {"CheckRaid",{"Safe","UnderAttack"}},
			{"CheckWeather",{"Sunny","Rainy","Stormy"}}
		};
		ATownNPCCharacter::Emotes().GetKeys(List.FindOrAdd("PlayEmote"));
		return List;
	}();
	static const TArray<FString> Empty;
	const auto* Values=Choices.Find(Op);
	return Values ? *Values : Empty;
}

bool FTownProgram::NeedsObject(const TArray<FTownAction>& Steps)
{
	static const TSet<FName> Source={"UseTarget","GetBinding","NextGuest","PatrolPoint","Serve"};
	static const TSet<FName> Select={"FindObject","FindNPC","FindVisibleNPC","FindLocalNPC","FindEnemy","FindPlayer"};
	static const TSet<FName> Uses={"MoveTo","FaceTarget","AttackOnce","StunTarget","RememberTarget","FollowTarget","MoveAway","WithinDistance","HasTarget","CanSeeTarget","IsHostile","TargetHasState","TargetActivity","TargetAbility","TargetInArea","WaitForTargetActivity","WaitForTargetNear","WaitForTargetArea","IsVacant","CanInteract","OwnsSlot","ReserveObject","Interact","SetDoor","WaitForVacancy"};
	if (Steps.IsEmpty()) return true;
	bool bSelected=false;
	for (const auto& S : Steps)
	{
		if (Source.Contains(S.Op) || (!bSelected && Uses.Contains(S.Op))) return true;
		bSelected |= Select.Contains(S.Op);
	}
	return false;
}

TArray<FName> FTownProgram::Functions(const TArray<FTownAction>& Steps)
{
	TArray<FName> Result;
	for (const FTownAction& Step : Steps)
		if (const FName* Function=Actions().Find(Step.Op)) Result.AddUnique(*Function);
	return Result;
}

ETownTargetScope FNPCAbilityDefinitionRow::ScopeFor(FGameplayTag Target, ETownTargetScope Override, bool bZoned) const
{
	using S = ETownTargetScope;
	if (Override != S::Inherit) return Override;
	if (DefaultTargetScope != S::Inherit) return DefaultTargetScope;
	if (!bZoned) return S::Automatic; // Older maps have no area hierarchy.
	using namespace TownTags;
	if (AbilityTag == Ability_ServeCustomer || AbilityTag == Ability_DoorControl ||
		Target == Interact_TavernDoor || Target == Interact_TavernCounter ||
		Target == Interact_Forge || Target == Interact_BlacksmithStand) return S::HomePlace;
	if (Target == Interact_TavernSeat || Target == World_WalkPoint_Town ||
		Target == World_PatrolPoint_Town || AbilityTag == Ability_Patrol) return S::HomeTown;
	return S::Automatic;
}

void FNPCAbilityDefinitionRow::OnDataTableChanged(const UDataTable*, FName)
{
	if (AbilityClass && AbilityClass->IsChildOf(UNPCAbility_Program::StaticClass()))
		RequiredFunctions=FTownProgram::Functions(Steps);
}

namespace
{
FGameplayTag LookupTag(const FString& Name)
{
	return FGameplayTag::RequestGameplayTag(FName(*Name),false);
}
FGameplayTag ObjectType(const FString& Arg)
{
	return LookupTag(Arg.EndsWith(TEXT(",SelfOwner")) ? Arg.LeftChop(10) : Arg);
}
bool UsesState(FName Op)
{
	return Op=="HasState" || Op=="TargetHasState" || Op=="WaitUntil" || Op=="AddState" || Op=="RemoveState";
}
bool ParseWindow(const FString& Arg,int32& Start,int32& End)
{
	FString A,B;
	return Arg.Split(TEXT("-"),&A,&B) && LexTryParseString(Start,*A) && LexTryParseString(End,*B)
		&& FString::FromInt(Start)==A && FString::FromInt(End)==B
		&& Start>=0 && Start<1440 && End>=0 && End<=1440 && Start!=End;
}
int32 NextPC(const FTownAction& S,int32 I,bool Success,TMap<int32,int32>& Counts)
{
	if (!Success)
	{
		if (S.Op!="Loop" && S.Limit>0 && ++Counts.FindOrAdd(I)<=S.Limit) return I;
		Counts.Remove(I);
		return S.OnFailure ? S.OnFailure-1 : INDEX_NONE;
	}
	if (S.Op=="Loop" && ++Counts.FindOrAdd(I)<S.Limit) return FCString::Atoi(*S.Arg)-1;
	Counts.Remove(I);
	return S.Op=="Jump" ? FCString::Atoi(*S.Arg)-1 : I+1;
}
}

bool FTownProgram::Validate(const TArray<FTownAction>& Steps,FString& Error)
{
	Error.Reset();
	if (Steps.IsEmpty() || Steps.Num()>64) { Error=TEXT("能力需要 1 到 64 步"); return false; }
	for (int32 I=0;I<Steps.Num();++I)
	{
		const auto& S=Steps[I];
		const FName Op=S.Op;
		auto Fail=[&](FString Why){
			Error=FString::Printf(TEXT("第 %d 步 %s · %s"),I+1,*Op.ToString(),*Why);
			return false;
		};
		if (!Actions().Contains(Op)) return Fail(TEXT("未知动作"));
		if (!FMath::IsFinite(S.Seconds) || S.Seconds<0 || S.Seconds>3600 || S.Arg.Len()>128 ||
			S.Limit<0 || S.Limit>256 || (Op!="Loop" && S.Limit>5)) return Fail(TEXT("时间、参数长度或重试次数越界"));
		if (S.OnFailure && (S.OnFailure<=I+1 || S.OnFailure>Steps.Num())) return Fail(TEXT("失败分支必须指向后续步骤"));
		if (Op=="Loop" || Op=="Jump")
		{
			int32 Line=0;
			if (!LexTryParseString(Line,*S.Arg) || FString::FromInt(Line)!=S.Arg || Line<1 || Line>Steps.Num() ||
				(Op=="Loop" ? (Line>I || S.Limit<1) : Line<=I+1)) return Fail(TEXT("Loop 必须有次数并向前回跳，Jump 只能跳到后续行"));
		}
		if ((Op=="Jump" || Op=="Loop" || Op=="End" || Op=="Abort") && (S.OnFailure || (Op!="Loop" && S.Limit))) return Fail(TEXT("控制指令不能配置失败或重试"));
		if (Op=="Chance" && S.Seconds>1) return Fail(TEXT("概率应为 0 到 1"));
		if (Op=="AttackOnce" && (!S.Arg.IsEmpty() || S.Seconds!=0.f)) return Fail(TEXT("攻击一次只播放表现，无需参数或秒数"));
		if ((Op=="Wait" || Op=="WaitUntil") && S.Seconds<=0) return Fail(TEXT("等待需要正数秒"));
		if ((Op=="GetBinding" || Op=="SendEvent") && S.Arg.TrimStartAndEnd().IsEmpty()) return Fail(TEXT("需要参数"));
		FGuid MapId;
		if (Op=="GetBinding" && FGuid::Parse(S.Arg,MapId)) return Fail(TEXT("请使用目标类型或绑定名，不能指定地图实例"));
		if (Op=="GetBinding" && (FName(*S.Arg).IsNone() || S.Arg!=S.Arg.TrimStartAndEnd()))
			return Fail(TEXT("绑定名不能为 None 或带首尾空格"));
		if (Op=="GetBinding" && (S.Arg.StartsWith(TEXT("Interact.")) || S.Arg.StartsWith(TEXT("World."))) &&
			!FTownObjectQuery::RoleTag(FName(*S.Arg)).IsValid()) return Fail(TEXT("未登记的自动匹配类型"));
		if (UsesState(Op) && (!S.Arg.StartsWith(TEXT("State.")) || !LookupTag(S.Arg).IsValid())) return Fail(TEXT("状态未注册"));
		if (Op=="FindObject" && (!ObjectType(S.Arg).IsValid() ||
			(!S.Arg.StartsWith(TEXT("Interact.")) && !S.Arg.StartsWith(TEXT("World."))))) return Fail(TEXT("物品标签未注册"));
		if ((Op=="FindNPC" || Op=="FindLocalNPC" || Op=="FindVisibleNPC") && !S.Arg.IsEmpty() && !TownRowId::IsValid(FName(*S.Arg),'1')) return Fail(TEXT("NPC 编号无效"));
		static const TSet<FName> NoArg={"FindEnemy","FindPlayer","MoveHome","SavePosition","ReturnToPosition","ResetSpeed","ClearFocus","IsVacant","CanInteract","OwnsSlot","HasTarget","CanSeeTarget","IsHostile","WaitForVacancy","StunTarget"};
		static const TSet<FName> Timed={"WaitForVacancy","WaitForTargetNear","WaitForTargetArea","WaitForTargetActivity","Gesture","FollowTarget","WaitRandom","StunTarget"};
		static const TSet<FName> NoSeconds={"FindLocalNPC","FindVisibleNPC","FindEnemy","FindPlayer","RememberTarget","RecallTarget","SavePosition","SetSpeed","ResetSpeed","ClearFocus","PlayEmote","SayRandom","IsVacant","CanInteract","OwnsSlot","SetDoor","HasTarget","WithinDistance","CanSeeTarget","IsHostile","TargetHasState","TargetAbility","TargetActivity","InArea","TargetInArea","CheckWeather","CheckRaid","TimeWindow","Abort"};
		if (NoArg.Contains(Op) && !S.Arg.IsEmpty()) return Fail(TEXT("参数应留空"));
		if (Timed.Contains(Op) && S.Seconds<.1f) return Fail(TEXT("持续或超时至少 0.1 秒"));
		if (NoSeconds.Contains(Op) && S.Seconds!=0.f) return Fail(TEXT("秒数应为 0"));
		if (Op=="StunTarget" && S.Seconds>30.f) return Fail(TEXT("眩晕不能超过 30 秒"));
		if (!Options(Op).IsEmpty() && !Options(Op).Contains(S.Arg)) return Fail(TEXT("可选参数为 ")+FString::Join(Options(Op),TEXT(" / ")));
		if ((Op=="InArea" || Op=="TargetInArea" || Op=="WaitForTargetArea") &&
			(!S.Arg.StartsWith(TEXT("Area.")) || !LookupTag(S.Arg).IsValid())) return Fail(TEXT("需要已注册的区域标签"));
		if (Op=="TargetAbility" && (!S.Arg.StartsWith(TEXT("Ability.")) || !LookupTag(S.Arg).IsValid())) return Fail(TEXT("需要已注册的能力标签"));
		if (Op=="TargetActivity" || Op=="WaitForTargetActivity" || Op=="RememberTarget" || Op=="RecallTarget")
		{
			if (S.Arg.IsEmpty() || S.Arg.TrimStartAndEnd()!=S.Arg) return Fail(TEXT("名称必填且首尾不能有空格"));
			if ((Op=="RememberTarget" || Op=="RecallTarget") && S.Arg.Len()>32) return Fail(TEXT("临时槽名最多 32 个字符"));
		}
		int32 Start,End;
		if (Op=="TimeWindow" && !ParseWindow(S.Arg,Start,End)) return Fail(TEXT("填写起止分钟，例如 720-780 或 1320-360"));
		auto Range=[&](float Min,float Max) {
			float Value;
			return S.Arg.IsNumeric() && LexTryParseString(Value,*S.Arg) && FMath::IsFinite(Value) && Value>=Min && Value<=Max;
		};
		if ((Op=="WithinDistance" || Op=="WaitForTargetNear") && !Range(1,10000)) return Fail(TEXT("距离填 1 到 10000 厘米"));
		if ((Op=="Wander" || Op=="MoveAway") && !Range(100,5000)) return Fail(TEXT("移动距离填 100 到 5000 厘米"));
		if (Op=="FollowTarget" && !Range(100,2000)) return Fail(TEXT("跟随距离填 100 到 2000 厘米"));
		if (Op=="SetSpeed" && !Range(50,900)) return Fail(TEXT("步速填 50 到 900 厘米/秒"));
		if (Op=="WaitRandom" && !Range(.1f,S.Seconds)) return Fail(TEXT("最短等待应在 0.1 和最长秒数之间"));
		if (Op=="SayRandom")
		{
			TArray<FString> Lines;
			S.Arg.ParseIntoArray(Lines,TEXT("|"),false);
			if (Lines.Num()<2 || Lines.ContainsByPredicate([](const FString& L){return L.TrimStartAndEnd().IsEmpty();}))
				return Fail(TEXT("请用 | 分隔至少两句非空台词"));
		}
	}
	return true;
}

FString FTownProgram::Simulate(const TArray<FTownAction>& Steps,int32 FailAt)
{
	FString Result;
	if (!Validate(Steps,Result)) return Result;
	TMap<int32,int32> Counts;
	int32 I=0;
	for (int32 N=0;N<4096;++N)
	{
		if (I<0) return Result+TEXT("失败并清理");
		if (!Steps.IsValidIndex(I)) return Result+TEXT("完成并清理");
		const auto& S=Steps[I];
		const bool OK=I+1!=FailAt;
		if (N<80) Result+=FString::Printf(TEXT("%d.%s%s → "),I+1,*S.Op.ToString(),OK?TEXT(""):TEXT("×"));
		if (S.Op=="End") return Result+TEXT("完成并清理");
		if (S.Op=="Abort") return Result+TEXT("失败并清理");
		I=NextPC(S,I,OK,Counts);
	}
	return Result+TEXT("超过执行上限");
}

void UNPCAbility_Program::Initialize(UNPCAbilityComponent* Owner,const FNPCAbilityDefinitionRow& Definition)
{
	Super::Initialize(Owner,Definition);
	// A blocked step can take an explicit failure branch. Do not reject the whole
	// program just because a function used on a different path is unavailable.
	RequiredFunctions=Definition.ActivationFunctions;
	Steps=Definition.Steps;
}

bool UNPCAbility_Program::CanTravelBeforeStart(const FTownObjectRecord& Record) const
{
	if (Steps.IsEmpty()) return false;
	const auto& First=Steps[0];
	if (First.Op=="MoveTo") return true;
	if (Component()->BlockedFunction(TEXT("Query")).IsValid()) return false;
	if (First.Op=="FindObject" && (ObjectType(First.Arg)!=Record.Tag || Record.bDisabled ||
		Record.OccupiedSlots>=Record.Capacity)) return false;
	return (First.Op=="GetBinding" || First.Op=="UseTarget" || First.Op=="FindObject") &&
		!First.OnFailure && !First.Limit && Steps.Num()>1 && Steps[1].Op=="MoveTo";
}

void UNPCAbility_Program::RemoteReady(ATownWorldObject* Object)
{
	if (!bResumeStep) return Super::RemoteReady(Object);
	bResumeStep=false;
	if (!Object || (LookupType.IsValid() && Object->ObjectTag!=LookupType) ||
		(LookupOwner.IsValid() && Object->OwnerTag!=LookupOwner)) return Advance(false);
	if (!BoundRole.IsNone())
	{
		FTownObjectQuery Query;
		FString Problem;
		if (!Query.Bind(*Actor(),BoundRole,Problem) || (Query.Exact.IsValid() && Query.Exact!=Object->InstanceId))
			return Advance(false);
	}
	BoundObject=Object;
	Target=Object;
	Actor()->GetWorld()->GetSubsystem<UTownWorldSubsystem>()->OnBindingChanged.AddUObject(this,&ThisClass::BindingChanged);
	Run();
}

bool UNPCAbility_Program::CanStart(const FNPCAbilityContext& In) const
{
	if (!Super::CanStart(In) || Steps.IsEmpty() || Actor()->GetWorld()->GetTimeSeconds()<RetryAfter) return false;
	const auto* Object=In.TargetObject.Get();
	if (Steps[0].Op=="NextGuest" && !Steps[0].OnFailure && !Steps[0].Limit) return Object && Object->NextGuest();
	if (Steps[0].Op=="PatrolPoint" && !Steps[0].OnFailure && !Steps[0].Limit) return Object && In.TargetObjectTag.IsValid();
	return true;
}

bool UNPCAbility_Program::IsInteractingWith(const ATownWorldObject* Object) const { return Held.Get()==Object; }

void UNPCAbility_Program::Begin()
{
	Point=PC=Budget=0;
	bDone=false;
	Target=Context.TargetObject.Get();
	Counts.Reset();
	Run();
}

void UNPCAbility_Program::Advance(bool Success)
{
	if (!bRunning) return;
	Until=-1;
	const auto& S=Steps[PC];
	const int32 Prev=PC;
	PC=NextPC(S,PC,Success,Counts);
	Component()->LastActionResult=FString::Printf(TEXT("%d %s · %s"),Prev+1,*S.Op.ToString(),Success?TEXT("成功"):TEXT("失败"));
	RunningFunction=NAME_None;
	if (!Steps.IsValidIndex(PC))
	{
		bDone=true;
		if (!Success) return Fail(Component()->LastActionResult);
		Finish();
		return;
	}
	if (PC<=Prev) Delay(Success?.01f:.5f);
	else Run();
}

void UNPCAbility_Program::Step()
{
	if (!bRunning) return;
	if (bAttacking) { bAttacking=false; Actor()->EndAttackOnce(); Advance(true); }
	else if (bWaiting) { bWaiting=false; Advance(true); }
	else Run();
}

void UNPCAbility_Program::Timeout()
{
	if (!bMoving) return;
	if (AI()) AI()->CancelNavigation();
	MoveCompleted(false);
}

void UNPCAbility_Program::MoveCompleted(bool Success)
{
	if (!bMoving || !bRunning) return;
	bMoving=false;
	Actor()->GetWorldTimerManager().ClearTimer(Deadline);
	if (PointGoal.IsSet())
	{
		const FVector Delta=Actor()->GetActorLocation()-PointGoal.GetValue();
		PointGoal.Reset();
		return Advance(Success && Delta.Size2D()<=75. && FMath::Abs(Delta.Z)<=150.);
	}
	if (auto* Object=Cast<ATownWorldObject>(Target.Get()))
		Success=Success && FVector::Dist2D(Actor()->GetActorLocation(),Object->GetStandLocation(Actor()))<=190.;
	Advance(Success && Target.IsValid());
}

void UNPCAbility_Program::Arrived() { MoveCompleted(true); }

void UNPCAbility_Program::Release()
{
	auto* Object=Held.Get();
	Held.Reset();
	if (Object) Object->EndInteraction(Actor());
}

void UNPCAbility_Program::BindingChanged()
{
	if (!bRunning || !LogicalId.IsValid()) return;
	if (BoundObject.IsValid() && Target.Get()!=BoundObject.Get() && Held.Get()!=BoundObject.Get()) return;
	auto* Town=Actor()->GetWorld()->GetSubsystem<UTownWorldSubsystem>();
	FTownObjectQuery Query;
	FString Problem;
	if (BoundObject.IsValid() && Town->FindInstance(LogicalId)==BoundObject.Get() &&
		(BoundRole.IsNone() || (Query.Bind(*Actor(),BoundRole,Problem) && (!Query.Exact.IsValid() || Query.Exact==LogicalId)))) return;
	Component()->LastActionResult=TEXT("等待目标重新加载 · ")+BoundRole.ToString();
	bDone=true;
	Finish(false);
}

void UNPCAbility_Program::Cleanup()
{
	if (auto* Town=Actor()->GetWorld()->GetSubsystem<UTownWorldSubsystem>()) Town->OnBindingChanged.RemoveAll(this);
	BoundRole=NAME_None;
	BoundObject.Reset();
	Actor()->GetWorldTimerManager().ClearTimer(Deadline);
	bMoving=bWaiting=bResumeStep=false;
	RestoreSpeed();
	PointGoal.Reset();
	SavedPosition.Reset();
	Memory.Reset();
	Until=-1;
	if (bAttacking) { bAttacking=false; Actor()->EndAttackOnce(); }
	LogicalId.Invalidate();
	// The scheduler throttles completed actions. A successful end must not look like a
	// failure and temporarily start a later time block.
	if (bFailed) RetryAfter=Actor()->GetWorld()->GetTimeSeconds()+.5;
	else if (!bDone) Component()->LastActionResult=TEXT("已打断并清理");
	Release();
	for (auto State : Added) Component()->RemoveStateTag(State);
	Added.Reset();
	Target.Reset();
}

bool UNPCAbility_Program::Visible(AActor* Other) const
{
	auto* NPC=Actor();
	return Other && AI() && NPC->GetSquaredDistanceTo(Other)<=FMath::Square(NPC->Identity.SenseRadius)
		&& FVector::DotProduct(NPC->GetActorForwardVector(),Other->GetActorLocation()-NPC->GetActorLocation())>=0.
		&& AI()->LineOfSightTo(Other);
}

void UNPCAbility_Program::FindPerson(const FTownAction& S)
{
	auto* NPC=Actor();
	const auto* Town=NPC->GetWorld()->GetSubsystem<UTownWorldSubsystem>();
	const bool Local=S.Op=="FindLocalNPC";
	auto* Box=Local ? Town->BoxFor(*NPC) : nullptr;
	auto* Root=Box ? Box->RootBox() : nullptr;
	if (Local && !Root && (!Town->PublicEventsFor(nullptr).bHasLocalEvents || NPC->EventBinding.Mode!=ETownEventMode::Automatic)) return;
	const FName Id(*S.Arg);
	double Best=TNumericLimits<double>::Max();
	for (auto Ref : Town->GetNPCs())
	{
		auto* Other=Ref.Get();
		if (!Other || Other==NPC || (!Id.IsNone() && Other->NPCId!=Id)) continue;
		const double Distance=NPC->GetSquaredDistanceTo(Other);
		if (Distance>=Best) continue;
		if (Local)
		{
			const auto* TheirBox=Town->BoxFor(*Other);
			if (Root ? (!TheirBox || TheirBox->RootBox()!=Root) : Other->EventBinding.Mode!=ETownEventMode::Automatic) continue;
		}
		else if (!Visible(Other)) continue;
		Target=Other;
		Best=Distance;
	}
}

bool UNPCAbility_Program::MatchesActivity(const FString& Activity) const
{
	const auto* Other=Cast<ATownNPCCharacter>(Target.Get());
	if (!Other) return false;
	const auto& D=Other->Scheduler->GetSnapshot().Current;
	return D.WinningSource!=ENPCSource::None && Other->Abilities->IsAbilityExecuting(D.AbilityTag) &&
		(D.ActivityLabel==Activity || D.WinningRowId.ToString()==Activity);
}

void UNPCAbility_Program::RestoreSpeed()
{
	if (SavedSpeed.IsSet()) Actor()->GetCharacterMovement()->MaxWalkSpeed=SavedSpeed.GetValue();
	SavedSpeed.Reset();
}

void UNPCAbility_Program::PointMove(const FTownAction& S)
{
	auto* NPC=Actor();
	FVector Goal=NPC->HomeOrigin;
	if (S.Op=="ReturnToPosition")
	{
		if (!SavedPosition.IsSet()) return Advance(false);
		Goal=SavedPosition.GetValue();
	}
	else if (S.Op=="Wander" || S.Op=="MoveAway")
	{
		auto* Nav=FNavigationSystem::GetCurrent<UNavigationSystemV1>(NPC->GetWorld());
		if (!Nav) return Advance(false);
		const float Distance=FCString::Atof(*S.Arg);
		const FVector Here=NPC->GetActorLocation();
		FNavLocation NavPoint;
		if (S.Op=="Wander")
		{
			if (!Nav->GetRandomReachablePointInRadius(Here,Distance,NavPoint)) return Advance(false);
		}
		else
		{
			if (!Target.IsValid()) return Advance(false);
			const FVector Away=(Here-Target->GetActorLocation()).GetSafeNormal2D();
			if (Away.IsNearlyZero() || !Nav->ProjectPointToNavigation(Here+Away*Distance,NavPoint,FVector(100,100,250)) ||
				FVector::DotProduct(NavPoint.Location-Here,Away)<Distance*.5) return Advance(false);
		}
		Goal=NavPoint.Location;
	}
	PointGoal=Goal;
	bMoving=true;
	NPC->GetWorldTimerManager().SetTimer(Deadline,this,&ThisClass::Timeout,S.Seconds>0?S.Seconds:30.f);
	// Point goals have no object collision. The controller already adds the agent radius.
	Navigate(Goal,10.f);
}

void UNPCAbility_Program::Follow(const FTownAction& S)
{
	auto* Controller=AI();
	auto* Other=Target.Get();
	if (!Controller || !Other)
	{
		if (Controller) Controller->CancelNavigation();
		return Advance(false);
	}
	const double Now=Actor()->GetWorld()->GetTimeSeconds();
	if (Until<0) Until=Now+S.Seconds;
	const float Radius=FCString::Atof(*S.Arg);
	const double Distance=Actor()->GetDistanceTo(Other);
	if (Now>=Until)
	{
		Controller->CancelNavigation();
		return Advance(Distance<=Radius+100.);
	}
	if (Distance>Radius && Controller->GetMoveStatus()==EPathFollowingStatus::Idle &&
		Controller->MoveToActor(Other,Radius,false,true,true,nullptr,false)==EPathFollowingRequestResult::Failed)
		return Advance(false);
	--Budget;
	Delay(FMath::Min(.2,Until-Now));
}

void UNPCAbility_Program::Run()
{
	if (!bRunning) return;
	if (++Budget>4096) { bDone=true; return Fail(TEXT("超过执行上限")); }
	const auto& S=Steps[PC];
	const FName Op=S.Op;
	auto* NPC=Actor();
	auto* Town=NPC->GetWorld()->GetSubsystem<UTownWorldSubsystem>();
	auto* Source=Context.TargetObject.Get();
	auto* Object=Cast<ATownWorldObject>(Target.Get());
	RunningFunction=FTownProgram::Actions().FindChecked(Op);
	bool OK=true;
	if (Component()->BlockedFunction(RunningFunction).IsValid())
	{
		if (Op=="FollowTarget" && AI()) AI()->CancelNavigation();
		return Advance(false);
	}
	if (Op=="PatrolPoint" || Op=="GetBinding" || Op=="FindObject" || Op=="FindNPC" || Op=="NextGuest" || Op=="UseTarget" || Op=="FindLocalNPC" || Op=="FindVisibleNPC" || Op=="FindPlayer" || Op=="FindEnemy" || Op=="RecallTarget")
	{
		Target.Reset();
		Town->OnBindingChanged.RemoveAll(this);
		BoundObject.Reset();
		BoundRole=NAME_None;
		LogicalId.Invalidate();
	}
	if (Op=="PatrolPoint")
	{
		const auto Points=Town->FindObjects(Context.TargetObjectTag,Context.OwnerFilter,NPC,Town->ResolveScope(Tag, Context.TargetObjectTag, Context.ScopeOverride));
		if (Points.IsEmpty()) OK=false;
		else Target=Points[Point++ % Points.Num()];
	}
	else if (Op=="UseTarget") { Target=Source; OK=Source!=nullptr; }
	else if (Op=="GetBinding" || Op=="FindObject")
	{
		Target.Reset();
		FTownObjectQuery Query;
		FString Problem;
		if (Op=="GetBinding")
		{
			BoundRole=FName(*S.Arg);
			if (Context.TargetId.IsValid() && ((PC==0 && !S.OnFailure && !S.Limit) ||
				FTownObjectQuery::RoleTag(BoundRole)==Context.TargetObjectTag))
				Query={Context.TargetObjectTag,Context.OwnerFilter,Context.TargetId};
			OK=Query.Bind(*NPC,BoundRole,Problem);
		}
		else
		{
			Query.Tag=ObjectType(S.Arg);
			const bool bSelf=S.Arg.EndsWith(TEXT(",SelfOwner"));
			Query.Owner=bSelf ? NPC->Identity.OwnerTag : Context.OwnerFilter;
			if (Context.TargetObjectTag==Query.Tag) Query.Exact=Context.TargetId;
			OK=!bSelf || Query.Owner.IsValid();
		}
		Query.Scope=Town->ResolveScope(Tag, Query.Tag, Context.ScopeOverride);
		FTownTarget Chosen;
		if (OK) OK=Town->SelectTarget(*NPC,Query,{},Chosen,Problem,[&](const FTownTarget& Choice){
			if (Op=="GetBinding") return true;
			if (auto* Live=Choice.Actor.Get()) return Live->CanInteract(NPC, Context.Duty);
			const auto* Record=Town->GetObjectIndex().Find(Choice.Id);
			return !Record->bDisabled && Record->OccupiedSlots<Record->Capacity;
		});
		if (OK)
		{
			LogicalId=Chosen.Id;
			LookupType=Query.Tag;
			LookupOwner=Query.Owner;
			BoundObject=Chosen.Actor;
			Target=Chosen.Actor.Get();
			if (Chosen.Actor.IsValid()) Town->OnBindingChanged.AddUObject(this,&ThisClass::BindingChanged);
		}
	}
	else if (Op=="FindNPC")
	{
		double Best=TNumericLimits<double>::Max();
		Target.Reset();
		for (auto Ref : Town->GetNPCs())
			if (Ref.IsValid() && Ref.Get()!=NPC && (S.Arg.IsEmpty() || Ref->NPCId==FName(*S.Arg)))
			{
				const double D=NPC->GetSquaredDistanceTo(Ref.Get());
				if (D<Best) { Target=Ref.Get(); Best=D; }
			}
		OK=Target.IsValid();
	}
	else if (Op=="FindLocalNPC" || Op=="FindVisibleNPC") { FindPerson(S); OK=Target.IsValid(); }
	else if (Op=="FindEnemy") { Target=NPC->NearestEnemy(true,&Context); OK=Target.IsValid(); }
	else if (Op=="FindPlayer")
	{
		if (auto* Player=NPC->GetWorld()->GetFirstPlayerController()) Target=Player->GetPawn();
		OK=Target.IsValid();
	}
	else if (Op=="RememberTarget")
	{
		OK=Target.IsValid();
		if (OK) Memory.Add(S.Arg,Target);
	}
	else if (Op=="RecallTarget") { Target=Memory.FindRef(S.Arg); OK=Target.IsValid(); }
	else if (Op=="SavePosition") SavedPosition=NPC->GetActorLocation();
	else if (Op=="MoveHome" || Op=="ReturnToPosition" || Op=="Wander" || Op=="MoveAway") return PointMove(S);
	else if (Op=="FollowTarget") return Follow(S);
	else if (Op=="SetSpeed")
	{
		auto& Speed=NPC->GetCharacterMovement()->MaxWalkSpeed;
		if (!SavedSpeed.IsSet()) SavedSpeed=Speed;
		Speed=FCString::Atof(*S.Arg);
	}
	else if (Op=="ResetSpeed") RestoreSpeed();
	else if (Op=="NextGuest") { Target=Source?Source->NextGuest():nullptr; OK=Target.IsValid(); }
	else if (Op=="MoveTo")
	{
		if (!Target.IsValid() && LogicalId.IsValid())
		{
			bResumeStep=true;
			ApproachRemote(LogicalId);
			return;
		}
		if (!Target.IsValid()) { Advance(false); return; }
		bMoving=true;
		NPC->GetWorldTimerManager().SetTimer(Deadline,this,&ThisClass::Timeout,S.Seconds>0?S.Seconds:30.f);
		const FVector Goal=Object ? Object->GetStandLocation(NPC) : Target->GetActorLocation();
		Navigate(Goal,Object?55.f:135.f);
		return;
	}
	else if (Op=="StopMove") { if (AI()) AI()->CancelNavigation(); }
	else if (Op=="FaceTarget") { OK=Target.IsValid(); if (OK) Focus(Target.Get()); }
	else if (Op=="AttackOnce")
	{
		auto* Other=Cast<ATownNPCCharacter>(Target.Get());
		OK=Other && Other!=NPC && NPC->GetSquaredDistanceTo(Other)<=FMath::Square(210.f);
		if (OK)
		{
			Focus(Other);
			bAttacking=true;
			Delay(NPC->BeginAttackOnce());
			return;
		}
	}
	else if (Op=="ClearFocus") Focus(nullptr);
	else if (Op=="Gesture")
	{
		NPC->Gesture(S.Arg=="Bow"?32.f:S.Arg=="Nod"?12.f:0.f,S.Arg=="LookAround"?55.f:S.Arg=="Shake"?22.f:0.f,S.Seconds);
		bWaiting=true;
		Delay(S.Seconds);
		return;
	}
	else if (Op=="PlayEmote")
	{
		const float Duration=NPC->BeginEmote(S.Arg);
		OK=Duration>0.f;
		if (OK) { bAttacking=true; Delay(Duration); return; }
	}
	else if (Op=="SayRandom")
	{
		TArray<FString> Lines;
		S.Arg.ParseIntoArray(Lines,TEXT("|"),true);
		OK=!Lines.IsEmpty();
		if (OK) NPC->Say(Lines[FMath::RandHelper(Lines.Num())].TrimStartAndEnd());
	}
	else if (Op=="IsVacant") OK=Object && Object->IsVacant();
	else if (Op=="CanInteract") OK=Object && Object->CanInteract(NPC,Context.Duty);
	else if (Op=="OwnsSlot") OK=Object && Object->IsOccupiedBy(NPC);
	else if (Op=="SetDoor") OK=Object && Object->TryOperateDoor(NPC,S.Arg=="Open");
	else if (Op=="HasTarget") OK=Target.IsValid();
	else if (Op=="WithinDistance") OK=Target.IsValid() && NPC->GetDistanceTo(Target.Get())<=FCString::Atof(*S.Arg);
	else if (Op=="CanSeeTarget") OK=Visible(Target.Get());
	else if (Op=="IsHostile")
	{
		auto* Other=Cast<ATownNPCCharacter>(Target.Get());
		OK=Other && NPC->IsHostileTo(*Other);
	}
	else if (Op=="TargetHasState" || Op=="TargetAbility")
	{
		auto* Other=Cast<ATownNPCCharacter>(Target.Get());
		OK=Other && (Op=="TargetHasState" ? Other->Abilities->HasStateTag(LookupTag(S.Arg)) :
			Other->Abilities->IsAbilityExecuting(LookupTag(S.Arg)));
	}
	else if (Op=="TargetActivity") OK=MatchesActivity(S.Arg);
	else if (Op=="InArea" || Op=="TargetInArea")
	{
		AActor* Subject=Op=="InArea" ? NPC : Target.Get();
		OK=Subject && Town->IsInsideArea(Subject->GetActorLocation(),LookupTag(S.Arg)).Get(false);
	}
	else if (Op=="CheckWeather" || Op=="CheckRaid")
	{
		const auto Events=NPC->Scheduler->LocalEvents();
		using W=ETownWeatherType;
		OK=Events.bHasLocalEvents && (Op=="CheckRaid" ? Events.bBanditRaidActive==(S.Arg=="UnderAttack") :
			S.Arg=="Sunny" ? Events.Weather==W::Sunny : S.Arg=="Rainy" ? Events.Weather!=W::Sunny : Events.Weather==W::Stormy);
	}
	else if (Op=="TimeWindow")
	{
		int32 Start,End;
		OK=ParseWindow(S.Arg,Start,End) && TownTime::Contains(FMath::FloorToInt(Town->GetEnvironment().MinuteOfDay),Start,End);
	}
	else if (Op=="WaitRandom") { bWaiting=true; Delay(FMath::FRandRange(FCString::Atof(*S.Arg),S.Seconds)); return; }
	else if (Op=="WaitForVacancy" || Op=="WaitForTargetNear" || Op=="WaitForTargetArea" || Op=="WaitForTargetActivity")
	{
		if (!Target.IsValid() || (Op=="WaitForVacancy" && !Object) ||
			(Op=="WaitForTargetActivity" && !Target->IsA<ATownNPCCharacter>())) return Advance(false);
		const double Now=NPC->GetWorld()->GetTimeSeconds();
		if (Until<0) Until=Now+S.Seconds;
		if (Op=="WaitForVacancy") OK=Object->IsVacant();
		else if (Op=="WaitForTargetNear") OK=NPC->GetDistanceTo(Target.Get())<=FCString::Atof(*S.Arg);
		else if (Op=="WaitForTargetArea") OK=Town->IsInsideArea(Target->GetActorLocation(),LookupTag(S.Arg)).Get(false);
		else OK=MatchesActivity(S.Arg);
		if (!OK && Now<Until) { --Budget; Delay(FMath::Min(.2,Until-Now)); return; }
	}
	else if (Op=="StunTarget")
	{
		auto* Other=Cast<ATownNPCCharacter>(Target.Get());
		OK=Other && Other!=NPC && NPC->GetDistanceTo(Other)<=210.f && !Other->Abilities->HasStateTag(TownTags::State_Dead);
		if (OK) Other->Abilities->ApplyTimedStun(S.Seconds);
	}
	else if (Op=="Abort") { bDone=true; return Fail(S.Arg.IsEmpty()?TEXT("主动失败"):S.Arg); }
	else if (Op=="Say") NPC->Say(S.Arg.IsEmpty()?Context.DialogueText:S.Arg);
	else if (Op=="PlayAnimation")
	{
		using P=ETownInteractionPose;
		NPC->SetInteractionPose(S.Arg=="Work"?P::Work:S.Arg=="Sleep"?P::Sleep:S.Arg=="Sit"?P::Sit:S.Arg=="Idle"?P::Idle:P::Interact);
	}
	else if (Op=="ReserveObject")
	{
		OK=Object && (!Held.IsValid() || Held.Get()==Object) && Object->CanInteract(NPC, Context.Duty) && Object->TryClaimSlotWithPriority(NPC, Context.Duty);
		if (OK) Held=Object;
	}
	else if (Op=="Interact")
	{
		OK=Object && (!Held.IsValid() || Held.Get()==Object);
		if (OK) { Held=Object; OK=Object->BeginInteraction(NPC, Context.Duty); if (!OK) Release(); }
	}
	else if (Op=="ReleaseObject") { Release(); NPC->SetInteractionPose(ETownInteractionPose::Idle); }
	else if (Op=="Serve") OK=Source && Source->TryServe(NPC,Target.Get());
	else if (Op=="Wait") { bWaiting=true; Delay(S.Seconds); return; }
	else if (Op=="WaitUntil")
	{
		OK=Component()->HasStateTag(LookupTag(S.Arg));
		if (!OK && ++Counts.FindOrAdd(-PC-1)*.1f<S.Seconds) { --Budget; Delay(.1f); return; }
		Counts.Remove(-PC-1);
	}
	else if (Op=="HasState") OK=Component()->HasStateTag(LookupTag(S.Arg));
	else if (Op=="AddState")
	{
		auto State=LookupTag(S.Arg);
		if (!Component()->HasStateTag(State)) { Added.Add(State); Component()->AddStateTag(State); }
	}
	else if (Op=="RemoveState")
	{
		auto State=LookupTag(S.Arg);
		OK=Added.Remove(State)>0;
		if (OK) Component()->RemoveStateTag(State);
	}
	else if (Op=="SendEvent") Town->SendLocalEvent(*NPC,S.Arg);
	else if (Op=="Chance") OK=FMath::FRand()<S.Seconds;
	else if (Op=="End") { bDone=true; Component()->LastActionResult=TEXT("完成"); Finish(); return; }
	else if (Op!="Jump" && Op!="Loop") OK=false;
	Advance(OK);
}
