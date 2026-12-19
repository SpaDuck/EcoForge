#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "TownArea.h"
#include "TownTypes.h"
#include "GameplayTagContainer.h"
#include "TownWorldObject.generated.h"

class ATownNPCCharacter;

UENUM(BlueprintType)
enum class ETownInteractionKind : uint8 { FromTag, Generic, Forge, TavernSeat, Bed, Disabled };

struct FTownApproach
{
	FVector Location;
	float Radius;
	bool bPrecise;
};

class UWidgetComponent;
class UStaticMesh;
class UMaterialInterface;

USTRUCT(BlueprintType)
struct ECOFORGE_API FTownObjectVisualPart
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town|Visuals") TSoftObjectPtr<UStaticMesh> Mesh;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town|Visuals") TSoftObjectPtr<UMaterialInterface> Material;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town|Visuals") FVector RelativeLocation = FVector::ZeroVector;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town|Visuals") FRotator RelativeRotation = FRotator::ZeroRotator;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town|Visuals") FVector RelativeScale = FVector::OneVector;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town|Visuals") bool bSolidCollision = false;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town|Visuals") bool bCastShadow = true;
};

UCLASS(Blueprintable)
class ECOFORGE_API ATownWorldObject : public AActor
{
	GENERATED_BODY()
public:
	ATownWorldObject();
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Town|Bindings") FGuid InstanceId;
	UPROPERTY(EditInstanceOnly, BlueprintReadWrite, Category="Town|Events", meta=(DisplayName="事件归属"))
	FTownEventBinding EventBinding;
	// Public state is read-only. An unavailable source must not be interpreted as a safe town.
	UPROPERTY(VisibleInstanceOnly, Transient, BlueprintReadOnly, Category="Town|Events", meta=(DisplayName="小镇公共状态"))
	FTownPublicEvents PublicState;
	UFUNCTION(BlueprintImplementableEvent, Category="Town|Events", meta=(DisplayName="小镇公共状态变化"))
	void OnTownStateChanged(const FTownPublicEvents& State);
	void SyncTownState(const class UTownEventBoxComponent* Box);
	bool bDerivedInstanceId=false;
	// Optional address in the current world. No actor path is serialized by consumers.
	UPROPERTY(EditInstanceOnly, AdvancedDisplay, BlueprintReadOnly, Category="Town|Bindings", meta=(ToolTip="世界内唯一的物件地址，例如 ResidentA.Bed。不同关卡可直接填写同一个地址。"))
	FName BindingKey;
	virtual void PostActorCreated() override;
#if WITH_EDITOR
	virtual void PostEditImport() override;
	virtual void GetActorDescProperties(FPropertyPairsMap& Properties) const override;
#endif

	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void PostRegisterAllComponents() override;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town|Visuals") TArray<FTownObjectVisualPart> VisualParts;
	UFUNCTION(BlueprintCallable, Category="Town|Visuals") void SyncVisualParts();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FGameplayTag ObjectTag;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FGameplayTag OwnerTag;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") FString DisplayName;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") int32 SequenceIndex = 0;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town", meta=(ClampMin="1")) int32 MaxSlots = 1;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town") bool bIsDoor = false;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Town") bool bIsDoorOpen = false;
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Town") bool bNeedsService = false;
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Town") bool bServed = false;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Town") TObjectPtr<USceneComponent> Root;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Town") TObjectPtr<UStaticMeshComponent> VisualMesh;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Town") TObjectPtr<USceneComponent> DoorPivot;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Town") TObjectPtr<UWidgetComponent> LabelWidget;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town|Interaction")
	ETownInteractionKind Interaction = ETownInteractionKind::FromTag;
	ETownInteractionKind InteractionKind() const;
	// Only single slots may be handed over. A protected interaction finishes before anyone else can use it.
	UPROPERTY(EditAnywhere, AdvancedDisplay, Category="Town|Interaction", meta=(DisplayName="允许单人工位被抢占"))
	bool bAllowPreemption = true;
	virtual bool CanInteract(ATownNPCCharacter* User, FTownDuty Duty = {}) const;
	virtual FTownApproach BeginApproach(ATownNPCCharacter* User);
	virtual bool BeginInteraction(ATownNPCCharacter* User, FTownDuty Duty = {});
	virtual void EndInteraction(ATownNPCCharacter* User);
	virtual void ApproachFailed(ATownNPCCharacter* User);
	bool CanOperateDoor(bool bOpen) const;
	FVector DoorApproach(AActor* User, int32 Attempt) const;
	bool TryOperateDoor(ATownNPCCharacter* User, bool bOpen);
	bool CanServe(AActor* Server, AActor* Guest) const;
	bool TryServe(ATownNPCCharacter* Server, AActor* Guest);
	bool IsDoor() const;
	static constexpr float DoorStandOffset = 130.f;
	static constexpr float DoorOpenYaw = 95.f;
	bool CanClaim(AActor* User, FTownDuty Duty = {}) const;
	FString OccupancyReason(FNPCDecisionCause* Detail = nullptr) const;
	// A walking NPC can choose a free approach point without occupying the slot.
	void PlanApproach(AActor* User);
	void CancelApproach(AActor* User);
	UFUNCTION(BlueprintCallable, Category="Town") bool TryClaimSlot(AActor* User);
	bool TryClaimSlotWithPriority(AActor* User, FTownDuty Duty = {});
	UFUNCTION(BlueprintCallable, Category="Town") void ReleaseSlot(AActor* User);
	UFUNCTION(BlueprintCallable, Category="Town") void ReleaseAllSlots();
	UFUNCTION(BlueprintPure, Category="Town") bool IsVacant() const;
	UFUNCTION(BlueprintPure, Category="Town") bool IsOccupiedBy(AActor* User) const;
	UFUNCTION(BlueprintPure, Category="Town") FVector GetStandLocation(AActor* User) const;
	UFUNCTION(BlueprintCallable, Category="Town") void MarkSeatedNeedsService(AActor* Guest);
	UFUNCTION(BlueprintCallable, Category="Town") void CompleteService();
	UFUNCTION(BlueprintCallable, Category="Town") void SetDoorOpen(bool bOpen);
	AActor* NextGuest() const;
protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
private:
	// Stable indices across save/load, duplication and repeated construction. Never includes the door leaf.
	UPROPERTY(Instanced) TArray<TObjectPtr<UStaticMeshComponent>> PartComponents;
	bool bSyncingVisualParts = false;
	int32 FreeIndex(AActor* User = nullptr) const;
	void Changed(const TCHAR* Event);
	void UpdateDoorCollision(bool bClosed);
	void AnimateDoor();
	bool OnDuty(const ATownNPCCharacter& NPC, FTownDuty Duty) const;
	void RemoveOccupant(AActor* User, AActor* Replacement);
	FTownDuty OccupantDuty;
	TArray<TWeakObjectPtr<AActor>> Occupants;
	TMap<int32, TWeakObjectPtr<AActor>> Approaches;
	TArray<TWeakObjectPtr<AActor>> Pending;
	TArray<TWeakObjectPtr<AActor>> ServedGuests;
	void WorkPulse();
	FTimerHandle WorkTimer;
	TMap<TWeakObjectPtr<ATownNPCCharacter>, double> RetryAfter;
	FTimerHandle DoorTimer;
};
