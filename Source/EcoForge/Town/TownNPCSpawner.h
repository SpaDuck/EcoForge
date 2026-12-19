#pragma once

#include "CoreMinimal.h"
#include "Components/WidgetComponent.h"
#include "GameFramework/Actor.h"
#include "TownArea.h"
#include "TownNPCSpawner.generated.h"

class ATownNPCCharacter;
class ATownWorldObject;
class UDataTable;
class UTownWorldSubsystem;

/** World-space Slate preview. The game never constructs a widget for this component. */
UCLASS(NotBlueprintable)
class UTownSpawnerLabelComponent : public UWidgetComponent
{
	GENERATED_BODY()
#if WITH_EDITOR
public:
	virtual void InitWidget() override;
	virtual void UpdateRenderTarget(FIntPoint DesiredRenderTargetSize) override;
	virtual void OnUnregister() override;
	virtual FMatrix GetRenderMatrix() const override;
	virtual FBoxSphereBounds CalcBounds(const FTransform& LocalToWorld) const override;

private:
	void TickEditorFacing(UWorld* World, ELevelTick TickType, float DeltaTime);
	void FaceEditorViewport();
	FTransform LabelTransform(const FTransform& Anchor) const;
	FQuat Facing = FQuat::Identity;
	TWeakPtr<class STextBlock> SubtitleLabel;
#endif
};

UCLASS(Blueprintable)
class ECOFORGE_API ATownNPCSpawner : public AActor
{
	GENERATED_BODY()
public:
	ATownNPCSpawner();
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Town|Bindings") FGuid InstanceId;
	UPROPERTY(EditInstanceOnly, BlueprintReadWrite, Category="Town|Events", meta=(DisplayName="事件归属"))
	FTownEventBinding EventBinding;
	virtual void PostLoad() override;
	virtual void PostActorCreated() override;
#if WITH_EDITOR
	virtual void PostEditImport() override;
#endif

	// Role -> logical address. The other level can be entirely absent while authoring.
	UPROPERTY(VisibleInstanceOnly, Category="Town|Bindings")
	TMap<FName,FName> BindingKeys;
	// Slot name -> world object InstanceId, edited through the filtered details panel.
	UPROPERTY(EditInstanceOnly, AdvancedDisplay, Category="Town|Bindings")
	TMap<FName,FGuid> BindingIds;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

#if WITH_EDITOR
	static void PreviewAnchors(UTownWorldSubsystem& Town);
	UDataTable* GetEditorMaster() const;
	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void PostRegisterAllComponents() override;
	virtual void PostUnregisterAllComponents() override;
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;

	UFUNCTION(CallInEditor, BlueprintCallable, Category="Town")
	void RefreshEditorMarker();
	const FText& GetEditorMarkerTitle() const { return EditorMarkerTitle; }
	const FText& GetEditorMarkerSubtitle() const { return EditorMarkerSubtitle; }
#endif
#if WITH_EDITORONLY_DATA
	UPROPERTY(VisibleAnywhere, Transient, Category="Town") FText EditorMarkerTitle;
	UPROPERTY(VisibleAnywhere, Transient, Category="Town") FText EditorMarkerSubtitle;
#endif
	UFUNCTION(CallInEditor, Category="Town") TArray<FString> GetNPCIdOptions() const;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town", meta=(GetOptions="GetNPCIdOptions")) FName NPCId;
	UPROPERTY(EditAnywhere, Category="Town") TSubclassOf<ATownNPCCharacter> NPCClassOverride;
	ATownNPCCharacter* SpawnAssigned(UTownWorldSubsystem& Town, TArray<TWeakObjectPtr<ATownNPCCharacter>>& Out) const;
	void SpawnAll(UTownWorldSubsystem& Town, TArray<TWeakObjectPtr<ATownNPCCharacter>>& Out) const;
	static ATownNPCCharacter* SpawnSingleRow(UTownWorldSubsystem& Town, FName Id, const FVector& PreferredOrigin,
		const FRotator& PreferredRotation, bool bUseExactOrigin, UClass* ClassOverride = nullptr);
#if WITH_EDITOR
private:
	void UpdateEditorMarker(bool bSyncLabel);
	bool bUpdatingMarker = false;
	void OnMarkerSourceChanged(UObject* Object, FPropertyChangedEvent& Change);
	void WatchMarkerTable(TObjectPtr<UDataTable>& Previous, UDataTable* Table);
	FDelegateHandle MarkerSourceHandle;
#endif
#if WITH_EDITORONLY_DATA
private:
	// Keep the observed tables alive across editor GC without saving slot references into the level.
	UPROPERTY(Transient, DuplicateTransient) TObjectPtr<UDataTable> MarkerMaster;
	UPROPERTY(Transient, DuplicateTransient) TObjectPtr<UDataTable> MarkerIdentities;
#endif
};
