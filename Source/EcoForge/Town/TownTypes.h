#pragma once

#include "CoreMinimal.h"
#include "Engine/DataTable.h"
#include "GameplayTagContainer.h"
#include "TownTypes.generated.h"

class ATownWorldObject;
class UNPCAbility;
class UAnimInstance;
class UAnimSequence;
class USkeletalMesh;

// Forward branches use 1-based indices. Only a bounded Loop may jump backwards.
USTRUCT(BlueprintType)
struct ECOFORGE_API FTownAction
{
	GENERATED_BODY()
	UPROPERTY(EditAnywhere, Category="Town") FName Op;
	UPROPERTY(EditAnywhere, Category="Town") FString Arg;
	UPROPERTY(EditAnywhere, Category="Town") float Seconds = 0;
	UPROPERTY(EditAnywhere, Category="Town") int32 OnFailure = 0;
	UPROPERTY(EditAnywhere, Category="Town") int32 Limit = 0;
};

USTRUCT(BlueprintType)
struct ECOFORGE_API FTownStateDefinitionRow : public FTableRowBase
{
	GENERATED_BODY()
	UPROPERTY(EditAnywhere, Category="Town", meta=(Categories="State")) FGameplayTag StateTag;
	UPROPERTY(EditAnywhere, Category="Town") bool bBlockAll = false;
	UPROPERTY(EditAnywhere, Category="Town") TArray<FName> BlockedFunctions;
};

UENUM(BlueprintType)
enum class ETownTargetScope : uint8
{
	Inherit UMETA(DisplayName="使用默认"),
	Automatic UMETA(DisplayName="不限场所"),
	HomeTown UMETA(DisplayName="所属城镇"),
	HomePlace UMETA(DisplayName="所属场所"),
	CurrentPlace UMETA(DisplayName="当前场所")
};

UENUM(BlueprintType)
enum class ENPCParameterType : uint8 { Boolean, Integer, Float, Enum, GameplayTag };

USTRUCT(BlueprintType)
struct ECOFORGE_API FNPCParameterSpec
{
	GENERATED_BODY()
	UPROPERTY(EditAnywhere, Category="Town") FString Key;
	UPROPERTY(EditAnywhere, Category="Town") FString Label;
	UPROPERTY(EditAnywhere, Category="Town") ENPCParameterType Type = ENPCParameterType::Boolean;
	// Only enum and tag parameters use an explicit list of allowed values.
	UPROPERTY(EditAnywhere, Category="Town") TArray<FString> Options;
};

USTRUCT(BlueprintType)
struct ECOFORGE_API FNPCGrantValue
{
	GENERATED_BODY()
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FString Key;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FString Value;
};

USTRUCT(BlueprintType)
struct ECOFORGE_API FNPCAbilityGrant
{
	GENERATED_BODY()
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town", meta=(Categories="Ability")) FGameplayTag AbilityTag;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") TArray<FNPCGrantValue> Parameters;
};

// Shared definitions, loaded independently of the published A/B roster.
USTRUCT(BlueprintType)
struct ECOFORGE_API FNPCAbilityDefinitionRow : public FTableRowBase
{
	GENERATED_BODY()
	UPROPERTY(EditAnywhere, Category="Town", meta=(Categories="Ability")) FGameplayTag AbilityTag;
	// Optional designer text. Row names and AbilityTag remain the stable identifiers.
	UPROPERTY(EditAnywhere, Category="Town", meta=(ToolTip="能力中文名称，留空时沿用默认显示。")) FString DisplayName;
	UPROPERTY(EditAnywhere, Category="Town", meta=(MultiLine="true",ToolTip="能力用途及使用限制，供策划在两个工作台查看。")) FString Description;
	UPROPERTY(EditAnywhere, Category="Town") TSubclassOf<UNPCAbility> AbilityClass;
	UPROPERTY(EditAnywhere, Category="Town") bool bDefaultGranted = false;
	UPROPERTY(EditAnywhere, Category="Town") bool bPassive = false;
	UPROPERTY(EditAnywhere, Category="Town") TArray<FNPCParameterSpec> GrantParameters;
	ETownTargetScope ScopeFor(FGameplayTag Target, ETownTargetScope Override, bool bZoned) const;
	UPROPERTY(EditAnywhere, Category="Town", meta=(ToolTip="使用默认时按能力和目标类型推导。")) ETownTargetScope DefaultTargetScope = ETownTargetScope::Inherit;
	// Native abilities use this as their guard. For programs this is the derived set of all step functions.
	UPROPERTY(EditAnywhere, Category="Town", meta=(ToolTip="组合能力自动汇总所有步骤使用的功能。原生能力用此列检查全程限制。")) TArray<FName> RequiredFunctions;
	UPROPERTY(EditAnywhere, Category="Town", meta=(ToolTip="组合能力全程依赖的功能。留空时按步骤检查，保留可选分支。")) TArray<FName> ActivationFunctions;
	virtual void OnDataTableChanged(const UDataTable* Table, FName RowName) override;
	UPROPERTY(EditAnywhere, Category="Town") TArray<FTownAction> Steps;
};

