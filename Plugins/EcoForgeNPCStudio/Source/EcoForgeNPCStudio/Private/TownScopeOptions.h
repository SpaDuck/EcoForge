#pragma once
#include "Town/TownTypes.h"
#include "TownDefinitions.h"

namespace TownScopeOptions
{
	inline const FNPCAbilityDefinitionRow* Find(UDataTable* Table, FGameplayTag Ability)
	{
		if (!Table || Table->GetRowStruct()!=FNPCAbilityDefinitionRow::StaticStruct()) return nullptr;
		for (const auto& Row : Table->GetRowMap())
		{
			const auto* Def = reinterpret_cast<const FNPCAbilityDefinitionRow*>(Row.Value);
			if (Def->AbilityTag == Ability) return Def;
		}
		return nullptr;
	}
	inline FString Key(ETownTargetScope Scope)
	{
		return StaticEnum<ETownTargetScope>()->GetNameStringByValue(static_cast<int64>(Scope));
	}
	inline FString Label(ETownTargetScope Scope)
	{
		return Scope == ETownTargetScope::Inherit ? TEXT("能力默认") :
			StaticEnum<ETownTargetScope>()->GetDisplayNameTextByValue(static_cast<int64>(Scope)).ToString();
	}
	inline const TArray<ETownTargetScope> Modes = { ETownTargetScope::Inherit, ETownTargetScope::HomeTown,
		ETownTargetScope::HomePlace, ETownTargetScope::CurrentPlace, ETownTargetScope::Automatic };
	inline ETownTargetScope Parse(const FString& Value)
	{
		for (auto Mode : Modes) if (Value == Key(Mode)) return Mode;
		return ETownTargetScope::Inherit;
	}
	inline FString DefaultLabel(ETownTargetScope Scope)
	{
		return Scope == ETownTargetScope::Inherit ? TEXT("按能力和目标类型") : Label(Scope);
	}
}
