#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "GameplayTagContainer.h"
#include "TownArea.h"
#include "TownTypes.h"
#include "TownObjectCatalog.generated.h"

class ATownWorldObject;

// Authored identity and approach coordinates. Never serialize actor references or live reservations.
USTRUCT()
struct ECOFORGE_API FTownObjectRecord
{
	GENERATED_BODY()
	UPROPERTY(VisibleAnywhere, Category="Town") FGuid Id;
	// Derived after merging all levels. Neighboring maps must never be baked into this file.
	UPROPERTY(Transient) FTownMembership Membership;
	UPROPERTY(VisibleAnywhere, Category="Town") FTownEventBinding EventBinding;
	UPROPERTY(VisibleAnywhere, Category="Town") FGameplayTag Tag;
	UPROPERTY(VisibleAnywhere, Category="Town") FGameplayTag Owner;
	UPROPERTY(VisibleAnywhere, Category="Town") FName Address;
	UPROPERTY(VisibleAnywhere, Category="Town") FVector Location = FVector::ZeroVector;
	UPROPERTY(VisibleAnywhere, Category="Town") FVector Stand = FVector::ZeroVector;
	UPROPERTY(VisibleAnywhere, Category="Town") int32 Capacity = 1;
	// Per-session occupancy. Never persisted to the authoring asset.
	int32 OccupiedSlots=0;
	UPROPERTY(VisibleAnywhere, Category="Town") bool bDisabled = false;
	UPROPERTY(VisibleAnywhere, Category="Town") FName ActorName;
#if WITH_EDITORONLY_DATA
	UPROPERTY(VisibleAnywhere, Category="Town") FGuid EditorGuid;
	UPROPERTY(VisibleAnywhere, Category="Town") FString Label;
	UPROPERTY(VisibleAnywhere, Category="Town") FName Level;
	UPROPERTY(VisibleAnywhere, Category="Town") TArray<FName> Layers;
#endif
	static FTownObjectRecord Capture(const ATownWorldObject& Object);
};

struct ECOFORGE_API FTownCatalogSnapshot
{
	TArray<FTownObjectRecord> Records;
	FTownPlaceLayout Layout;
	TSet<FGuid> Conflicts;
	void Resolve();
};

UCLASS()
class ECOFORGE_API UTownObjectCatalog : public UDataAsset
{
	GENERATED_BODY()
public:
	static constexpr int32 CurrentVersion = 1;
	UPROPERTY(VisibleAnywhere, Category="Town") int32 Version = 0;
	UPROPERTY(VisibleAnywhere, Category="Town") FName SourceLevel;
#if WITH_EDITORONLY_DATA
	UPROPERTY(VisibleAnywhere, Category="Town") FString SourceStamp;
#endif
	UPROPERTY(VisibleAnywhere, Category="Town") TArray<FTownObjectRecord> Records;
	UPROPERTY(VisibleAnywhere, Category="Town") TArray<FTownAreaRecord> Areas;
	static FString PackageName(FName Map);
	static FString PackageName(const UWorld& World);
	static UTownObjectCatalog* LoadLevel(FName Map);
	static UTownObjectCatalog* LoadFor(const UWorld& World);
	static FTownCatalogSnapshot Assemble(UWorld& World, bool bEditorOverlay=false, FName OnlyType=NAME_None, TSet<FGuid>* Loaded=nullptr);
#if WITH_EDITOR
	static FString MapStamp(FName Map);
	static FTownCatalogSnapshot CaptureLevel(UWorld& World, ULevel& Level, TSet<FGuid>* Loaded=nullptr);
	static TArray<FTownObjectRecord> EditorSnapshot(UWorld& EditorWorld, FName OnlyType=NAME_None, TSet<FGuid>* Loaded=nullptr);
#endif
};

// World-local indexes. Owner-filtered lookups only visit matching records.
struct ECOFORGE_API FTownObjectIndex
{
	void Put(const FTownObjectRecord& Row);
	void UpdatePlaces(const FTownPlaceLayout& Places);
	const TArray<FGuid>* InArea(FGameplayTag Tag,FGuid Area) const { return LocalGroups.Find({Tag, Area}); }
	void Remove(FGuid Id);
	void SetOccupancy(FGuid Id,int32 Count);
	const FTownObjectRecord* Find(FGuid Id) const { return Rows.Find(Id); }
	FGuid ByAddress(FName Address, FString& Problem) const;
	const TArray<FGuid>* Candidates(FGameplayTag Tag,FGameplayTag Owner) const;
	int32 Num() const { return Rows.Num(); }
private:
	void AddMembership(const FTownObjectRecord& Row);
	TMap<TPair<FGameplayTag,FGuid>,TArray<FGuid>> LocalGroups;
	TMap<FGuid, FTownObjectRecord> Rows;
	TMap<FName,TArray<FGuid>> Addresses;
	TMap<TPair<FGameplayTag,FGameplayTag>,TArray<FGuid>> Groups;
};

class ATownNPCCharacter;
struct ECOFORGE_API FTownObjectQuery
{
	FGameplayTag Tag;
	FGameplayTag Owner;
	FGuid Exact;
	ETownTargetScope Scope = ETownTargetScope::Inherit;
	// A typed lookup inherits the scheduled target. Named slots are mandatory and local to the Spawner.
	bool Bind(const ATownNPCCharacter& NPC,FName Role,FString& Reason);
	bool BindSlot(const ATownNPCCharacter& NPC,FName Slot,FString& Reason);
	static FGameplayTag RoleTag(FName Role);
};

struct FTownTarget
{
	FGuid Id;
	FVector Stand = FVector::ZeroVector;
	TWeakObjectPtr<ATownWorldObject> Actor;
};
