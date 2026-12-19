#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "TownScenery.generated.h"

class UStaticMesh;
class UMaterialInterface;

// Editor helper for map construction. Output consists entirely of standard actors and ISMs.
UCLASS()
class UTownScenery : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()
public:
	UFUNCTION(BlueprintCallable, Category="EcoForge|Map")
	static bool BuildPaths(UWorld* World);

	UFUNCTION(BlueprintCallable, Category="EcoForge|Map")
	static bool SetViewBookmark(AActor* Camera, int32 Index);

	UFUNCTION(BlueprintCallable, Category="EcoForge|Map")
	static AActor* CreateGroup(UWorld* World, const FString& Label, FName Folder, FVector Pivot);

	UFUNCTION(BlueprintCallable, Category="EcoForge|Map")
	static bool AddPieces(AActor* Group, UStaticMesh* Mesh, UMaterialInterface* Material,
		const TArray<FTransform>& Pieces, bool bSolid, bool bShadow);
};
