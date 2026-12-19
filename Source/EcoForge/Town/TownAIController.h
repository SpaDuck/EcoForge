#pragma once

#include "CoreMinimal.h"
#include "AIController.h"
#include "TownAIController.generated.h"

class UAISenseConfig_Sight;
class UNPCAbility;

UCLASS()
class ECOFORGE_API ATownAIController : public AAIController
{
	GENERATED_BODY()
public:
	ATownAIController();
	void ConfigureSight(float Radius);
	void Navigate(UNPCAbility* Ability, FVector Goal, float Radius, bool bPrecise);
	void CancelNavigation();
	bool CanSee(AActor* Other) const;
	virtual void OnMoveCompleted(FAIRequestID RequestID, const FPathFollowingResult& Result) override;
	virtual ETeamAttitude::Type GetTeamAttitudeTowards(const AActor& Other) const override;
protected:
	virtual void OnPossess(APawn* InPawn) override;
private:
	UPROPERTY(Transient) TObjectPtr<UAISenseConfig_Sight> Sight;
	TWeakObjectPtr<UNPCAbility> Listener;
	FAIRequestID PendingMove = FAIRequestID::InvalidRequest;
};
