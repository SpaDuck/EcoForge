// Copyright Epic Games, Inc. All Rights Reserved.

#include "EcoForgeGameMode.h"
#include "EcoForgeCharacter.h"
#include "Town/TownNPCCharacter.h"
#include "Engine/DataTable.h"
#include "UObject/ConstructorHelpers.h"

AEcoForgeGameMode::AEcoForgeGameMode()
{
	ActiveTownMasterTable = TSoftObjectPtr<UDataTable>(FSoftObjectPath(TEXT("/Game/EcoForge/DataTown/SlotA/DT_NPCMaster.DT_NPCMaster")));
	DefaultNPCClass = TSoftClassPtr<ATownNPCCharacter>(FSoftObjectPath(TEXT("/Game/EcoForge/Blueprints/BP_TownNPC.BP_TownNPC_C")));

	// set default pawn class to our Blueprinted character
	static ConstructorHelpers::FClassFinder<APawn> PlayerPawnBPClass(TEXT("/Game/ThirdPerson/Blueprints/BP_ThirdPersonCharacter"));
	if (PlayerPawnBPClass.Class != NULL)
	{
		DefaultPawnClass = PlayerPawnBPClass.Class;
	}
}