USTRUCT(BlueprintType)
struct ECOFORGE_API FNPCVisualRow : public FTableRowBase
{
	GENERATED_BODY()
	UPROPERTY(EditAnywhere, Category="Town") TSoftObjectPtr<USkeletalMesh> Mesh;
	UPROPERTY(EditAnywhere, Category="Town") TSoftClassPtr<UAnimInstance> AnimBlueprint;
	UPROPERTY(EditAnywhere, Category="Town") FName AnimationSet;
	UPROPERTY(EditAnywhere, Category="Town", meta=(ClampMin="0.1",ClampMax="3")) float Scale = 1.f;
	UPROPERTY(EditAnywhere, Category="Town") bool bDefault = false;
	UPROPERTY(EditAnywhere, Category="Town") TArray<FName> LegacyNPCIds;
};

// Bare names resolve beside the mesh. Full asset paths reference shared clips.
USTRUCT(BlueprintType)
struct ECOFORGE_API FNPCAnimationSetRow : public FTableRowBase
{
	GENERATED_BODY()
	UPROPERTY(EditAnywhere, Category="Town") FString Idle;
	UPROPERTY(EditAnywhere, Category="Town") FString Walk;
	UPROPERTY(EditAnywhere, Category="Town") FString Run;
	UPROPERTY(EditAnywhere, Category="Town") FString Action;
	UPROPERTY(EditAnywhere, Category="Town") FString Interact;
	UPROPERTY(EditAnywhere, Category="Town") FString Sit;
	UPROPERTY(EditAnywhere, Category="Town") FString Sleep;
	UPROPERTY(EditAnywhere, Category="Town") FString Work;
};

enum class ETownInteractionPose : uint8 { Idle, Work, Sit, Sleep, Interact };

UENUM(BlueprintType)
enum class ENPCFaction : uint8 { Town, Bandit };

UENUM(BlueprintType)
enum class ENPCReactionTrigger : uint8
{
	TownUnderAttack, BanditRaidActive, ObjectVacant, GuestNeedsService, DoorNeedsOpen, DoorNeedsClose, EnemyInSight,
	Raining, Storm, ClearWeather
};

UENUM(BlueprintType)
enum class ENPCReactionCondition : uint8
{
	Always, InArea, OutsideArea, HasState, NoState, HasAbility, LacksAbility, CanUseAbility, CannotUseAbility,
	EnemyVisible, NoEnemyVisible, Raining, Dry, UnderAttack, Safe
};

UENUM(BlueprintType)
enum class ETownWeatherType : uint8 { Sunny, Rainy, Stormy };

USTRUCT(BlueprintType)
struct ECOFORGE_API FNPCReactionSlot
{
	GENERATED_BODY()
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FName ReactionId;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") bool bEnabled = true;
};

USTRUCT(BlueprintType)
struct ECOFORGE_API FNPCMasterRow : public FTableRowBase
{
	GENERATED_BODY()
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FString DisplayName;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FName IdentityRowId;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") TArray<FName> ScheduleRowIds;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") TArray<FName> ReactionRowIds;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") TSoftObjectPtr<UDataTable> IdentityTable;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") TSoftObjectPtr<UDataTable> BaseScheduleTable;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") TSoftObjectPtr<UDataTable> ReactionLibraryTable;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") TArray<FNPCReactionSlot> Reactions;
};

USTRUCT(BlueprintType)
struct ECOFORGE_API FNPCIdentityRow : public FTableRowBase
{
	GENERATED_BODY()
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FString DisplayName;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FString Occupation;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") ENPCFaction Faction = ENPCFaction::Town;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") float BaseMoveSpeed = 350.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") float SenseRadius = 1500.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FLinearColor VisualColor = FLinearColor::White;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FName VisualPreset;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FGameplayTag OwnerTag;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") TArray<FNPCAbilityGrant> GrantedAbilities;
};

