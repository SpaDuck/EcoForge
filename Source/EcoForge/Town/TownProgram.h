#pragma once
#include "NPCAbility.h"
#include "TownProgram.generated.h"

struct ECOFORGE_API FTownProgram
{
	static const TMap<FName,FName>& Actions();
	static const TArray<FString>& Options(FName Op);
	static bool NeedsObject(const TArray<FTownAction>& Steps);
	static TArray<FName> Functions(const TArray<FTownAction>& Steps);
	static bool Validate(const TArray<FTownAction>& Steps,FString& Error);
	static FString Simulate(const TArray<FTownAction>& Steps,int32 FailAt=0);
};

UCLASS()
class ECOFORGE_API UNPCAbility_Program : public UNPCAbility
{
	GENERATED_BODY()
public:
	virtual void Initialize(UNPCAbilityComponent* Owner,const FNPCAbilityDefinitionRow& Definition) override;
	virtual bool CanStart(const FNPCAbilityContext& In) const override;
	virtual bool IsInteractingWith(const ATownWorldObject* Object) const override;
	virtual void MoveCompleted(bool Success) override;
private:
	virtual void Begin() override;
	virtual void Step() override;
	virtual void Arrived() override;
	virtual void Cleanup() override;
	void Advance(bool Success);
	void Release();
	void Timeout();
	void BindingChanged();
	virtual void RemoteReady(ATownWorldObject* Object) override;
	virtual bool CanTravelBeforeStart(const FTownObjectRecord& Record) const override;
	FGuid LogicalId;
	FGameplayTag LookupType;
	FGameplayTag LookupOwner;
	bool bResumeStep=false;
	FName BoundRole;
	TWeakObjectPtr<ATownWorldObject> BoundObject;
	void Run();
	bool Visible(AActor* Other) const;
	void FindPerson(const FTownAction& S);
	bool MatchesActivity(const FString& Activity) const;
	void PointMove(const FTownAction& S);
	void RestoreSpeed();
	void Follow(const FTownAction& S);
	TMap<FString,TWeakObjectPtr<AActor>> Memory;
	TOptional<FVector> SavedPosition, PointGoal;
	TOptional<float> SavedSpeed;
	double Until=-1;
	TArray<FTownAction> Steps;
	TMap<int32,int32> Counts;
	TWeakObjectPtr<AActor> Target;
	TWeakObjectPtr<ATownWorldObject> Held;
	TArray<FGameplayTag> Added;
	FTimerHandle Deadline;
	int32 PC=0, Point=0, Budget=0;
	double RetryAfter=0;
	bool bMoving=false, bWaiting=false, bDone=false;
	bool bAttacking=false;
};
