#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "TownTypes.h"
#include "NPCBehaviorScheduler.generated.h"

class ATownNPCCharacter;
class UTownWorldSubsystem;

UCLASS(ClassGroup=(Town), meta=(BlueprintSpawnableComponent))
class ECOFORGE_API UNPCBehaviorSchedulerComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UNPCBehaviorSchedulerComponent();
	void Start();
	class UTownEventBoxComponent* GetEventBox() const;
	FTownPublicEvents LocalEvents() const;
	void Stop();
	void RequestEvaluation(const FString& Cause);
	void EvaluateNow(const FString& Cause);
	void ReportFailure(const FString& Reason, bool bCooldown = true, FNPCDecisionCause Detail = {});
	void ReportCompletion(const FNPCAbilityContext& Context);
	const FNPCRuntimeSnapshot& GetSnapshot() const { return Snapshot; }
	const TArray<FNPCReactionSlot>& GetReactions() const { return RuntimeReactions; }
	UFUNCTION(BlueprintCallable, Category="Town") bool AddReaction(FName Id);
	UFUNCTION(BlueprintCallable, Category="Town") bool RemoveReaction(int32 Index);
	UFUNCTION(BlueprintCallable, Category="Town") bool MoveReaction(int32 Index, int32 Delta);
	UFUNCTION(BlueprintCallable, Category="Town") bool ToggleReaction(int32 Index);
	UFUNCTION(BlueprintCallable, Category="Town") void RestoreDefaults();
protected:
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
private:
	TWeakObjectPtr<class UTownEventBoxComponent> BirthBox;
	void ConnectEventBox();
	void Flush();
	void Pulse();
	struct FSchedulePick
	{
		int32 Initial = INDEX_NONE;
		int32 Current = INDEX_NONE;
		FString FallbackReason;
	};
	// Retain yesterday for a split overnight block. Entries are per spawned instance.
	TMap<int32, TMap<FName, FSchedulePick>> Picks;
	// This component belongs to one spawned NPC. Keep at most one day per logical block.
	TMap<FName, int32> CompletedSlots;
	struct FFailedAttempt
	{
		FName Row;
		int32 Choice;
		FGuid Target;
		double RetryAt;
		bool bRemote;
		FString Reason;
	};
	TArray<FFailedAttempt> FailedAttempts;
	struct FActionFailure
	{
		FString Log;
		FNPCDecisionCause Detail;
	};
	FActionFailure PendingFailure;
	struct FDecisionExplanation
	{
		FNPCDecisionCause Detail;
		int32 BlockedChoice = INDEX_NONE;
	};
	void RecordDecision(int32 Minute, const FString& Cause, const FNPCBehaviorDecision& Winner,
		FName PreviousSchedule, const FDecisionExplanation& Explanation);
	FString LastWarning;
	void LogFallback(const FNPCBehaviorDecision& Winner, const FString& BlockedActivity);
	void BorrowLater(const TArray<FName>& Ids, const FNPCScheduleRow& Block, FName LogicalId,
		FNPCBehaviorDecision& Winner);
	enum class EScheduleUse : uint8 { Normal, Borrowed, AfterSuccess };
	void StartNextSlot(const TArray<FName>& Ids, int32 Index, FNPCBehaviorDecision& Winner);
	void SelectSchedule(const FNPCScheduleRow& Block, FName LogicalId, int32 Day,
		FNPCBehaviorDecision& Winner, EScheduleUse Use, FDecisionExplanation* Explanation = nullptr);
	bool MeetsCondition(const FNPCReactionRow& Row, FString& Reason) const;
	double LastStartTime = -1.;
	bool Triggered(const FNPCReactionRow& Row, ATownWorldObject*& Match) const;
	bool Resolve(FNPCBehaviorDecision& Decision, FGameplayTag TargetTag, bool bOwnerFilter,
		ATownWorldObject* Match, FString& Reason, FName Binding, ETownTargetScope Scope, FNPCDecisionCause* Obstacle = nullptr) const;
	UPROPERTY(Transient) TArray<FNPCReactionSlot> RuntimeReactions;
	UPROPERTY(Transient) TObjectPtr<ATownNPCCharacter> NPC;
	UPROPERTY(Transient) TObjectPtr<UTownWorldSubsystem> Town;
	FNPCRuntimeSnapshot Snapshot;
	FGameplayTagContainer ObservedStates;
	FTimerHandle PulseTimer;
	FTimerHandle Deferred;
	FString PendingCause;
	bool bEvaluating = false;
};
