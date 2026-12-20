#include "NPCBehaviorScheduler.h"
#include "NPCAbilityComponent.h"
#include "TownNPCCharacter.h"
#include "TownTags.h"
#include "TownWorldObject.h"
#include "TownWorldSubsystem.h"
#include "TownEventBox.h"
#include "Engine/World.h"
#include "TimerManager.h"
#include "Misc/Crc.h"

UNPCBehaviorSchedulerComponent::UNPCBehaviorSchedulerComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

void UNPCBehaviorSchedulerComponent::Start()
{
	if (NPC) return;
	NPC = Cast<ATownNPCCharacter>(GetOwner());
	Town = GetWorld()->GetSubsystem<UTownWorldSubsystem>();
	if (!NPC || !Town || !Town->GetDatabase().Masters.Contains(NPC->NPCId)) return Stop();
	RuntimeReactions = Town->GetDatabase().Masters[NPC->NPCId].Reactions;
	Town->OnWorldEvent.AddUObject(this, &ThisClass::RequestEvaluation);
	NPC->Abilities->OnChanged.AddUObject(this, &ThisClass::RequestEvaluation);
	Town->OnBoxesChanged.AddUObject(this, &ThisClass::ConnectEventBox);
	ConnectEventBox();
	GetWorld()->GetTimerManager().SetTimer(PulseTimer, this, &ThisClass::Pulse, .5f, true);
	EvaluateNow(TEXT("生成"));
}

UTownEventBoxComponent* UNPCBehaviorSchedulerComponent::GetEventBox() const { return BirthBox.Get(); }

FTownPublicEvents UNPCBehaviorSchedulerComponent::LocalEvents() const
{
	if (!Town || !NPC)
	{
		FTownPublicEvents Unavailable;
		Unavailable.bHasLocalEvents=false;
		return Unavailable;
	}
	auto State = Town->PublicEventsFor(BirthBox.Get());
	if (!BirthBox.IsValid() && NPC->EventBinding.Mode!=ETownEventMode::Automatic) State.bHasLocalEvents=false;
	return State;
}

void UNPCBehaviorSchedulerComponent::ConnectEventBox()
{
	if (BirthBox.IsValid()) BirthBox->OnChanged.RemoveAll(this);
	BirthBox = Town->BoxFor(*NPC);
	if (BirthBox.IsValid()) BirthBox->OnChanged.AddUObject(this, &ThisClass::RequestEvaluation);
	else if (NPC->EventBinding.Mode != ETownEventMode::None && !Town->PublicEventsFor(nullptr).bHasLocalEvents)
		UE_LOG(LogTemp, Display, TEXT("Town · %s 等待事件归属 · %s"), *NPC->GetName(),
			*Town->GetPlaces().Describe(NPC->HomeMembership(Town->GetPlaces())));
	if (PulseTimer.IsValid())
		RequestEvaluation(TEXT("同步出生事件箱"));
}

void UNPCBehaviorSchedulerComponent::Stop()
{
	if (BirthBox.IsValid()) BirthBox->OnChanged.RemoveAll(this);
	BirthBox.Reset();
	if (Town) { Town->OnBoxesChanged.RemoveAll(this); Town->OnWorldEvent.RemoveAll(this); }
	if (NPC)
	{
		NPC->Abilities->OnChanged.RemoveAll(this);
		NPC->Abilities->CancelCurrentAbility();
	}
	if (GetWorld())
	{
		GetWorld()->GetTimerManager().ClearTimer(PulseTimer);
		GetWorld()->GetTimerManager().ClearTimer(Deferred);
	}
	Picks.Reset();
	CompletedSlots.Reset();
	FailedAttempts.Reset();
	PendingFailure = {};
	LastWarning.Reset();
	LastStartTime = -1.;
	Town = nullptr;
	NPC = nullptr;
}

void UNPCBehaviorSchedulerComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	Stop();
	Super::EndPlay(Reason);
}

void UNPCBehaviorSchedulerComponent::RequestEvaluation(const FString& Cause)
{
	if (!NPC || !Town) return;
	// Coalesce nested slot/state events. Never arbitrate midway through another ability's cleanup.
	if (Deferred.IsValid())
	{
		if (PendingCause == TEXT("时钟") || Cause == TEXT("强盗袭击") || Cause == TEXT("袭击结束") ||
			Cause.StartsWith(TEXT("添加 "))) PendingCause = Cause;
		return;
	}
	PendingCause = Cause;
	Deferred = GetWorld()->GetTimerManager().SetTimerForNextTick(this, &ThisClass::Flush);
}

void UNPCBehaviorSchedulerComponent::Flush()
{
	Deferred.Invalidate();
	const FString Cause = MoveTemp(PendingCause);
	EvaluateNow(Cause);
}

void UNPCBehaviorSchedulerComponent::Pulse()
{
	if (!Deferred.IsValid()) EvaluateNow(TEXT("感知复查"));
}

