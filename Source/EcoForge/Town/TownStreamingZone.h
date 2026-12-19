#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "TownStreamingZone.generated.h"

class ULevelStreaming;

// This marker and both landing points live on permanent terrain. The loaded town owns its events.
UCLASS(meta=(DisplayName="Town Streaming Zone / 小镇流送"))
class ECOFORGE_API ATownStreamingZone : public AActor
{
	GENERATED_BODY()
public:
	ATownStreamingZone();
	UPROPERTY(EditInstanceOnly, Category="Streaming", meta=(DisplayName="小镇名称")) FString TownName;
	UPROPERTY(EditInstanceOnly, Category="Streaming", AdvancedDisplay, meta=(DisplayName="独立场所层（旧关卡选填）")) FName LogicLevel;
	UPROPERTY(EditInstanceOnly, Category="Streaming", meta=(DisplayName="LD 层（含场所）")) FName SceneryLevel;
	UPROPERTY(EditInstanceOnly, Category="Streaming", meta=(DisplayName="NPC 层")) FName RosterLevel;
	UPROPERTY(EditInstanceOnly, Category="Streaming", meta=(Units="cm", ClampMin="1", DisplayName="进入距离")) float EnterRadius=11000.f;
	UPROPERTY(EditInstanceOnly, Category="Streaming", meta=(Units="cm", ClampMin="1", DisplayName="离开距离")) float LeaveRadius=14500.f;
	UPROPERTY(EditInstanceOnly, Category="Streaming", meta=(DisplayName="镇外码头（世界坐标）")) FVector Landing;
	UPROPERTY(EditInstanceOnly, Category="Streaming", meta=(DisplayName="返回位置（世界坐标）")) FVector ReturnPoint;
	bool Travel(APlayerController* Player, bool bNear) const;
	bool IsReady() const;
	bool IsUnloaded() const;
	bool WantsTown() const { return bWanted; }
	FString Status() const;
protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
private:
	void UpdateStreaming();
	TArray<TWeakObjectPtr<ULevelStreaming>> Layers;
	bool bWanted=false;
	double Distance=-1;
	FTimerHandle CheckTimer;
};
