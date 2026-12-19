#include "NPCAbility.h"
#include "NPCAbilityComponent.h"
#include "NPCBehaviorScheduler.h"
#include "TownEventBox.h"
#include "TownAIController.h"
#include "TownNPCCharacter.h"
#include "TownTags.h"
#include "TownWorldObject.h"
#include "TownWorldSubsystem.h"
#include "Engine/World.h"
#include "TimerManager.h"

void UNPCAbility::Initialize(UNPCAbilityComponent* InComponent, const FNPCAbilityDefinitionRow& Definition)
{
	check(InComponent == GetOuter());
	Tag = Definition.AbilityTag;
	bPassive = Definition.bPassive;
	RequiredFunctions = Definition.RequiredFunctions;
}

bool UNPCAbility_Disguise::Covers(ENPCFaction Observer) const
{
	const auto* Side = Parameters.Find<FString>(TEXT("TargetFaction"));
	return Side && *Side == StaticEnum<ENPCFaction>()->GetNameStringByValue(static_cast<int64>(Observer));
}

UNPCAbilityComponent* UNPCAbility::Component() const { return CastChecked<UNPCAbilityComponent>(GetOuter()); }
ATownNPCCharacter* UNPCAbility::Actor() const { return CastChecked<ATownNPCCharacter>(Component()->GetOwner()); }
ATownAIController* UNPCAbility::AI() const { return Cast<ATownAIController>(Actor()->GetController()); }

bool UNPCAbility::CanStart(const FNPCAbilityContext& In) const
{
	if (In.IsRemote())
	{
		const auto* Town=Actor()->GetWorld()->GetSubsystem<UTownWorldSubsystem>();
		const auto* Record=Town->GetObjectIndex().Find(In.TargetId);
		if (!Record || Record->Tag!=In.TargetObjectTag || (In.OwnerFilter.IsValid() && Record->Owner!=In.OwnerFilter) ||
			Component()->BlockedFunction(TEXT("Move")).IsValid()) return false;
		return CanTravelBeforeStart(*Record);
	}
	const auto* Object = In.TargetObject.Get();
	if (In.OwnerFilter.IsValid() && (!Object || Object->OwnerTag != In.OwnerFilter)) return false;
	return !In.TargetObjectTag.IsValid() || (Object && Object->ObjectTag == In.TargetObjectTag);
}

void UNPCAbility::Start(const FNPCAbilityContext& In)
{
	Context = In;
	bRunning = true;
	bFailed = false;
	if (In.IsRemote()) ApproachRemote(In.TargetId);
	else Begin();
}

void UNPCAbility::Begin()
{
	if (Context.TargetLocation.IsSet()) Navigate(Context.TargetLocation.GetValue(), 45.f);
	else if (Context.TargetObject.IsValid()) Navigate(Context.TargetObject->GetStandLocation(Actor()), 50.f);
	else Arrived();
}

void UNPCAbility::Delay(float Seconds, bool bLoop)
{
	Actor()->GetWorldTimerManager().SetTimer(Timer, this, &UNPCAbility::Step, Seconds, bLoop);
}

namespace
{
	constexpr float StandAcceptance = 35.f;
	constexpr float StandTolerance = 60.f;

	bool AtTownPoint(const FVector& Here, const FVector& Goal, float Radius)
	{
		return FVector::Dist2D(Here, Goal) <= Radius && FMath::Abs(Here.Z - Goal.Z) <= 150.;
	}
}

// Approach a known stand without claiming the object or loading its level. A partial
// path ending at the edge of navigation is not arrival and must not advance a program.
void UNPCAbility::ApproachRemote(FGuid Id)
{
	RemoteId=Id;
	bRemoteApproach=true;
	bRouting=false;
	RetryRouteAt=0.;
	WaitingSince = -1.;
	RouteFailures = 0;
	RunningFunction=TEXT("Move");
	Actor()->GetWorldTimerManager().SetTimer(RemoteTimer,this,&UNPCAbility::CheckRemote,.5f,true);
	CheckRemote();
}

