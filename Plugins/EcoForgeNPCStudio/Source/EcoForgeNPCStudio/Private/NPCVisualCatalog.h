#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "NPCVisualCatalog.generated.h"

UCLASS()
class UNPCVisualCatalog : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()
public:
	// Import-only step. Opening Studio never generates or saves animation assets.
	UFUNCTION(BlueprintCallable, Category="EcoForge|Studio")
	static bool PrepareLargeAnimations();

	UFUNCTION(BlueprintCallable, Category="EcoForge|Studio")
	static FString SyncVisuals();

	static bool Discover(TMap<FString,FString>& Available, TMap<FString,FString>& Pending, FString& Status);
};