bool UNPCBehaviorSchedulerComponent::Triggered(const FNPCReactionRow& Row, ATownWorldObject*& Match) const
{
	using E = ENPCReactionTrigger;
	const auto Env = LocalEvents();
	if (Row.ConditionObjectTag == TownTags::Interact_TavernDoor && Town->EnvironmentFor(BirthBox.Get()).bManualDoor &&
		(Row.TriggerType == E::DoorNeedsOpen || Row.TriggerType == E::DoorNeedsClose)) return false;
	switch (Row.TriggerType)
	{
	case E::TownUnderAttack:
	case E::BanditRaidActive: return Env.bHasLocalEvents && Env.bBanditRaidActive;
	case E::EnemyInSight: return NPC->NearestEnemy(true) != nullptr;
	case E::Raining: return Env.bHasLocalEvents && Env.Weather != ETownWeatherType::Sunny;
	case E::Storm: return Env.bHasLocalEvents && Env.Weather == ETownWeatherType::Stormy;
	case E::ClearWeather: return Env.bHasLocalEvents && Env.Weather == ETownWeatherType::Sunny;
	default: break;
	}
	const bool bExact = !Row.TargetBinding.IsNone() && Row.TargetObjectTag == Row.ConditionObjectTag;
	const auto Scope = bExact ? ETownTargetScope::Automatic :
		Town->ResolveScope(Row.RequiredAbilityTag, Row.TargetObjectTag.IsValid() ? Row.TargetObjectTag : Row.ConditionObjectTag, Row.TargetScope);
	for (auto* Object : Town->FindObjects(Row.ConditionObjectTag, {}, NPC, Scope))
	{
		if (bExact && NPC->BindingIds.FindRef(Row.TargetBinding) != Object->InstanceId) continue;
		if (Row.bUseOwnerFilter && Row.TargetObjectTag == Row.ConditionObjectTag &&
			Object->OwnerTag != NPC->Identity.OwnerTag) continue;
		bool bHit = false;
		switch (Row.TriggerType)
		{
		case E::ObjectVacant: bHit = Object->IsVacant() || Object->IsOccupiedBy(NPC); break;
		case E::GuestNeedsService: bHit = Object->bNeedsService && Object->NextGuest(); break;
		case E::DoorNeedsOpen: bHit = Object->CanOperateDoor(true); break;
		case E::DoorNeedsClose: bHit = Object->CanOperateDoor(false); break;
		default: break;
		}
		if (bHit)
		{
			Match = Object;
			if (Snapshot.Current.Context.TargetObject.Get() == Object) break;
		}
	}
	return Match != nullptr;
}

namespace
{
	const TCHAR* TriggerLabel(ENPCReactionTrigger Trigger)
	{
		using E = ENPCReactionTrigger;
		switch (Trigger)
		{
		case E::TownUnderAttack: return TEXT("小镇遭受袭击");
		case E::BanditRaidActive: return TEXT("强盗进攻");
		case E::ObjectVacant: return TEXT("工位可用");
		case E::GuestNeedsService: return TEXT("顾客等待服务");
		case E::DoorNeedsOpen: return TEXT("需要开门");
		case E::DoorNeedsClose: return TEXT("需要关门");
		case E::EnemyInSight: return TEXT("看见敌人");
		case E::Raining: return TEXT("下雨或暴雨");
		case E::Storm: return TEXT("暴雨");
		case E::ClearWeather: return TEXT("晴天");
		default: return TEXT("未知触发器");
		}
	}
}

bool UNPCBehaviorSchedulerComponent::MeetsCondition(const FNPCReactionRow& Row, FString& Reason) const
{
	using C = ENPCReactionCondition;
	const C Condition = Row.ExtraCondition;
	if (Condition == C::Always) return true;
	const auto Tag = FGameplayTag::RequestGameplayTag(Row.ExtraValue,false);
	const auto Env = LocalEvents();
	auto Check = [&](bool Result, const TCHAR* Text)
	{
		Reason = FString(Text) + (Row.ExtraValue.IsNone() ? FString() : TEXT(" ") + Row.ExtraValue.ToString()) +
			(Result ? TEXT(" ✓") : TEXT(" ×"));
		return Result;
	};
	if (!Env.bHasLocalEvents && (Condition==C::UnderAttack || Condition==C::Safe || Condition==C::Raining || Condition==C::Dry))
	{
		Reason = TEXT("出生关卡事件箱缺失或重复");
		return false;
	}
	switch (Condition)
	{
	case C::InArea:
	case C::OutsideArea:
	{
		const auto Inside = Town->IsInsideArea(NPC->GetActorLocation(), Tag);
		if (!Inside.IsSet())
		{
			Reason = TEXT("区域未配置或未加载 · ") + Row.ExtraValue.ToString();
			return false;
		}
		return Condition == C::InArea ? Check(Inside.GetValue(), TEXT("位于")) :
			Check(!Inside.GetValue(), TEXT("不在"));
	}
	case C::HasState: return Check(NPC->Abilities->HasStateTag(Tag), TEXT("有状态"));
	case C::NoState: return Check(!NPC->Abilities->HasStateTag(Tag), TEXT("没有状态"));
	case C::HasAbility: return Check(NPC->Abilities->HasAbility(Tag), TEXT("拥有"));
	case C::LacksAbility: return Check(!NPC->Abilities->HasAbility(Tag), TEXT("未拥有"));
	case C::CanUseAbility: return Check(NPC->Abilities->IsAbilityAvailable(Tag), TEXT("能力可用"));
	case C::CannotUseAbility: return Check(!NPC->Abilities->IsAbilityAvailable(Tag), TEXT("能力不可用"));
	case C::EnemyVisible: return Check(NPC->NearestEnemy(true) != nullptr, TEXT("看见敌人"));
	case C::NoEnemyVisible: return Check(NPC->NearestEnemy(true) == nullptr, TEXT("未见敌人"));
	case C::Raining: return Check(Env.Weather != ETownWeatherType::Sunny, TEXT("下雨或暴雨"));
	case C::Dry: return Check(Env.Weather == ETownWeatherType::Sunny, TEXT("晴天"));
	case C::UnderAttack: return Check(Env.bBanditRaidActive, TEXT("袭击中"));
	case C::Safe: return Check(!Env.bBanditRaidActive, TEXT("无袭击"));
	default: Reason = TEXT("未知附加条件"); return false;
	}
}