USTRUCT(BlueprintType)
struct ECOFORGE_API FNPCScheduleActivity : public FTableRowBase
{
	GENERATED_BODY()
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FGameplayTag RequiredAbilityTag;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FGameplayTag TargetObjectTag;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") bool bUseOwnerFilter = false;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") ETownTargetScope TargetScope = ETownTargetScope::Inherit;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FString ActivityLabel;
	// Logical slot local to a Spawner. Empty selects by type (optionally by shared group).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town", meta=(ToolTip="Spawner 绑定名。多个活动可共用，禁止填写实例 GUID。")) FName TargetBinding;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town", meta=(ClampMin="1")) int32 Weight = 1;

	bool SameActivity(const FNPCScheduleActivity& Other) const
	{
		return RequiredAbilityTag == Other.RequiredAbilityTag && TargetObjectTag == Other.TargetObjectTag &&
			bUseOwnerFilter == Other.bUseOwnerFilter && ActivityLabel == Other.ActivityLabel &&
			TargetScope == Other.TargetScope && TargetBinding == Other.TargetBinding && Weight == Other.Weight;
	}
};

// The original flat columns are choice 0. Existing tables need no asset rewrite.
USTRUCT(BlueprintType)
struct ECOFORGE_API FNPCScheduleRow : public FNPCScheduleActivity
{
	GENERATED_BODY()
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FName NPCId;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") int32 StartMinute = 0;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") int32 EndMinute = 1440;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town", meta=(TitleProperty="ActivityLabel")) TArray<FNPCScheduleActivity> Alternatives;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town", meta=(DisplayName="每时段只执行一次")) bool bOncePerSlot = false;
	// A completed one-shot may start the next continuous block early. Do not confer its shift priority.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town", meta=(DisplayName="成功后提前执行下一段", EditCondition="bOncePerSlot", EditConditionHides))
	bool bStartNextOnSuccess = false;
	// Morning half of a split overnight block sharing its roll or completion with the evening.
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Town") bool bContinuesPreviousDay = false;

	int32 NumActivities() const { return 1 + Alternatives.Num(); }
	const FNPCScheduleActivity& Activity(int32 Index) const
	{
		return Index == 0 ? static_cast<const FNPCScheduleActivity&>(*this) : Alternatives[Index-1];
	}
};

USTRUCT(BlueprintType)
struct ECOFORGE_API FNPCReactionRow : public FTableRowBase
{
	GENERATED_BODY()
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FString DisplayName;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") ENPCReactionTrigger TriggerType = ENPCReactionTrigger::TownUnderAttack;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FGameplayTag ConditionObjectTag;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") ENPCReactionCondition ExtraCondition = ENPCReactionCondition::Always;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FName ExtraValue;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") int32 TimeWindowStart = 0;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") int32 TimeWindowEnd = 1440;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FGameplayTag RequiredAbilityTag;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FGameplayTag TargetObjectTag;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") bool bUseOwnerFilter = false;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") ETownTargetScope TargetScope = ETownTargetScope::Inherit;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FName TargetBinding;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FString ActionLabel;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FString DialogueText;
};

// A claim comes from the selected activity, never from a scan of the NPC's entire day.
struct FTownDuty
{
	FName Row;
	int32 Choice = INDEX_NONE;
};

struct FNPCAbilityContext
{
	FName OnceSlot;
	int32 OnceDay = 0;
	FTownDuty Duty;
	TWeakObjectPtr<class UTownEventBoxComponent> RaidBox;
	uint32 RaidRound = 0;
	bool bRaider = false;
	FGuid TargetId;
	TWeakObjectPtr<ATownWorldObject> TargetObject;
	TOptional<FVector> TargetLocation;
	bool IsRemote() const { return TargetId.IsValid() && TargetLocation.IsSet() && !TargetObject.IsValid(); }
	FGameplayTag TargetObjectTag;
	FGameplayTag OwnerFilter;
	ETownTargetScope ScopeOverride = ETownTargetScope::Inherit;
	ETownTargetScope TargetScope = ETownTargetScope::Inherit;
	bool bOpenDoor = false;
	bool bHoldAtDestination = false;
	FString DialogueText;
};

struct FNPCAbilityStatusEntry
{
	FGameplayTag AbilityTag;
	bool bHasAbility = false;
	bool bIsAvailable = false;
	bool bIsExecuting = false;
	FGameplayTag BlockingTag;
};

