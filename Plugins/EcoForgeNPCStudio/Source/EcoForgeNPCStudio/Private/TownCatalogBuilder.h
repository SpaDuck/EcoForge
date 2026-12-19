#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "TownCatalogBuilder.generated.h"

UCLASS()
class UTownCatalogBuilder : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()
public:
	UFUNCTION(BlueprintCallable, Category="EcoForge|Studio")
	static bool RebuildObjectCatalog();
	static void Start();
	static void Stop();
};