void UNPCAbility::CheckRemote()
{
	if (!bRunning || !bRemoteApproach) return;
	auto* NPC=Actor();
	auto* Town=NPC->GetWorld()->GetSubsystem<UTownWorldSubsystem>();
	FTownTarget Target;
	FString Reason;
	const bool Found=Town->LookupTarget(RemoteId,Target,Reason);
	if (!Found || Target.Actor.IsValid())
	{
		NPC->GetWorldTimerManager().ClearTimer(RemoteTimer);
		if (AI()) AI()->CancelNavigation();
		bRemoteApproach=bRouting=false;
		RunningFunction=NAME_None;
		RemoteReady(Target.Actor.Get());
		return;
	}
	if (AtTownPoint(NPC->GetActorLocation(),Target.Stand,150.f))
	{
		if (bRouting && AI()) AI()->CancelNavigation();
		bRouting=false;
		const double Now = NPC->GetWorld()->GetTimeSeconds();
		if (WaitingSince < 0.) WaitingSince = Now;
		if (Now - WaitingSince >= 5.) return Fail(TEXT("到达站位后等待交互物加载超时"));
		Component()->LastActionResult=TEXT("已到附近 · 等待交互物加载");
		return;
	}
	WaitingSince = -1.;
	if (bRouting || NPC->GetWorld()->GetTimeSeconds()<RetryRouteAt) return;
	Component()->LastActionResult=TEXT("按索引站位移动 · 目标未加载");
	bRouting=true;
	RouteGoal=Target.Stand;
	if (AI()) AI()->Navigate(this,Target.Stand,90.f,false);
	else NavigationResult(false);
}

void UNPCAbility::NavigationResult(bool bSuccess)
{
	if (!bRemoteApproach) return MoveCompleted(bSuccess);
	bRouting=false;
	RetryRouteAt=Actor()->GetWorld()->GetTimeSeconds()+2.;
	if (!bSuccess || !AtTownPoint(Actor()->GetActorLocation(),RouteGoal,150.f))
	{
		if (++RouteFailures >= 2) return Fail(TEXT("远端路径连续失败"));
		Component()->LastActionResult=TEXT("远端路径未通 · 等待导航后重试");
	}
}

void UNPCAbility::RemoteReady(ATownWorldObject* Object)
{
	if (!Object) return Fail(TEXT("远端目标已失效"));
	// Re-arbitrate against live slot, ownership and interaction rules.
	Finish(false);
}

void UNPCAbility::Navigate(FVector Goal, float Radius, bool bPrecise)
{
	const FVector Here = Actor()->GetActorLocation();
	if (AtTownPoint(Here, Goal, Radius))
	{
		if (AI()) AI()->CancelNavigation();
		return Arrived();
	}
	if (Component()->BlockedFunction(TEXT("Move")).IsValid()) return MoveCompleted(false);
	RunningFunction=TEXT("Move");
	if (bPrecise)
	{
		// Arm before MoveTo: projection failure and AlreadyAtGoal can complete synchronously.
		ApproachGoal = Goal;
		LastProgressLocation = Here;
		LastProgressTime = Actor()->GetWorld()->GetTimeSeconds();
		Actor()->GetWorldTimerManager().SetTimer(Timer, this, &UNPCAbility::CheckApproach, .2f, true);
	}
	if (AI()) AI()->Navigate(this, Goal, Radius, bPrecise);
	else MoveCompleted(false);
}

void UNPCAbility::CheckApproach()
{
	if (!bRunning || !ApproachGoal.IsSet()) return;
	const FVector Here = Actor()->GetActorLocation();
	if (AtTownPoint(Here, ApproachGoal.GetValue(), StandAcceptance)) return MoveCompleted(true);
	const double Now = Actor()->GetWorld()->GetTimeSeconds();
	if (FVector::Dist2D(Here, LastProgressLocation) >= 20.)
	{
		LastProgressLocation = Here;
		LastProgressTime = Now;
	}
	else if (Now - LastProgressTime >= 3.) MoveCompleted(false);
}

