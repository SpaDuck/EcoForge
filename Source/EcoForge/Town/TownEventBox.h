#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Components/ActorComponent.h"
#include "TownTypes.h"
#include "TownEventBox.generated.h"

DECLARE_MULTICAST_DELEGATE_OneParam(FTownLocalEvent, const FString&);

class ATownWorldObject;
class ATownNPCCharacter;

// Public town messages travel one level down. Object events stay at their owner.
UCLASS(BlueprintType, ClassGroup=(Town), meta=(DisplayName="场所事件盒"))
class ECOFORGE_API UTownEventBoxComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Town", meta=(DisplayName="小镇受到袭击")) bool bUnderAttack = false;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Town", meta=(DisplayName="小镇天气")) ETownWeatherType Weather = ETownWeatherType::Sunny;
	UFUNCTION(BlueprintCallable, Category="Town") void SetUnderAttack(bool bActive);
	UFUNCTION(BlueprintCallable, Category="Town") void SetLocalWeather(ETownWeatherType Value);
	UTownEventBoxComponent* RootBox() const;
	FString Label() const;
	void ResetLinks();
	void AttachToTown(UTownEventBoxComponent& Town);
	void PublicChange(const FString& Cause);
	void SyncMembers();
	void PublishState(const FString& Cause);
	void ObjectChanged(ATownWorldObject& Object, const FString& Cause, bool bRemoved = false, bool bSilent = false);
	bool IsOpen() const { return !OpenDoors.IsEmpty() || !OpenVenues.IsEmpty(); }
	bool bManualDoor = false;
	// One roster per town, shared by its shops. Members join only when their assault action starts.
	uint32 GetRaidRound() const { return RaidRound; }
	const auto& GetRaiders() const { return Raiders; }
	void SetRaider(ATownNPCCharacter& NPC, uint32 Round, bool bJoining);
	bool IsRaider(const ATownNPCCharacter& NPC) const;
	int32 RaiderCount() const;
	FTownLocalEvent OnChanged;
private:
	uint32 RaidRound = 1;
	TMap<FGuid, TWeakObjectPtr<ATownNPCCharacter>> Raiders;
	TWeakObjectPtr<UTownEventBoxComponent> Parent;
	TArray<TWeakObjectPtr<UTownEventBoxComponent>> Children;
	TSet<FGuid> OpenDoors;
	TSet<FGuid> OpenVenues;
	TMap<FGuid,TWeakObjectPtr<ATownWorldObject>> Members;
};

// Compatibility for old maps without event-enabled Places.
UCLASS(Blueprintable, NotPlaceable, meta=(DisplayName="Town Event Box (旧版兼容)"))
class ECOFORGE_API ATownEventBox : public AActor
{
	GENERATED_BODY()
public:
	ATownEventBox();
	UPROPERTY(VisibleAnywhere, Category="Town") TObjectPtr<UTownEventBoxComponent> Events;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Town") FString BoxName;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Town") bool bUnderAttack = false;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Town") ETownWeatherType Weather = ETownWeatherType::Sunny;
	UFUNCTION(BlueprintCallable, Category="Town") void SetUnderAttack(bool bActive);
	UFUNCTION(BlueprintCallable, Category="Town") void SetLocalWeather(ETownWeatherType Value);
	static ULevel* SourceLevel(const AActor& Marker);
	FString Label() const;
protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
};
