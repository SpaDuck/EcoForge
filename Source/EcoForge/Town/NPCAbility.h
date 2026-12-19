#pragma once

#include "CoreMinimal.h"
#include "TownTypes.h"
#include "TownGrant.h"
#include "NPCAbility.generated.h"

struct FTownObjectRecord;
class ATownNPCCharacter;
class ATownAIController;
class UNPCAbilityComponent;

UCLASS(Abstract)
class ECOFORGE_API UNPCAbility : public UObject
{
	GENERATED_BODY()
public:
	virtual void Initialize(UNPCAbilityComponent* InComponent, const FNPCAbilityDefinitionRow& Definition);
	FGameplayTag Tag;
	bool bPassive = false;
	FTownGrant Parameters;
	TArray<FName> RequiredFunctions;
	FName RunningFunction;
	virtual bool CanStart(const FNPCAbilityContext& In) const;
	void Start(const FNPCAbilityContext& In);
	void Cancel();
	virtual bool IsInteractingWith(const ATownWorldObject* Object) const { return false; }
	virtual void MoveCompleted(bool bSuccess);
	void NavigationResult(bool bSuccess);
protected:
	virtual void Begin();
	virtual void Arrived() {}
	virtual void Step() {}
	virtual void Cleanup() {}
	virtual void ApproachFailed() { Fail(TEXT("无法到达目标站位")); }
	void Navigate(FVector Goal, float Radius, bool bPrecise = false);
	void ApproachRemote(FGuid Id);
	virtual void RemoteReady(ATownWorldObject* Object);
	virtual bool CanTravelBeforeStart(const FTownObjectRecord& Record) const { return false; }
	bool bRemoteApproach=false;
	void Delay(float Seconds, bool bLoop = false);
	void Finish(bool bSucceeded = true);
	void Fail(const FString& Reason);
	void Focus(AActor* Target);
	ATownAIController* AI() const;
	ATownNPCCharacter* Actor() const;
	UNPCAbilityComponent* Component() const;
	FNPCAbilityContext Context;
	bool bRunning = false;
	bool bFailed = false;
private:
	void CheckApproach();
	void CheckRemote();
	FGuid RemoteId;
	FVector RouteGoal=FVector::ZeroVector;
	FTimerHandle RemoteTimer;
	double RetryRouteAt=0.;
	double WaitingSince = -1.;
	int32 RouteFailures = 0;
	bool bRouting=false;
	TOptional<FVector> ApproachGoal;
	FVector LastProgressLocation = FVector::ZeroVector;
	double LastProgressTime = 0.;
	FTimerHandle Timer;
};

UCLASS()
class ECOFORGE_API UNPCAbility_Disguise : public UNPCAbility
{
	GENERATED_BODY()
public:
	bool Covers(ENPCFaction Observer) const;
};

UCLASS()
class ECOFORGE_API UNPCAbility_Move : public UNPCAbility
{
	GENERATED_BODY()
public:
	virtual bool CanStart(const FNPCAbilityContext& In) const override;
private:
	virtual void Arrived() override;
	virtual bool CanTravelBeforeStart(const FTownObjectRecord&) const override { return true; }
};

UCLASS()
class ECOFORGE_API UNPCAbility_Wait : public UNPCAbility
{
	GENERATED_BODY()
	virtual bool CanTravelBeforeStart(const FTownObjectRecord&) const override { return true; }
};

UCLASS()
class ECOFORGE_API UNPCAbility_Interact : public UNPCAbility
{
	GENERATED_BODY()
public:
	virtual bool IsInteractingWith(const ATownWorldObject* Object) const override;
	virtual bool CanStart(const FNPCAbilityContext& In) const override;
private:
	virtual void Begin() override;
	virtual void Step() override;
	virtual void Arrived() override;
	virtual void Cleanup() override;
	virtual void ApproachFailed() override;
	virtual bool CanTravelBeforeStart(const FTownObjectRecord& Record) const override;
};

UCLASS()
class ECOFORGE_API UNPCAbility_Patrol : public UNPCAbility
{
	GENERATED_BODY()
public:
	virtual bool CanStart(const FNPCAbilityContext& In) const override;
private:
	virtual void Begin() override;
	virtual void Arrived() override;
	virtual void Step() override;
	int32 Index = 0;
};

UCLASS()
class ECOFORGE_API UNPCAbility_Combat : public UNPCAbility
{
	GENERATED_BODY()
public:
	virtual bool CanStart(const FNPCAbilityContext& In) const override;
private:
	virtual void Begin() override;
	virtual void Step() override;
	virtual void Cleanup() override;
	double NextSwing = 0;
	double NextShout = 0;
	FVector LastGoal = FVector::ZeroVector;
	bool bChasing = false;
	bool bRallied = false;
	virtual void Arrived() override { bChasing = false; }
};

UCLASS()
class ECOFORGE_API UNPCAbility_ServeCustomer : public UNPCAbility
{
	GENERATED_BODY()
public:
	virtual bool CanStart(const FNPCAbilityContext& In) const override;
private:
	virtual void Begin() override;
	virtual void Arrived() override;
	virtual void Step() override;
	TWeakObjectPtr<AActor> Guest;
};

UCLASS()
class ECOFORGE_API UNPCAbility_DoorControl : public UNPCAbility
{
	GENERATED_BODY()
public:
	virtual bool CanStart(const FNPCAbilityContext& In) const override;
private:
	virtual void Begin() override;
	virtual void Step() override;
	virtual void ApproachFailed() override;
	virtual void Arrived() override;
	int32 Failures = 0;
};
