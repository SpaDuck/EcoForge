#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "TownDatabase.h"
#include "TownObjectCatalog.h"
#include "TownWorldSubsystem.generated.h"

class ATownNPCCharacter;
class ATownNPCSpawner;
class ATownArea;
class ATownEventBox;
class UTownEventBoxComponent;

DECLARE_MULTICAST_DELEGATE_OneParam(FTownEvent, const FString&);
DECLARE_MULTICAST_DELEGATE_OneParam(FTownEnvironmentEvent, const FTownWorldEnvState&);

UCLASS()
class ECOFORGE_API UTownWorldSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual void Deinitialize() override;
	virtual bool DoesSupportWorldType(EWorldType::Type WorldType) const override;

	const FTownWorldEnvState& GetEnvironment() const { return Env; }
	const FTownDatabase& GetDatabase() const { return Database; }
	const TArray<TWeakObjectPtr<ATownNPCCharacter>>& GetNPCs() const { return NPCs; }
	ATownWorldObject* FindInstance(FGuid Id,FString* Error=nullptr) const;
	ATownWorldObject* FindAddress(FName Address,FString* Error=nullptr) const;
	void RegisterEventBox(ATownEventBox* Box);
	void UnregisterEventBox(ATownEventBox* Box);
	UTownEventBoxComponent* BoxFor(ULevel* Level) const;
	UTownEventBoxComponent* BoxFor(const ATownNPCCharacter& NPC) const;
	UTownEventBoxComponent* BoxFor(const FTownObjectRecord& Record) const;
	UTownEventBoxComponent* GMBox() const;
	void ObjectChanged(ATownWorldObject& Object, const FString& Cause, bool bRemoved=false);
	void SendLocalEvent(const ATownNPCCharacter& NPC, const FString& Cause);
	void CycleEventBox();
	FTownPublicEvents PublicEventsFor(const UTownEventBoxComponent* Box) const;
	FTownWorldEnvState EnvironmentFor(const UTownEventBoxComponent* Box) const;
	FString EventLabel(const UTownEventBoxComponent* Box) const;
	FSimpleMulticastDelegate OnBoxesChanged;
	void RegisterArea(ATownArea* Area);
	void UnregisterArea(ATownArea* Area, bool bStreamedOut=true);
	TOptional<bool> IsInsideArea(const FVector& Location, FGameplayTag Tag) const;
	void NextDay();
	void RegisterSpawner(ATownNPCSpawner* Marker);
	void UnregisterSpawner(ATownNPCSpawner* Marker);
	void RegisterObject(ATownWorldObject* Object);
	void UnregisterObject(ATownWorldObject* Object,bool bStreamedOut=false);
	// Dynamic spawn systems may announce a logical destination before spawning the actor.
	void DeclareObject(const FTownObjectRecord& Record);
	void ForgetObject(FGuid Id);
	void UpdateOccupancy(const ATownWorldObject* Object,int32 Count);
	bool LookupTarget(FGuid Id,FTownTarget& Target,FString& Reason) const;
	FGuid BindingId(const ATownNPCCharacter& NPC,FName Role,FString& Reason) const;
	bool SelectTarget(ATownNPCCharacter& NPC,const FTownObjectQuery& Query,FGuid Preferred,
		FTownTarget& Out,FString& Reason,TFunctionRef<bool(const FTownTarget&)> Accept) const;
	const FTownObjectIndex& GetObjectIndex() const { return ObjectIndex; }
	TArray<ATownWorldObject*> FindObjects(FGameplayTag Tag, FGameplayTag OwnerFilter = {},
		const ATownNPCCharacter* NPC = nullptr, ETownTargetScope Scope = ETownTargetScope::Automatic) const;
	ETownTargetScope ResolveScope(FGameplayTag Ability, FGameplayTag Target, ETownTargetScope Override) const;
	bool TavernOpen(const ATownWorldObject& Seat) const;
	bool TavernOpen(const FTownObjectRecord& Seat) const;
	bool SameVenue(const ATownWorldObject& Door, const ATownWorldObject& Seat) const;
	const FTownPlaces& GetPlaces() const { return Places; }
	void NotifyWorldEvent(const FString& Cause);
	FTownEvent OnWorldEvent;
	FSimpleMulticastDelegate OnBindingChanged;
	FTownEnvironmentEvent OnEnvironmentChanged;

	UFUNCTION(BlueprintCallable, Category="Town") void StartBanditRaid();
	UFUNCTION(BlueprintCallable, Category="Town") void StopBanditRaid();
	UFUNCTION(BlueprintCallable, Category="Town") void ToggleBanditRaid();
	UFUNCTION(BlueprintCallable, Category="Town") void SetWeather(ETownWeatherType Weather);
	UFUNCTION(BlueprintCallable, Category="Town") void SetMinuteOfDay(float Minute);
	UFUNCTION(BlueprintCallable, Category="Town") void SetClockPaused(bool bPaused);
	UFUNCTION(BlueprintCallable, Category="Town") void SetTimeScale(float MinutesPerSecond);
	UFUNCTION(BlueprintCallable, Category="Town") bool ReloadTownDatabase();
	UFUNCTION(BlueprintCallable, Category="Town") void SpawnAllTownNPCs();
	void ToggleTavernDoor();
	void ResumeDoorSchedule();
	void CycleWeather();
	void CycleTimeOfDay();

private:
	FTownPlaces Places;
	void RebuildPlaces();
	void IndexRecord(FTownObjectRecord Record);
	void StartTown();
	void SpawnRoster();
	void AdvanceClock(float Minute);
	TArray<TWeakObjectPtr<ATownArea>> Areas;
	TArray<TWeakObjectPtr<ATownEventBox>> EventBoxes;
	TWeakObjectPtr<UTownEventBoxComponent> SelectedBox;
	TMap<FGuid,TWeakObjectPtr<UTownEventBoxComponent>> PlaceBoxes;
	TArray<UTownEventBoxComponent*> TownBoxes() const;
	bool bUsesPlacesForEvents = false;
	bool bUsesBoxes = false;
	FTownWorldEnvState Env;
	FTownDatabase Database;
	UPROPERTY(Transient) TArray<TObjectPtr<UDataTable>> LoadedTownTables;
	TMap<FGameplayTag, TArray<TWeakObjectPtr<ATownWorldObject>>> Objects;
	TArray<TWeakObjectPtr<ATownNPCCharacter>> NPCs;
	TMap<TWeakObjectPtr<ATownNPCSpawner>,TWeakObjectPtr<ATownNPCCharacter>> Spawned;
	using FObjectRefs=TArray<TWeakObjectPtr<ATownWorldObject>>;
	FTownObjectIndex ObjectIndex;
	// Object searches retain unloaded geometry. Only live Place actors can publish events.
	FTownPlaceLayout ObjectLayout;
	TMap<FGuid,FTownAreaRecord> CatalogAreas;
	TSet<FGuid> CatalogConflicts;
	TMap<FName,FGuid> AuthoredIds;
	TMap<FGuid,FObjectRefs> Instances;
#if WITH_DEV_AUTOMATION_TESTS
	friend class FTownPlacesTest;
	friend class FTownFrameworkTest;
	friend class FTownProgramTest;
	friend class FTownLogicalTargetsTest;
	friend class FTownWeightedScheduleTest;
	friend class FTownOnceScheduleTest;
	friend class FTownSuccessContinuationTest;
	friend class FTownAtomTest;
	friend class FTownVisitPIETest;
	friend class FTownOncePIETest;
	friend class FTownReactionFilterTest;
#endif
};
