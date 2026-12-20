#pragma once

#include "TownTypes.h"

struct FTownDatabase
{
	TMap<FGameplayTag, FNPCAbilityDefinitionRow> Abilities;
	TMap<FGameplayTag, FTownStateDefinitionRow> States;
	TMap<FName, FNPCVisualRow> Visuals;
	TMap<FName, FNPCAnimationSetRow> AnimationSets;
	TMap<FName, FNPCMasterRow> Masters;
	TMap<FName, FNPCIdentityRow> Identities;
	TMap<FName, FNPCScheduleRow> Schedules;
	TMap<FName, FNPCReactionRow> Reactions;
	TMap<FName, TArray<FName>> ScheduleIds;

	const FNPCIdentityRow* FindIdentity(FName NPCId) const
	{
		const FNPCMasterRow* Row = Masters.Find(NPCId);
		return Row ? Identities.Find(Row->IdentityRowId) : nullptr;
	}

	// Ids are sorted by start minute. Never skip a second one-shot or wrap to the same logical block.
	FName NextContinuousSlot(const TArray<FName>& Ids, int32 Index) const;
	bool Load(UDataTable* Master, TArray<TObjectPtr<UDataTable>>& Tables, FString& Error);
#if WITH_EDITOR
	// A preview must also work while an identity is being edited, before all four tables validate.
	static const FNPCIdentityRow* FindEditorIdentity(UDataTable* Master, FName NPCId, UDataTable*& OutIdentities);
	static UDataTable* ImportGolden(TArray<TObjectPtr<UDataTable>>& Tables, FString& Error);
#endif
};