void UNPCAbility::MoveCompleted(bool bSuccess)
{
	if (!bRunning) return;
	RunningFunction=NAME_None;
	if (ApproachGoal.IsSet())
	{
		const FVector Goal = ApproachGoal.GetValue();
		ApproachGoal.Reset();
		Actor()->GetWorldTimerManager().ClearTimer(Timer);
		if (AI()) AI()->CancelNavigation();
		// Check the authored stand, even for projected goals, late aborts or a blocked last step.
		const FVector Here = Actor()->GetActorLocation();
		if (AtTownPoint(Here, Goal, StandTolerance)) return Arrived();
		UE_LOG(LogTemp, Warning, TEXT("Town approach failed: %s (%s) %s at=%s stand=%s distance=%.1f success=%d"),
			*Actor()->NPCId.ToString(), *Actor()->GetName(), *Tag.ToString(), *Here.ToString(), *Goal.ToString(),
			FVector::Dist2D(Here, Goal), bSuccess);
		return ApproachFailed();
	}
	if (bSuccess) Arrived();
	else
	{
		// Defer a synchronous MoveTo rejection until the current arbitration has returned.
		Actor()->GetWorldTimerManager().SetTimer(Timer, FTimerDelegate::CreateWeakLambda(this, [this]
		{
			Fail(TEXT("导航未到达目标"));
		}), .5f, false);
	}
}

void UNPCAbility::Focus(AActor* Target)
{
	if (auto* Controller = AI())
	{
		Actor()->SetFacingTarget(Target != nullptr);
		if (Target) Controller->SetFocus(Target);
		else Controller->ClearFocus(EAIFocusPriority::Gameplay);
	}
}

void UNPCAbility::Fail(const FString& Reason)
{
	if (!bRunning) return;
	bFailed = true;
	Component()->LastActionResult = Reason;
	if (Actor()->Scheduler->GetSnapshot().Current.AbilityTag == Tag)
		Actor()->Scheduler->ReportFailure(Reason);
	Finish(false);
}

void UNPCAbility::Finish(bool bSucceeded)
{
	if (!bRunning) return;
	if (bSucceeded && !Context.OnceSlot.IsNone()) Actor()->Scheduler->ReportCompletion(Context);
	Component()->Complete(this);
}

bool UNPCAbility_Interact::IsInteractingWith(const ATownWorldObject* Object) const
{
	return Context.TargetObject.Get() == Object;
}

void UNPCAbility::Cancel()
{
	bRunning = false;
	Actor()->GetWorldTimerManager().ClearTimer(RemoteTimer);
	bRemoteApproach=bRouting=false;
	RunningFunction = NAME_None;
	ApproachGoal.Reset();
	Actor()->GetWorldTimerManager().ClearTimer(Timer);
	if (AI()) AI()->CancelNavigation();
	Focus(nullptr);
	Actor()->ResetGesture();
	Cleanup();
	Actor()->SetInteractionPose(ETownInteractionPose::Idle);
	Context = FNPCAbilityContext();
}

bool UNPCAbility_Move::CanStart(const FNPCAbilityContext& In) const
{
	return Super::CanStart(In) && (In.TargetObject.IsValid() || In.TargetLocation.IsSet());
}

void UNPCAbility_Move::Arrived()
{
	// A persistent schedule keeps its settled destination until the arbitration key changes.
	if (!Context.bHoldAtDestination) Finish();
}

bool UNPCAbility_Interact::CanTravelBeforeStart(const FTownObjectRecord& Record) const
{
	return !Record.bDisabled && Record.OccupiedSlots<Record.Capacity;
}

bool UNPCAbility_Interact::CanStart(const FNPCAbilityContext& In) const
{
	if (In.IsRemote()) return Super::CanStart(In);
	return Super::CanStart(In) && In.TargetObject.IsValid() && In.TargetObject->CanInteract(Actor(), In.Duty) &&
		(!Component()->BlockedFunction(TEXT("Move")).IsValid() ||
		 AtTownPoint(Actor()->GetActorLocation(),In.TargetObject->GetStandLocation(Actor()),55.f));
}