struct FNPCReactionTraceEntry
{
	FName ReactionId;
	FString Reason;
	bool bHit = false;
};

enum class ENPCSource : uint8 { None, Reaction, Schedule };

struct FNPCBehaviorDecision
{
	ENPCSource WinningSource = ENPCSource::None;
	FName WinningRowId;
	int32 ChoiceIndex = 0;
	bool bBorrowed = false;
	bool bEarlyStart = false;
	bool bTemporaryBlock = false;
	FGameplayTag AbilityTag;
	FNPCAbilityContext Context;
	FString ActivityLabel;

	bool SameAction(const FNPCBehaviorDecision& Other) const
	{
		return WinningSource == Other.WinningSource && WinningRowId == Other.WinningRowId && ChoiceIndex == Other.ChoiceIndex &&
			bBorrowed == Other.bBorrowed && Context.RaidBox == Other.Context.RaidBox &&
			// At the actual shift boundary only an acquired/lost duty requires restarting an early action.
			(bEarlyStart == Other.bEarlyStart || Context.Duty.Row == Other.Context.Duty.Row) &&
			Context.OnceSlot == Other.Context.OnceSlot && Context.OnceDay == Other.Context.OnceDay &&
			Context.RaidRound == Other.Context.RaidRound && Context.bRaider == Other.Context.bRaider &&
			Context.TargetScope == Other.Context.TargetScope && Context.TargetId == Other.Context.TargetId && Context.TargetObject == Other.Context.TargetObject &&
			Context.TargetLocation == Other.Context.TargetLocation && AbilityTag == Other.AbilityTag;
	}
};

struct FNPCDecisionCause
{
	FString Source;
	FString Reason;
};

enum class ENPCTransition : uint8 { Normal, Interrupted, Blocked, Resumed };

struct FNPCStateHistoryEntry
{
	int32 Minute = 0;
	FString Cause;
	FNPCBehaviorDecision Decision;
	// Capture the explanation at arbitration time. Actors and the live trace may change afterwards.
	ENPCTransition Transition = ENPCTransition::Normal;
	FString PreviousActivity;
	FNPCDecisionCause Detail;
	int32 BorrowStartMinute = INDEX_NONE;
	FString Describe() const;
};

struct FNPCRuntimeSnapshot
{
	FNPCBehaviorDecision Current;
	TArray<FNPCAbilityStatusEntry> Abilities;
	TArray<FNPCReactionTraceEntry> Trace;
	FName ScheduleId;
	FString ScheduleStatus;
	int32 ScheduleChoice = INDEX_NONE;
	int32 InitialChoice = INDEX_NONE;
	FString FallbackReason;
	TArray<FNPCStateHistoryEntry> StateHistory;
};

USTRUCT(BlueprintType)
struct ECOFORGE_API FTownPublicEvents
{
	GENERATED_BODY()
	UPROPERTY(BlueprintReadOnly, Category="Town") ETownWeatherType Weather = ETownWeatherType::Sunny;
	UPROPERTY(BlueprintReadOnly, Category="Town") bool bHasLocalEvents = true;
	UPROPERTY(BlueprintReadOnly, Category="Town") bool bBanditRaidActive = false;
};

struct FTownWorldEnvState : FTownPublicEvents
{
	int32 DayIndex = 0;
	float MinuteOfDay = 480.f;
	float TimeScaleMinutesPerSec = 2.f;
	bool bClockPaused = false;
	bool bTavernDoorOpen = false;
	bool bManualDoor = false;
	FString ActiveBatchSlot;
	FString DatabaseError;
};

namespace TownRowId
{
	inline bool IsValid(FName Id, TCHAR Segment)
	{
		const FString Key = Id.ToString();
		if (Key.Len() != 6 || Key[0] != Segment || Key.EndsWith(TEXT("00000"))) return false;
		for (int32 Index = 1; Index < 6; ++Index)
			if (Key[Index] < '0' || Key[Index] > '9') return false;
		return true;
	}
}

namespace TownTime
{
	inline bool Contains(int32 Minute, int32 Start, int32 End)
	{
		return Start <= End ? Start <= Minute && Minute < End : Minute >= Start || Minute < End;
	}

	inline FString Format(int32 Minute)
	{
		return FString::Printf(TEXT("%02d:%02d"), Minute / 60, Minute % 60);
	}
}
