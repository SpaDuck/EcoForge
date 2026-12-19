#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "TownTypes.h"
#include "TownArea.h"
#include "TownNPCCharacter.generated.h"

class UAnimSequence;
class UNPCAbilityComponent;
class UNPCBehaviorSchedulerComponent;
class UWidgetComponent;

UCLASS(Blueprintable)
class ECOFORGE_API ATownNPCCharacter : public ACharacter
{
	GENERATED_BODY()
public:
	ATownNPCCharacter();
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Town") FGuid InstanceId;
	UPROPERTY(VisibleInstanceOnly, Category="Town") TMap<FName,FGuid> BindingIds;
	UPROPERTY(VisibleInstanceOnly, Category="Town") TMap<FName,FName> BindingKeys;
	ATownWorldObject* ResolveBinding(FName Key,FString* Error=nullptr);
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Town") FName NPCId;
	TWeakObjectPtr<ULevel> BirthLevel;
	FTownEventBinding EventBinding;
	FVector HomeOrigin = FVector::ZeroVector;
	FTownMembership HomeMembership(const FTownPlaces& Places) const;
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Town") FNPCIdentityRow Identity;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Town") TObjectPtr<UNPCAbilityComponent> Abilities;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Town") TObjectPtr<UNPCBehaviorSchedulerComponent> Scheduler;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Town") TObjectPtr<UWidgetComponent> LabelWidget;

	bool InitializeNPC(FName Id, const FNPCIdentityRow& Row);
	void RefreshLabel();
	void Say(const FString& Text);
	void Gesture(float Lean, float Twist, float Duration = .42f);
	void ResetGesture();
	float BeginAttackOnce();
	static const TMap<FString,FString>& Emotes();
	float BeginEmote(const FString& Key);
	void EndAttackOnce();
	void SetInteractionPose(ETownInteractionPose Pose) { InteractionPose = Pose; }
	ETownInteractionPose GetInteractionPose() const { return InteractionPose; }
	void SetFacingTarget(bool bFace);
	bool IsHostileTo(const ATownNPCCharacter& Target) const;
	ATownNPCCharacter* NearestEnemy(bool bSightOnly, const FNPCAbilityContext* Engagement = nullptr) const;

protected:
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
private:
	mutable uint32 CachedPlaceRevision = MAX_uint32;
	mutable FVector CachedOrigin = FVector::ZeroVector;
	mutable FTownMembership CachedHome;
	mutable FTownEventBinding CachedBinding;
#if WITH_DEV_AUTOMATION_TESTS
	friend class FTownVisualPlaybackTest;
	friend class FTownOnceScheduleTest;
	friend class FTownAtomTest;
	friend class FTownOncePIETest;
#endif
	bool ApplyVisual(const FNPCVisualRow& Spec, const FLinearColor& Tint);
	ETownInteractionPose InteractionPose = ETownInteractionPose::Idle;
	void UpdateCharacterAnimation();
	void ClearDialogue();
	void UpdateGesture();

	UPROPERTY(Transient) TObjectPtr<UAnimSequence> AnimIdle;
	UPROPERTY(Transient) TObjectPtr<UAnimSequence> AnimWalk;
	UPROPERTY(Transient) TObjectPtr<UAnimSequence> AnimRun;
	UPROPERTY(Transient) TObjectPtr<UAnimSequence> AnimAction;
	UPROPERTY(Transient) TObjectPtr<UAnimSequence> AnimWork;
	UPROPERTY(Transient) TObjectPtr<UAnimSequence> AnimInteract;
	UPROPERTY(Transient) TObjectPtr<UAnimSequence> AnimSit;
	UPROPERTY(Transient) TObjectPtr<UAnimSequence> AnimSleep;
	UPROPERTY(Transient) TObjectPtr<UAnimSequence> CurrentAnim;
	bool bUsesSingleNodeAnims = false;
	bool bPlayingAttackOnce = false;

	float GestureLean = 0.f;
	float GestureTwist = 0.f;
	float GestureStart = 0.f;
	float GestureDuration = 0.f;
	FRotator NeutralRotation = FRotator::ZeroRotator;
	FString Dialogue;
	FTimerHandle DialogueTimer;
	FTimerHandle GestureTimer;
	FTimerHandle AnimTimer;
};