void UNPCAbility_Interact::Begin()
{
	auto* Object = Context.TargetObject.Get();
	const auto Plan = Object->BeginApproach(Actor());
	// A temporary worker can reach a vacant station while its scheduled owner is en route.
	// Only watch this short window. Precise approaches (e.g. tavern seats) own their timer.
	if (!Plan.bPrecise && Object->MaxSlots == 1 && Object->bAllowPreemption &&
		!Context.Duty.Row.IsNone() && Object->IsVacant()) Delay(.25f);
	Navigate(Plan.Location, Plan.Radius, Plan.bPrecise);
}

void UNPCAbility_Interact::Step()
{
	auto* Object = Context.TargetObject.Get();
	if (!bRunning || RunningFunction != TEXT("Move") || !Object || Object->IsOccupiedBy(Actor())) return;
	if (Object->IsVacant()) return Delay(.25f);
	if (!Object->CanClaim(Actor(), Context.Duty)) return;
	// Repath once with the object's occupied approach radius. Arrived still verifies
	// actual range and priority before transferring the slot.
	const auto Plan = Object->BeginApproach(Actor());
	Navigate(Plan.Location, Plan.Radius, Plan.bPrecise);
}

void UNPCAbility_Interact::Arrived()
{
	auto* Object = Context.TargetObject.Get();
	if (!Object || !CanStart(Context)) return Fail(TEXT("抵达时目标已不可用"));
	if (!Object->BeginInteraction(Actor(), Context.Duty)) return Fail(TEXT("抵达后未能取得工位"));
}

void UNPCAbility_Interact::ApproachFailed()
{
	if (auto* Object = Context.TargetObject.Get()) Object->ApproachFailed(Actor());
	Fail(TEXT("无法到达交互站位"));
}

void UNPCAbility_Interact::Cleanup()
{
	if (auto* Object = Context.TargetObject.Get()) Object->EndInteraction(Actor());
}

bool UNPCAbility_Patrol::CanStart(const FNPCAbilityContext& In) const
{
	return Super::CanStart(In) && In.TargetObjectTag.IsValid() && In.TargetObject.IsValid();
}

void UNPCAbility_Patrol::Begin()
{
	Index = 0;
	Step();
}

void UNPCAbility_Patrol::Step()
{
	const auto* Town = Actor()->GetWorld()->GetSubsystem<UTownWorldSubsystem>();
	if (!Town) return Finish(false);
	const auto Points = Town->FindObjects(Context.TargetObjectTag, Context.OwnerFilter, Actor(), Town->ResolveScope(Tag, Context.TargetObjectTag, Context.ScopeOverride));
	if (Points.IsEmpty()) return Fail(TEXT("巡逻点不可用"));
	Index %= Points.Num();
	Navigate(Points[Index]->GetActorLocation(), 65.f);
}

void UNPCAbility_Patrol::Arrived()
{
	++Index;
	Delay(.45f);
}

bool UNPCAbility_Combat::CanStart(const FNPCAbilityContext& In) const
{
	// Combat can engage without a rally anchor, but must still respect ownership filters.
	return (!In.TargetObject.IsValid() && !In.OwnerFilter.IsValid()) || Super::CanStart(In);
}

void UNPCAbility_Combat::Begin()
{
	if (Context.bRaider && Context.RaidBox.IsValid())
		Context.RaidBox->SetRaider(*Actor(), Context.RaidRound, true);
	Component()->AddStateTag(TownTags::State_InCombat);
	bChasing = false;
	NextSwing = NextShout = 0;
	Delay(.25f, true);
	Step();
}