bool UNPCBehaviorSchedulerComponent::Resolve(FNPCBehaviorDecision& Decision, FGameplayTag TargetTag,
	bool bOwnerFilter, ATownWorldObject* Match, FString& Reason,FName Binding, ETownTargetScope Scope,
	FNPCDecisionCause* Obstacle) const
{
	auto* Abilities = NPC->Abilities.Get();
	Reason.Reset();
	const auto Tag = Decision.AbilityTag;
	if (!Abilities->HasAbility(Tag))
	{
		Reason = TEXT("缺失能力 ") + Tag.ToString();
		return false;
	}
	if (!Abilities->IsAbilityAvailable(Tag))
	{
		Reason = TEXT("状态阻塞 ") + Abilities->BlockingTag(Tag).ToString();
		if (Obstacle) *Obstacle = {TEXT("状态系统"), Reason + TEXT(" · ") + Tag.ToString()};
		return false;
	}
	auto& Context = Decision.Context;
	Context.TargetObjectTag = TargetTag;
	Context.TargetScope = Town->ResolveScope(Tag,TargetTag,Scope);
	Context.ScopeOverride = Scope;
	Context.bHoldAtDestination = Context.OnceSlot.IsNone();
	if (bOwnerFilter)
	{
		Context.OwnerFilter = NPC->Identity.OwnerTag;
		if (!Context.OwnerFilter.IsValid())
		{
			Reason = TEXT("缺少归属");
			return false;
		}
	}

	auto Suppressed = [&](FGuid TargetId, bool bLive)
	{
		for (const auto& Attempt : FailedAttempts)
		{
			if (Attempt.Row != Decision.WinningRowId || Attempt.Choice != Decision.ChoiceIndex ||
				Attempt.Target != TargetId || (Attempt.bRemote && bLive)) continue;
			Reason = TEXT("重试冷却 · ") + Attempt.Reason;
			Decision.bTemporaryBlock = true;
			return true;
		}
		return false;
	};
	if (TargetTag.IsValid())
	{
		FTownObjectQuery Query{TargetTag,Context.OwnerFilter,{},Context.TargetScope};
		if (Match && Match->ObjectTag==TargetTag) Query.Exact=Match->InstanceId;
		const auto* Def=Town->GetDatabase().Abilities.Find(Tag);
		if (!Binding.IsNone() && !Query.BindSlot(*NPC,Binding,Reason)) return false;
		if (Def && !Def->Steps.IsEmpty())
		{
			const auto& First=Def->Steps[0];
			if (!First.OnFailure && !First.Limit)
			{
				if (First.Op=="GetBinding" && !Query.Bind(*NPC,FName(*First.Arg),Reason)) return false;
				if (First.Op=="FindObject" && First.Arg==TargetTag.ToString()+TEXT(",SelfOwner"))
				{
					Query.Owner=NPC->Identity.OwnerTag;
					if (!Query.Owner.IsValid()) { Reason=TEXT("缺少自身归属"); return false; }
				}
			}
		}
		Context.OwnerFilter=Query.Owner;
		const auto& Current=Snapshot.Current;
		const FGuid Preferred=Current.WinningRowId==Decision.WinningRowId ? Current.Context.TargetId : FGuid();
		auto SetTarget=[](FNPCAbilityContext& C,const FTownTarget& Target){
			C.TargetId=Target.Id;
			C.TargetObject=Target.Actor;
			if (!Target.Actor.IsValid()) C.TargetLocation=Target.Stand;
		};
		FTownTarget Best;
		if (!Town->SelectTarget(*NPC,Query,Preferred,Best,Reason,[&](const FTownTarget& Choice){
			if (Suppressed(Choice.Id, Choice.Actor.IsValid())) return false;
			FNPCAbilityContext Candidate=Context;
			SetTarget(Candidate,Choice);
			if (Abilities->CanExecuteAbility(Tag,Candidate)) return true;
			if (auto* Object = Choice.Actor.Get(); Object && !Object->IsVacant() && !Object->IsOccupiedBy(NPC))
			{
				Decision.bTemporaryBlock = true;
				Reason = Object->OccupancyReason(Obstacle) + TEXT(" / ") + Choice.Id.ToString();
			}
			else if (Object && Object->InteractionKind() == ETownInteractionKind::TavernSeat && !Town->TavernOpen(*Object))
			{
				Reason = TEXT("酒馆尚未营业");
				if (Obstacle) *Obstacle = {TEXT("酒馆营业状态"), Reason};
			}
			return false;
		})) return false;
		SetTarget(Context,Best);
	}
	else if (Suppressed({}, false)) return false;
	else if (!Abilities->CanExecuteAbility(Tag,Context)) { Reason=TEXT("等待目标"); return false; }
	if (Context.IsRemote())
	{
		const double Distance=FVector::Dist2D(NPC->GetActorLocation(),Context.TargetLocation.GetValue());
		Reason=Distance>150. ? FString::Printf(TEXT("前往未加载目标 · %.0f 米"),Distance/100.) : TEXT("已到附近 · 等待目标加载");
	}
	else Reason=TEXT("命中");
	return true;
}

