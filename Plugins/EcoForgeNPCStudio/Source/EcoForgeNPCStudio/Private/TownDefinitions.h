#pragma once
#include "CoreMinimal.h"
class UDataTable;

namespace TownDefinitions
{
	UDataTable* Load(const FString& Name);
	bool Save(UDataTable* Table);
	bool Sync(FString& Error);
	void Start();
	void Stop();
}