void UNPCAbility_Combat::Step()
{
	ATownNPCCharacter* Enemy = Actor()->NearestEnemy(false, &Context);
	if (Enemy && Actor()->GetDistanceTo(Enemy) > 180.f)
		if (auto* Visible = Actor()->NearestEnemy(true, &Context)) Enemy = Visible;
	const auto* Anchor = Context.TargetObject.Get();
	const FVector Here = Actor()->GetActorLocation();
	const double Distance = Enemy ? FVector::Dist(Here, Enemy->GetActorLocation()) : TNumericLimits<double>::Max();
	if (Enemy && Distance <= 180.)
	{
		if (bChasing && AI()) AI()->CancelNavigation();
		bChasing = false;
		Focus(Enemy);
		const double Now = Actor()->GetWorld()->GetTimeSeconds();
		if (Now >= NextSwing)
		{
			Actor()->Gesture(9.f, 24.f);
			NextSwing = Now + .85;
		}
		if (Now >= NextShout)
		{
			Actor()->Say(Context.DialogueText);
			NextShout = Now + 4.;
		}
		return;
	}
	Focus(nullptr);
	// A disappearing participant invalidates its old path, even if no rally point is loaded.
	if (bChasing && !Enemy && bRallied)
	{
		if (AI()) AI()->CancelNavigation();
		bRallied = bChasing = false;
	}
	// Rally first, then pursue the nearest eligible opponent even beyond sight range.
	if (!bRallied && (!Anchor || FVector::Dist2D(Here, Anchor->GetActorLocation()) <= 210. || Distance <= Actor()->Identity.SenseRadius))
		bRallied = true;
	const AActor* Goal = bRallied && Enemy ? static_cast<AActor*>(Enemy) : Anchor;
	if (!Goal || FVector::Dist2D(Here, Goal->GetActorLocation()) <= 130.) return;
	if (bChasing && FVector::DistSquared2D(LastGoal, Goal->GetActorLocation()) < 6400.) return;
	LastGoal = Goal->GetActorLocation();
	bChasing = true;
	Navigate(LastGoal, 120.f);
}

void UNPCAbility_Combat::Cleanup()
{
	if (Context.bRaider && Context.RaidBox.IsValid())
		Context.RaidBox->SetRaider(*Actor(), Context.RaidRound, false);
	bRallied = false;
	Component()->RemoveStateTag(TownTags::State_InCombat);
}

bool UNPCAbility_ServeCustomer::CanStart(const FNPCAbilityContext& In) const
{
	return Super::CanStart(In) && In.TargetObject.IsValid() && In.TargetObject->NextGuest();
}

void UNPCAbility_ServeCustomer::Begin()
{
	Guest = Context.TargetObject->NextGuest();
	Navigate(Guest->GetActorLocation(), 135.f);
}

void UNPCAbility_ServeCustomer::Arrived()
{
	if (!Context.TargetObject.IsValid() || !Context.TargetObject->CanServe(Actor(), Guest.Get())) return MoveCompleted(false);
	Actor()->SetInteractionPose(ETownInteractionPose::Interact);
	Focus(Guest.Get());
	constexpr float ServiceDuration = 1.5f;
	Actor()->Gesture(12.f, 15.f, ServiceDuration);
	Delay(ServiceDuration);
}

void UNPCAbility_ServeCustomer::Step()
{
	auto* Seat = Context.TargetObject.Get();
	if (!Seat || !Seat->TryServe(Actor(), Guest.Get())) return Finish(false);
	Actor()->Say(Context.DialogueText);
	Finish();
}

bool UNPCAbility_DoorControl::CanStart(const FNPCAbilityContext& In) const
{
	return Super::CanStart(In) && In.TargetObject.IsValid() && In.TargetObject->CanOperateDoor(In.bOpenDoor);
}

void UNPCAbility_DoorControl::Begin()
{
	Failures = 0;
	Step();
}

void UNPCAbility_DoorControl::Step()
{
	auto* Door = Context.TargetObject.Get();
	if (!Door || !Door->CanOperateDoor(Context.bOpenDoor)) return Finish(false);
	Navigate(Door->DoorApproach(Actor(), Failures), StandAcceptance, true);
}

void UNPCAbility_DoorControl::ApproachFailed()
{
	if (Failures >= 3) return Fail(TEXT("无法接近门"));
	static constexpr float RetrySeconds[] = { 1.f, 2.f, 4.f, 8.f };
	Delay(RetrySeconds[FMath::Min(Failures, 3)]);
	++Failures;
}

void UNPCAbility_DoorControl::Arrived()
{
	auto* Door = Context.TargetObject.Get();
	if (!Door || !Door->CanOperateDoor(Context.bOpenDoor)) return Finish(false);
	if (!Door->TryOperateDoor(Actor(), Context.bOpenDoor)) return ApproachFailed();
	Actor()->Say(Context.DialogueText);
	Finish();
}