void UNPCBehaviorSchedulerComponent::ReportCompletion(const FNPCAbilityContext& Context)
{
	if (!Context.OnceSlot.IsNone()) CompletedSlots.Add(Context.OnceSlot, Context.OnceDay);
}

void UNPCBehaviorSchedulerComponent::ReportFailure(const FString& Reason, bool bCooldown, FNPCDecisionCause Detail)
{
	const auto& Current = Snapshot.Current;
	if (!NPC || !Town || Current.WinningSource == ENPCSource::None || GetWorld()->bIsTearingDown) return;
	if (Detail.Source.IsEmpty()) Detail = {TEXT("能力执行 · ") + Current.AbilityTag.ToString(), Reason};
	PendingFailure.Detail = MoveTemp(Detail);
	PendingFailure.Log = FString::Printf(TEXT("%s [%s] · %s · %s"), *Current.ActivityLabel,
		*Current.WinningRowId.ToString(), *Current.Context.TargetId.ToString(), *Reason);
	if (bCooldown)
	{
		// Only suppress this failed action/target pair. Another chair can still work.
		FailedAttempts.Add({Current.WinningRowId, Current.ChoiceIndex, Current.Context.TargetId,
			GetWorld()->GetTimeSeconds() + 10., Current.Context.IsRemote(), Reason});
	}
	RequestEvaluation(TEXT("执行失败 · ") + Reason);
}

void UNPCBehaviorSchedulerComponent::RecordDecision(int32 Minute, const FString& Cause,
	const FNPCBehaviorDecision& Winner, FName PreviousSchedule, const FDecisionExplanation& Explanation)
{
	const auto& Previous = Snapshot.Current;
	const auto& Rows = Town->GetDatabase().Schedules;
	const bool bSamePeriod = !PreviousSchedule.IsNone() && PreviousSchedule == Snapshot.ScheduleId;
	const bool bReaction = Winner.WinningSource == ENPCSource::Reaction;
	const bool bWasReaction = Previous.WinningSource == ENPCSource::Reaction;
	if (Snapshot.StateHistory.Num() >= 32) Snapshot.StateHistory.RemoveAt(0);
	auto& Entry = Snapshot.StateHistory.AddDefaulted_GetRef();
	Entry.Minute = Minute;
	Entry.Cause = Cause;
	Entry.Decision = Winner;
	Entry.PreviousActivity = Previous.ActivityLabel;
	if (Winner.bBorrowed || Winner.bEarlyStart) Entry.BorrowStartMinute = Rows.FindChecked(Winner.WinningRowId).StartMinute;

	// A concrete failure belongs to the action that just stopped. A failed preflight or
	// a notification about the same object is not evidence of who interrupted it.
	if (!PendingFailure.Log.IsEmpty())
	{
		Entry.Transition = ENPCTransition::Interrupted;
		Entry.Detail = PendingFailure.Detail;
	}
	else if (Explanation.BlockedChoice != INDEX_NONE)
	{
		Entry.Detail = Explanation.Detail;
		// After a reaction or a shift change the requested activity may never have started.
		if (bSamePeriod && Previous.WinningSource == ENPCSource::Schedule && !Previous.bBorrowed &&
			Previous.ChoiceIndex == Explanation.BlockedChoice)
			Entry.Transition = ENPCTransition::Interrupted;
		else
		{
			Entry.Transition = ENPCTransition::Blocked;
			Entry.PreviousActivity = Rows.FindChecked(Snapshot.ScheduleId).Activity(Explanation.BlockedChoice).ActivityLabel;
		}
	}
	else if (bReaction && !Explanation.Detail.Source.IsEmpty())
	{
		Entry.Detail = Explanation.Detail;
		if (bWasReaction || (bSamePeriod && Previous.WinningSource == ENPCSource::Schedule))
			Entry.Transition = ENPCTransition::Interrupted;
	}
	else if (Winner.bEarlyStart)
	{
		if (bWasReaction) Entry.Cause = TEXT("反应结束，继续接续活动");
		else if (!Previous.Context.OnceSlot.IsNone()) Entry.Cause = Previous.ActivityLabel + TEXT("完成");
		else if (Previous.WinningSource == ENPCSource::None) Entry.Cause = TEXT("上一项已完成");
	}
	else if (bSamePeriod && Winner.WinningSource == ENPCSource::Schedule && !Winner.bBorrowed &&
		(bWasReaction || Previous.bBorrowed || Previous.WinningSource == ENPCSource::None || Previous.ChoiceIndex != Winner.ChoiceIndex))
	{
		Entry.Transition = ENPCTransition::Resumed;
		if (bWasReaction) Entry.Detail = {TEXT("进阶反应 ") + Previous.WinningRowId.ToString(), TEXT("反应结束")};
		else
		{
			const auto* Target = Winner.Context.TargetObject.Get();
			Entry.Detail = {TEXT("日程复查"), Target && !Target->DisplayName.IsEmpty() ?
				TEXT("「") + Target->DisplayName + TEXT("」已可使用") : FString(TEXT("原活动已可执行"))};
		}
	}
	else if (!bSamePeriod && !PreviousSchedule.IsNone() && Winner.WinningSource == ENPCSource::Schedule)
		Entry.Cause = TEXT("时段切换");
}

