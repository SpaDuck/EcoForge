#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "TownTypes.h"
#include "NPCAbilityComponent.generated.h"

class UNPCAbility;

UCLASS(ClassGroup=(Town), meta=(BlueprintSpawnableComponent))
class ECOFORGE_API UNPCAbilityComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UNPCAbilityComponent();
	bool InitializeAbilities(const TArray<FNPCAbilityGrant>& GrantedAbilities, ENPCFaction Side);
	UFUNCTION(BlueprintPure, Category="Town") bool HasAbility(FGameplayTag AbilityTag) const;
	UFUNCTION(BlueprintPure, Category="Town") bool IsAbilityAvailable(FGameplayTag AbilityTag) const;
	const UNPCAbility* FindAbility(FGameplayTag Tag) const { return Instances.FindRef(Tag).Get(); }
	bool CanExecuteAbility(FGameplayTag AbilityTag, const FNPCAbilityContext& Context) const;
	UFUNCTION(BlueprintPure, Category="Town") bool IsAbilityExecuting(FGameplayTag AbilityTag) const;
	bool ExecuteAbility(FGameplayTag AbilityTag, const FNPCAbilityContext& Context);
	bool IsInteractingWith(const ATownWorldObject* Object) const;
	void CancelCurrentAbility();
	void ShutdownAbilities();
	void Complete(UNPCAbility* Ability);
	FGameplayTag BlockingTag(FGameplayTag Tag) const;
	FGameplayTag BlockedFunction(FName Function) const;
	FString LastActionResult;
	TArray<FNPCAbilityStatusEntry> Status() const;
	UFUNCTION(BlueprintCallable, Category="Town") void AddStateTag(FGameplayTag Tag);
	UFUNCTION(BlueprintCallable, Category="Town") void RemoveStateTag(FGameplayTag Tag);
	void ApplyTimedStun(float Duration);
	UFUNCTION(BlueprintCallable, Category="Town") void ToggleStateTag(FGameplayTag Tag);
	UFUNCTION(BlueprintPure, Category="Town") bool HasStateTag(FGameplayTag Tag) const;
	const FGameplayTagContainer& GetActiveStateTags() const { return ActiveStateTags; }
	DECLARE_MULTICAST_DELEGATE_OneParam(FChanged, const FString&);
	FChanged OnChanged;
protected:
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
private:
	void ActivateState(FGameplayTag Tag);
	void EndTimedStun();
	FTimerHandle StunExpiry;
	bool bManualStun = false;
	UPROPERTY(Transient) TMap<FGameplayTag, TObjectPtr<UNPCAbility>> Instances;
	UPROPERTY(Transient) TObjectPtr<UNPCAbility> Active;
	FGameplayTagContainer ActiveStateTags;
	bool bInitialized = false;
};
