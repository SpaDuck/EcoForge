// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "EcoForgeGameMode.generated.h"

class ATownNPCCharacter;
class UDataTable;

UCLASS(minimalapi)
class AEcoForgeGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AEcoForgeGameMode();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="EcoForge|Town")
	TSoftObjectPtr<UDataTable> ActiveTownMasterTable;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="EcoForge|Town")
	TSoftClassPtr<ATownNPCCharacter> DefaultNPCClass;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="EcoForge|Town")
	bool bEnableWeatherVisuals = true;

#if WITH_EDITORONLY_DATA
	/** Only for an empty scene using the editor JSON fallback. Never saved into the map. */
	UPROPERTY(EditAnywhere, Category="EcoForge|Town")
	bool bPreviewMissingTownObjects = true;
#endif
};