void UNPCBehaviorSchedulerComponent::LogFallback(const FNPCBehaviorDecision& Winner, const FString& BlockedActivity)
{
	const bool bFailure = !PendingFailure.Log.IsEmpty();
	if (!bFailure && BlockedActivity.IsEmpty())
	{
		if (!LastWarning.IsEmpty() && Winner.WinningSource == ENPCSource::Schedule)
			UE_LOG(LogTemp, Log, TEXT("Town 恢复日程 · %s %s · %s"), *NPC->NPCId.ToString(), *NPC->InstanceId.ToString(), *Winner.ActivityLabel);
		LastWarning.Reset();
		return;
	}
	const FString Destination = Winner.WinningSource == ENPCSource::None ? TEXT("等待重试") :
		FString(Winner.bEarlyStart ? TEXT("接续 ") : Winner.bBorrowed ? TEXT("借用 ") : TEXT("改选 ")) + Winner.ActivityLabel + TEXT(" [") + Winner.WinningRowId.ToString() + TEXT("]");
	const FString& Detail = bFailure ? PendingFailure.Log : BlockedActivity;
	// Fold the initial takeover and later "occupied" polls into the same incident.
	const FString Key = Snapshot.ScheduleId.ToString() + TEXT("/") + BlockedActivity + TEXT("/") + Destination;
	if (bFailure || LastWarning != Key)
	{
		LastWarning = Key;
		UE_LOG(LogTemp, Warning, TEXT("Town 日程兜底 · %s · %s %s / %s · %s → %s"),
			*TownTime::Format(FMath::FloorToInt(Town->GetEnvironment().MinuteOfDay)), *NPC->Identity.DisplayName,
			*NPC->NPCId.ToString(), *NPC->InstanceId.ToString(), *Detail, *Destination);
	}
}

void UNPCBehaviorSchedulerComponent::BorrowLater(const TArray<FName>& Ids, const FNPCScheduleRow& Block,
	FName LogicalId, FNPCBehaviorDecision& Winner)
{
	// Preserve the real time block, choices and failure in the debugger. Walk the remaining day once.
	const int32 Initial = Snapshot.InitialChoice;
	const int32 Current = Snapshot.ScheduleChoice;
	const FString Cause = Snapshot.ScheduleStatus;
	const auto& DB = Town->GetDatabase();
	for (const auto Id : Ids)
	{
		const auto& Later = DB.Schedules[Id];
		// A timed one-shot must not fire early as someone else's fallback.
		if (Later.bOncePerSlot || Later.StartMinute < Block.EndMinute || Later.bContinuesPreviousDay || Id == LogicalId) continue;
		SelectSchedule(Later, Id, Town->GetEnvironment().DayIndex, Winner, EScheduleUse::Borrowed);
		if (Winner.WinningSource != ENPCSource::None)
		{
			Snapshot.ScheduleStatus = TEXT("借用 ") + TownTime::Format(Later.StartMinute) + TEXT(" ") + Winner.ActivityLabel;
			break;
		}
	}
	if (Winner.WinningSource == ENPCSource::None) Snapshot.ScheduleStatus = TEXT("等待重试");
	Snapshot.ScheduleStatus += TEXT(" · ") + Cause;
	Snapshot.FallbackReason = Cause;
	Snapshot.InitialChoice = Initial;
	Snapshot.ScheduleChoice = Current;
}

void UNPCBehaviorSchedulerComponent::StartNextSlot(const TArray<FName>& Ids, int32 Index, FNPCBehaviorDecision& Winner)
{
	if (Winner.WinningSource != ENPCSource::None) return; // A reaction keeps priority.
	const auto& DB = Town->GetDatabase();
	const FName Next = DB.NextContinuousSlot(Ids, Index);
	if (Next.IsNone()) return;
	const auto& Following = DB.Schedules.FindChecked(Next);
	// Roll once for the day on which the next activity actually starts, even before midnight.
	const int32 NextDay = Town->GetEnvironment().DayIndex + (DB.Schedules[Ids[Index]].EndMinute == 1440 ? 1 : 0);
	SelectSchedule(Following, Next, NextDay, Winner, EScheduleUse::AfterSuccess);
	const FString At = TownTime::Format(Following.StartMinute);
	if (Winner.bEarlyStart)
		Snapshot.ScheduleStatus = TEXT("已完成 · 提前执行 ") + At + TEXT(" ") + Winner.ActivityLabel;
	else
		Snapshot.ScheduleStatus = TEXT("已完成 · 等待接续 ") + At + TEXT(" · ") + Snapshot.ScheduleStatus;
}

