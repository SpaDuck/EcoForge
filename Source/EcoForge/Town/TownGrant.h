#pragma once

#include "TownTypes.h"
#include "Misc/TVariant.h"

// Parameter strings are the DT wire format. Abilities see typed values local to this grant.
struct ECOFORGE_API FTownGrant
{
	static bool CheckDefinition(const FNPCAbilityDefinitionRow& Def, FString& Error);
	bool Parse(const FNPCAbilityDefinitionRow& Def, const FNPCAbilityGrant& Grant, ENPCFaction Side, FString& Error);

	template<class T> const T* Find(const FString& Key) const
	{
		const auto* Value = Values.Find(Key);
		return Value ? Value->TryGet<T>() : nullptr;
	}
private:
	TMap<FString, TVariant<bool, int32, float, FString, FGameplayTag>> Values;
};
