#include "NPCAbilityComponent.h"
#include "NPCAbility.h"
#include "TownNPCCharacter.h"
#include "TownWorldSubsystem.h"
#include "Engine/World.h"
#include "TownTags.h"
#include "TimerManager.h"

UNPCAbilityComponent::UNPCAbilityComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

bool UNPCAbilityComponent::InitializeAbilities(const TArray<FNPCAbilityGrant>& GrantedAbilities, ENPCFaction Side)
{
	if (bInitialized || !GetWorld()) return false;
	const auto* Town = GetWorld()->GetSubsystem<UTownWorldSubsystem>();
	if (!Town) return false;
	const auto& Registry = Town->GetDatabase().Abilities;
	if (Registry.IsEmpty()) return false;
	const auto* NPC = Cast<ATownNPCCharacter>(GetOwner());
	if (!NPC) return false;
	TMap<FGameplayTag, FTownGrant> Grants;
	for (const auto& Pair : Registry)
		if (Pair.Value.bDefaultGranted) Grants.Add(Pair.Key);
	// Parse all grants before constructing anything; an invalid grant cannot leave a half-initialized NPC.
	for (const auto& Grant : GrantedAbilities)
	{
		const auto* Def = Registry.Find(Grant.AbilityTag);
		FString Error;
		if (!Def || !Grants.FindOrAdd(Grant.AbilityTag).Parse(*Def, Grant, Side, Error)) return false;
	}
	for (auto& Pair : Grants)
	{
		const auto& Def = Registry.FindChecked(Pair.Key);
		auto* Instance = NewObject<UNPCAbility>(this, Def.AbilityClass);
		Instance->Parameters = MoveTemp(Pair.Value);
		Instance->Initialize(this, Def);
		Instances.Add(Pair.Key, Instance);
	}
	bInitialized = true;
	return true;
}

bool UNPCAbilityComponent::HasAbility(FGameplayTag AbilityTag) const
{
	return Instances.Contains(AbilityTag);
}

FGameplayTag UNPCAbilityComponent::BlockedFunction(FName Function) const
{
	if (ActiveStateTags.IsEmpty()) return {};
	const auto* Town = GetWorld()->GetSubsystem<UTownWorldSubsystem>();
	if (!Town) return {};
	for (FGameplayTag State : ActiveStateTags)
		if (const auto* Rule = Town->GetDatabase().States.Find(State))
			if (Rule->bBlockAll || Rule->BlockedFunctions.Contains(Function)) return State;
	return {};
}

FGameplayTag UNPCAbilityComponent::BlockingTag(FGameplayTag Tag) const
{
	if (const auto* Instance = Instances.Find(Tag))
	{
		if ((*Instance)->bPassive) return {};
		for (FName Function : (*Instance)->RequiredFunctions)
			if (auto Block = BlockedFunction(Function); Block.IsValid()) return Block;
		return BlockedFunction((*Instance)->RunningFunction);
	}
	return {};
}

bool UNPCAbilityComponent::IsAbilityAvailable(FGameplayTag AbilityTag) const
{
	return HasAbility(AbilityTag) && !BlockingTag(AbilityTag).IsValid();
}

bool UNPCAbilityComponent::CanExecuteAbility(FGameplayTag AbilityTag, const FNPCAbilityContext& Context) const
{
	return IsAbilityAvailable(AbilityTag) && !Instances[AbilityTag]->bPassive && Cast<ATownNPCCharacter>(GetOwner()) && Instances[AbilityTag]->CanStart(Context);
}

bool UNPCAbilityComponent::IsAbilityExecuting(FGameplayTag AbilityTag) const
{
	return Active && Active->Tag == AbilityTag;
}

bool UNPCAbilityComponent::ExecuteAbility(FGameplayTag AbilityTag, const FNPCAbilityContext& Context)
{
	if (!CanExecuteAbility(AbilityTag, Context)) return false;
	CancelCurrentAbility();
	Active = Instances[AbilityTag];
	Active->Start(Context);
	return true;
}

bool UNPCAbilityComponent::IsInteractingWith(const ATownWorldObject* Object) const
{
	return Active && Active->IsInteractingWith(Object);
}

void UNPCAbilityComponent::CancelCurrentAbility()
{
	if (!Active) return;
	UNPCAbility* Old = Active;
	Active = nullptr;
	Old->Cancel();
}

void UNPCAbilityComponent::Complete(UNPCAbility* Ability)
{
	if (Active != Ability) return;
	CancelCurrentAbility();
	OnChanged.Broadcast(TEXT("能力完成"));
}

void UNPCAbilityComponent::ShutdownAbilities()
{
	if (GetWorld()) GetWorld()->GetTimerManager().ClearTimer(StunExpiry);
	bManualStun = false;
	OnChanged.Clear();
	CancelCurrentAbility();
	Instances.Reset();
	ActiveStateTags.Reset();
}

void UNPCAbilityComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	ShutdownAbilities();
	Super::EndPlay(Reason);
}

bool UNPCAbilityComponent::HasStateTag(FGameplayTag Tag) const
{
	return ActiveStateTags.HasTagExact(Tag);
}

void UNPCAbilityComponent::AddStateTag(FGameplayTag Tag)
{
	if (Tag == TownTags::State_Stunned) bManualStun = true;
	ActivateState(Tag);
}

// Keep the longest outstanding stun on the recipient, independent of the sender's lifetime.
void UNPCAbilityComponent::ApplyTimedStun(float Duration)
{
	if (!GetWorld() || !FMath::IsFinite(Duration) || Duration < .1f || Duration > 30.f) return;
	auto& Timers = GetWorld()->GetTimerManager();
	if (Timers.GetTimerRemaining(StunExpiry) < Duration)
		Timers.SetTimer(StunExpiry, this, &ThisClass::EndTimedStun, Duration);
	ActivateState(TownTags::State_Stunned);
}

void UNPCAbilityComponent::EndTimedStun()
{
	StunExpiry.Invalidate();
	if (!bManualStun) RemoveStateTag(TownTags::State_Stunned);
}

void UNPCAbilityComponent::ActivateState(FGameplayTag Tag)
{
	if (!Tag.IsValid() || HasStateTag(Tag)) return;
	ActiveStateTags.AddTag(Tag);
	if (Active && !IsAbilityAvailable(Active->Tag)) CancelCurrentAbility();
	OnChanged.Broadcast(TEXT("添加 ") + Tag.ToString());
}

void UNPCAbilityComponent::RemoveStateTag(FGameplayTag Tag)
{
	if (Tag == TownTags::State_Stunned)
	{
		bManualStun = false;
		if (StunExpiry.IsValid()) return;
	}
	if (!HasStateTag(Tag)) return;
	ActiveStateTags.RemoveTag(Tag);
	OnChanged.Broadcast(TEXT("移除 ") + Tag.ToString());
}

void UNPCAbilityComponent::ToggleStateTag(FGameplayTag Tag)
{
	if (HasStateTag(Tag)) RemoveStateTag(Tag);
	else AddStateTag(Tag);
}

TArray<FNPCAbilityStatusEntry> UNPCAbilityComponent::Status() const
{
	TArray<FNPCAbilityStatusEntry> Result;
	for (const auto& Pair : Instances)
	{
		const FGameplayTag Tag = Pair.Key;
		Result.Add(FNPCAbilityStatusEntry{Tag, HasAbility(Tag), IsAbilityAvailable(Tag), IsAbilityExecuting(Tag), BlockingTag(Tag)});
	}
	return Result;
}