void UNPCBehaviorSchedulerComponent::SelectSchedule(const FNPCScheduleRow& Block, FName LogicalId,
	int32 Day, FNPCBehaviorDecision& Winner, EScheduleUse Use, FDecisionExplanation* Explanation)
{
	const bool bBorrowed = Use == EScheduleUse::Borrowed;
	const bool bReacting = Winner.WinningSource != ENPCSource::None;
	auto Try = [&](int32 Index, FNPCBehaviorDecision& Candidate, FString& Reason, FDecisionExplanation* Failure = nullptr)
	{
		const auto& Activity = Block.Activity(Index);
		Candidate.WinningSource = ENPCSource::Schedule;
		Candidate.WinningRowId = LogicalId;
		Candidate.ChoiceIndex = Index;
		Candidate.bBorrowed = bBorrowed;
		Candidate.bEarlyStart = Use == EScheduleUse::AfterSuccess;
		if (Block.bOncePerSlot)
		{
			Candidate.Context.OnceSlot = LogicalId;
			Candidate.Context.OnceDay = Day;
		}
		if (Use == EScheduleUse::Normal && !Activity.TargetBinding.IsNone())
			Candidate.Context.Duty = {Snapshot.ScheduleId, Index};
		Candidate.AbilityTag = Activity.RequiredAbilityTag;
		Candidate.ActivityLabel = Activity.ActivityLabel;
		const bool bReady = Resolve(Candidate, Activity.TargetObjectTag, Activity.bUseOwnerFilter,
			nullptr, Reason, Activity.TargetBinding, Activity.TargetScope, Failure ? &Failure->Detail : nullptr);
		if (!bReady && Failure)
		{
			Failure->BlockedChoice = Index;
			if (Failure->Detail.Source.IsEmpty()) Failure->Detail = {TEXT("日程检查"), Reason};
		}
		return bReady;
	};

	if (Block.Alternatives.IsEmpty())
	{
		if (bReacting) Snapshot.ScheduleStatus = TEXT("反应抢占");
		else
		{
			FNPCBehaviorDecision Candidate;
			if (Try(0, Candidate, Snapshot.ScheduleStatus, Explanation)) Winner = MoveTemp(Candidate);
		}
		return;
	}

	for (auto It = Picks.CreateIterator(); It; ++It)
		if (It.Key() < Town->GetEnvironment().DayIndex - 1) It.RemoveCurrent();
	FSchedulePick Temporary;
	// If a new chair becomes free, do not abandon a walk already borrowed from that block.
	const auto& Running = Snapshot.Current;
	if (bBorrowed && Running.bBorrowed && Running.WinningRowId == LogicalId &&
		Running.ChoiceIndex >= 0 && Running.ChoiceIndex < Block.NumActivities())
		Temporary.Initial = Temporary.Current = Running.ChoiceIndex;
	auto& Pick = bBorrowed ? Temporary : Picks.FindOrAdd(Day).FindOrAdd(LogicalId);
	auto Ticket = [&](int64 Total, int32 Salt) -> int64
	{
		// Never depend on object addresses, process-local FName indices or global RNG state.
		FString Key = FString::Printf(TEXT("%s/%s/%d/%d"), *NPC->InstanceId.ToString(),
			*LogicalId.ToString(), Day, Salt);
		if (bBorrowed) Key += TEXT("/borrow/") + Snapshot.ScheduleId.ToString();
		const FRandomStream Random(static_cast<int32>(FCrc::StrCrc32(*Key)));
		return static_cast<int64>((Random.GetUnsignedInt() / 4294967296.0) * Total);
	};
	if (Pick.Initial == INDEX_NONE)
	{
		int64 Total = 0;
		for (int32 I = 0; I < Block.NumActivities(); ++I) Total += Block.Activity(I).Weight;
		int64 Roll = Ticket(Total, INDEX_NONE);
		for (int32 I = 0; I < Block.NumActivities(); ++I)
		{
			Roll -= Block.Activity(I).Weight;
			if (Roll < 0) { Pick.Initial = Pick.Current = I; break; }
		}
	}
	Snapshot.InitialChoice = Pick.Initial;
	Snapshot.ScheduleChoice = Pick.Current;
	Snapshot.FallbackReason = Pick.FallbackReason;
	if (bReacting) { Snapshot.ScheduleStatus = TEXT("反应抢占"); return; }

	FNPCBehaviorDecision Preferred;
	if (Try(Pick.Current, Preferred, Snapshot.ScheduleStatus, Explanation))
	{
		Winner = MoveTemp(Preferred);
		return;
	}

	// Preflight only. Never reserve a slot or start an ability on a losing candidate.
	TArray<FNPCBehaviorDecision, TInlineAllocator<4>> Eligible;
	int64 Total = 0;
	for (int32 I = 0; I < Block.NumActivities(); ++I)
	{
		if (I == Pick.Current) continue;
		FNPCBehaviorDecision Candidate;
		FString Reason;
		if (!Try(I, Candidate, Reason)) continue;
		Total += Block.Activity(I).Weight;
		Eligible.Add(MoveTemp(Candidate));
	}
	if (Eligible.IsEmpty())
	{
		Snapshot.ScheduleStatus = TEXT("候选均不可用 · ") + Snapshot.ScheduleStatus;
		return;
	}
	int64 Roll = Ticket(Total, Pick.Current);
	for (auto& Candidate : Eligible)
	{
		Roll -= Block.Activity(Candidate.ChoiceIndex).Weight;
		if (Roll >= 0) continue;
		Snapshot.FallbackReason = Block.Activity(Pick.Current).ActivityLabel + TEXT(" · ") + Snapshot.ScheduleStatus;
		Snapshot.ScheduleChoice = Candidate.ChoiceIndex;
		// A transient loss of a real slot must not replace today's original selection.
		if (!Preferred.bTemporaryBlock)
		{
			Pick.Current = Candidate.ChoiceIndex;
			Pick.FallbackReason = Snapshot.FallbackReason;
		}
		Snapshot.ScheduleStatus = TEXT("改选");
		Winner = MoveTemp(Candidate);
		break;
	}
}

void UNPCBehaviorSchedulerComponent::EvaluateNow(const FString& Cause)
{
	if (!NPC || !Town || bEvaluating) return;
	TGuardValue<bool> Guard(bEvaluating, true);
	const auto& DB = Town->GetDatabase();
	const int32 Minute = FMath::FloorToInt(Town->GetEnvironment().MinuteOfDay);
	const double Now = GetWorld()->GetTimeSeconds();
	FailedAttempts.RemoveAll([Now](const FFailedAttempt& Failure){ return Failure.RetryAt <= Now; });
	const FName PreviousSchedule = Snapshot.ScheduleId;
	bool bSlotCompleted = false;
	FString BlockedActivity;
	FDecisionExplanation Explanation;
	FNPCBehaviorDecision Winner;
	Snapshot.Trace.Reset();
	for (const auto& Slot : RuntimeReactions)
	{
		auto& Trace = Snapshot.Trace.AddDefaulted_GetRef();
		Trace.ReactionId = Slot.ReactionId;
		const auto* Row = DB.Reactions.Find(Slot.ReactionId);
		ATownWorldObject* Match = nullptr;
		if (!Slot.bEnabled) Trace.Reason = TEXT("停用");
		else if (Winner.WinningSource != ENPCSource::None) Trace.Reason = TEXT("未评估 · 高优先级反应已命中");
		else if (!Row) Trace.Reason = TEXT("条目缺失");
		else if (!TownTime::Contains(Minute, Row->TimeWindowStart, Row->TimeWindowEnd)) Trace.Reason = TEXT("时段外");
		else if (!Triggered(*Row, Match)) Trace.Reason = FString(TriggerLabel(Row->TriggerType)) + TEXT(" ×");
		else
		{
			FString Extra;
			const bool bPassed = MeetsCondition(*Row, Extra);
			const FString Conditions = FString(TriggerLabel(Row->TriggerType)) + TEXT(" ✓") +
				(Extra.IsEmpty() ? FString() : TEXT(" · ") + Extra);
			if (!bPassed) { Trace.Reason = Conditions; continue; }
			FNPCBehaviorDecision Candidate;
			Candidate.WinningSource = ENPCSource::Reaction;
			Candidate.WinningRowId = Slot.ReactionId;
			Candidate.AbilityTag = Row->RequiredAbilityTag;
			Candidate.ActivityLabel = Row->ActionLabel;
			Candidate.Context.DialogueText = Row->DialogueText;
			Candidate.Context.bOpenDoor = Row->TriggerType == ENPCReactionTrigger::DoorNeedsOpen;
			if (Candidate.AbilityTag == TownTags::Ability_Combat && BirthBox.IsValid() &&
				(Row->TriggerType == ENPCReactionTrigger::TownUnderAttack || Row->TriggerType == ENPCReactionTrigger::BanditRaidActive))
			{
				if (auto* Root = BirthBox->RootBox())
				{
					Candidate.Context.RaidBox = Root;
					Candidate.Context.RaidRound = Root->GetRaidRound();
					Candidate.Context.bRaider = Row->TriggerType == ENPCReactionTrigger::BanditRaidActive;
				}
			}
			if (Resolve(Candidate, Row->TargetObjectTag, Row->bUseOwnerFilter, Match, Trace.Reason,Row->TargetBinding,Row->TargetScope))
			{
				Trace.bHit = true;
				if (!Candidate.SameAction(Snapshot.Current))
				{
					Explanation.Detail.Source = TEXT("进阶反应 ") + Slot.ReactionId.ToString();
					if (Match) Explanation.Detail.Source += TEXT(" · ") + (Match->DisplayName.IsEmpty() ? Match->ObjectTag.ToString() : Match->DisplayName);
					else if (Row->TriggerType == ENPCReactionTrigger::EnemyInSight) Explanation.Detail.Source += TEXT(" · 自身感知");
					else Explanation.Detail.Source += TEXT(" · 事件箱 ") + Town->EventLabel(BirthBox.IsValid() ? BirthBox->RootBox() : nullptr);
					Explanation.Detail.Reason = Conditions;
					if (Snapshot.Current.WinningSource == ENPCSource::Schedule) Explanation.Detail.Reason += TEXT("，反应优先于日程");
				}
				Winner = MoveTemp(Candidate);
			}
			Trace.Reason = Conditions + TEXT("\n") + Trace.Reason;
		}
	}

	Snapshot.ScheduleChoice = Snapshot.InitialChoice = INDEX_NONE;
	Snapshot.FallbackReason.Reset();
	Snapshot.ScheduleId = NAME_None;
	Snapshot.ScheduleStatus = TEXT("无日程");
	if (const auto* Ids = DB.ScheduleIds.Find(NPC->NPCId))
	{
		for (int32 Index = 0; Index < Ids->Num(); ++Index)
		{
			const FName Id = (*Ids)[Index];
			const auto& Row = DB.Schedules[Id];
			if (!TownTime::Contains(Minute, Row.StartMinute, Row.EndMinute)) continue;
			Snapshot.ScheduleId = Id;
			const FName LogicalId = Row.bContinuesPreviousDay ? Ids->Last() : Id;
			const int32 Day = Town->GetEnvironment().DayIndex - (Row.bContinuesPreviousDay ? 1 : 0);
			const int32* CompletedDay = Row.bOncePerSlot ? CompletedSlots.Find(LogicalId) : nullptr;
			if (CompletedDay && *CompletedDay == Day)
			{
				bSlotCompleted = true;
				Snapshot.ScheduleStatus = TEXT("本时段已完成");
				if (Row.bStartNextOnSuccess)
					StartNextSlot(*Ids, Index, Winner);
				break;
			}
			SelectSchedule(Row, LogicalId, Day, Winner, EScheduleUse::Normal, &Explanation);
			if (Winner.WinningSource == ENPCSource::None)
			{
				const int32 Attempt = FMath::Max(0, Snapshot.ScheduleChoice);
				BlockedActivity = Row.Activity(Attempt).ActivityLabel + TEXT(" [") + LogicalId.ToString() + TEXT("] · ") + Snapshot.ScheduleStatus;
				// A success-gated next activity must not run via the failure path.
				if (Row.bStartNextOnSuccess)
					Snapshot.ScheduleStatus = TEXT("尚未完成 · 等待重试 · ") + Snapshot.ScheduleStatus;
				else
					BorrowLater(*Ids, Row, LogicalId, Winner);
			}
			else if (Winner.WinningSource == ENPCSource::Schedule && !Snapshot.FallbackReason.IsEmpty() &&
				(Snapshot.ScheduleStatus == TEXT("改选") || !LastWarning.IsEmpty()))
				BlockedActivity = Snapshot.FallbackReason;
			break;
		}
	}

	auto* Abilities = NPC->Abilities.Get();
	const bool bChanged = !Winner.SameAction(Snapshot.Current);
	const bool bInactive = Winner.AbilityTag.IsValid() && !Abilities->IsAbilityExecuting(Winner.AbilityTag);
	// A completed instant action must not spin once per frame via OnChanged.
	const bool bRetry = bInactive && Now - LastStartTime >= .5;
	// Record the outgoing action before a new ability can synchronously report its own failure.
	// A claim released within the same tick can leave the winning action unchanged.
	if (bChanged || bRetry || !PendingFailure.Log.IsEmpty() ||
		(PreviousSchedule != Snapshot.ScheduleId && Winner.WinningSource == ENPCSource::None && Explanation.BlockedChoice != INDEX_NONE))
		RecordDecision(Minute, bSlotCompleted && Winner.WinningSource == ENPCSource::None &&
			!Snapshot.Current.Context.OnceSlot.IsNone() ?
			Snapshot.Current.ActivityLabel + TEXT("完成") : Cause, Winner, PreviousSchedule, Explanation);
	LogFallback(Winner, BlockedActivity);
	PendingFailure = {};
	if (bChanged || bRetry)
	{
		Snapshot.Current = Winner;
		if (Winner.WinningSource == ENPCSource::None) Abilities->CancelCurrentAbility();
		else
		{
			LastStartTime = Now;
			if (bChanged && Winner.AbilityTag != TownTags::Ability_ServeCustomer && Winner.AbilityTag != TownTags::Ability_DoorControl)
				NPC->Say(Winner.Context.DialogueText);
			if (!Abilities->ExecuteAbility(Winner.AbilityTag, Winner.Context))
			{
				Abilities->CancelCurrentAbility();
				ReportFailure(TEXT("开始时条件已变更"));
			}
		}
	}
	else if (Snapshot.Current.bEarlyStart != Winner.bEarlyStart)
	{
		// Same continuous action at the real boundary. Keep its navigation/animation in progress.
		Snapshot.Current.bEarlyStart = Winner.bEarlyStart;
	}
	if (bChanged || bInactive || Snapshot.Abilities.IsEmpty() || ObservedStates != Abilities->GetActiveStateTags())
	{
		ObservedStates = Abilities->GetActiveStateTags();
		Snapshot.Abilities = Abilities->Status();
		NPC->RefreshLabel();
	}
}

bool UNPCBehaviorSchedulerComponent::AddReaction(FName Id)
{
	if (!Town || !Town->GetDatabase().Reactions.Contains(Id) ||
		RuntimeReactions.ContainsByPredicate([Id](const FNPCReactionSlot& S) { return S.ReactionId == Id; })) return false;
	RuntimeReactions.AddDefaulted_GetRef().ReactionId = Id;
	EvaluateNow(TEXT("挂载反应"));
	return true;
}

bool UNPCBehaviorSchedulerComponent::RemoveReaction(int32 Index)
{
	if (!RuntimeReactions.IsValidIndex(Index)) return false;
	RuntimeReactions.RemoveAt(Index);
	EvaluateNow(TEXT("移除反应"));
	return true;
}

bool UNPCBehaviorSchedulerComponent::MoveReaction(int32 Index, int32 Delta)
{
	if (!RuntimeReactions.IsValidIndex(Index) || (Delta != 1 && Delta != -1) ||
		!RuntimeReactions.IsValidIndex(Index + Delta)) return false;
	RuntimeReactions.Swap(Index, Index + Delta);
	EvaluateNow(TEXT("调序"));
	return true;
}

bool UNPCBehaviorSchedulerComponent::ToggleReaction(int32 Index)
{
	if (!RuntimeReactions.IsValidIndex(Index)) return false;
	auto& Slot = RuntimeReactions[Index];
	Slot.bEnabled = !Slot.bEnabled;
	EvaluateNow(TEXT("启停反应"));
	return true;
}

void UNPCBehaviorSchedulerComponent::RestoreDefaults()
{
	if (!Town || !NPC) return;
	RuntimeReactions = Town->GetDatabase().Masters[NPC->NPCId].Reactions;
	EvaluateNow(TEXT("恢复默认"));
}
