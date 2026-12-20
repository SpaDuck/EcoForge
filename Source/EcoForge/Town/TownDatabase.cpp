#include "TownDatabase.h"
#include "TownObjectCatalog.h"
#include "NPCAbility.h"
#include "TownProgram.h"
#include "TownVisualClips.h"
#include "Animation/AnimInstance.h"
#include "Engine/SkeletalMesh.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"

namespace
{
	template<class Row>
	bool CopyTownTable(UDataTable* Table, TMap<FName, Row>& Out, TArray<TObjectPtr<UDataTable>>& Tables, FString& Error)
	{
		if (!IsValid(Table) || Table->GetRowStruct() != Row::StaticStruct())
		{
			Error = TEXT("表缺失或行类型错误 / ") + Row::StaticStruct()->GetName();
			return false;
		}
		Tables.AddUnique(Table);
		Table->ForeachRow<Row>(TEXT("Town"), [&Out](FName Id, const Row& Data) { Out.Add(Id, Data); });
		return true;
	}

	template<class Row>
	UDataTable* LoadDefinitionTable(const TCHAR* Name, TArray<TObjectPtr<UDataTable>>& Tables, FString& Error)
	{
		const FString Path = FString(TEXT("/Game/EcoForge/DataTown/Definitions/")) + Name + TEXT(".") + Name;
		UDataTable* Table = LoadObject<UDataTable>(nullptr, *Path);
		if (!Table || Table->GetRowStruct()!=Row::StaticStruct() || Table->GetRowMap().IsEmpty())
		{
			Error = TEXT("定义表缺失、为空或行类型不符 / ") + Path;
			return nullptr;
		}
		Tables.AddUnique(Table);
		return Table;
	}

	bool RegisteredTownTag(FGameplayTag Tag)
	{
		return !Tag.IsValid() || FGameplayTag::RequestGameplayTag(Tag.GetTagName(), false) == Tag;
	}
}

FName FTownDatabase::NextContinuousSlot(const TArray<FName>& Ids, int32 Index) const
{
	if (!Ids.IsValidIndex(Index) || Ids.Num()<2) return NAME_None;
	int32 Next=(Index+1)%Ids.Num();
	// 23:00-02:00 is stored as [23:00,24:00) and [00:00,02:00). Both lead to 02:00.
	if (Next==0 && Schedules.FindChecked(Ids[0]).bContinuesPreviousDay) ++Next;
	return Next!=Index && !Schedules.FindChecked(Ids[Next]).bOncePerSlot ? Ids[Next] : NAME_None;
}

bool FTownDatabase::Load(UDataTable* Master, TArray<TObjectPtr<UDataTable>>& Tables, FString& Error)
{
	*this = FTownDatabase();
	Error.Reset();
	if (!CopyTownTable(Master, Masters, Tables, Error)) return false;
	if (Masters.IsEmpty())
	{
		Error = TEXT("NPC 主表为空");
		return false;
	}
	const FNPCMasterRow& Links = Masters.CreateConstIterator().Value();
	if (!CopyTownTable(Links.IdentityTable.LoadSynchronous(), Identities, Tables, Error) ||
		!CopyTownTable(Links.BaseScheduleTable.LoadSynchronous(), Schedules, Tables, Error) ||
		!CopyTownTable(Links.ReactionLibraryTable.LoadSynchronous(), Reactions, Tables, Error)) return false;

	auto Fail = [&Error](FName Id, const TCHAR* Message)
	{
		Error = Id.ToString() + TEXT(" / ") + Message;
		return false;
	};
	UDataTable* StateTable = LoadDefinitionTable<FTownStateDefinitionRow>(TEXT("DT_StateDefinitions"), Tables, Error);
	if (!StateTable) return false;
	for (FName Id : StateTable->GetRowNames())
	{
		const auto& Rule = *StateTable->FindRow<FTownStateDefinitionRow>(Id, TEXT("Town"));
		if (!Rule.StateTag.ToString().StartsWith(TEXT("State.")) || !RegisteredTownTag(Rule.StateTag) || States.Contains(Rule.StateTag))
			return Fail(Id,TEXT("无效或重复状态"));
		States.Add(Rule.StateTag,Rule);
	}
	UDataTable* AbilityTable = LoadDefinitionTable<FNPCAbilityDefinitionRow>(TEXT("DT_AbilityDefinitions"), Tables, Error);
	if (!AbilityTable) return false;
	for (FName Key : AbilityTable->GetRowNames())
	{
		const auto& Def = *AbilityTable->FindRow<FNPCAbilityDefinitionRow>(Key, TEXT("Town"));
		if (!Def.AbilityTag.ToString().StartsWith(TEXT("Ability.")) || !RegisteredTownTag(Def.AbilityTag) ||
			Abilities.Contains(Def.AbilityTag) || !Def.AbilityClass || Def.AbilityClass->HasAnyClassFlags(CLASS_Abstract))
			return Fail(Key, TEXT("能力标签或实现类无效，或重复注册"));
		if (Def.AbilityClass->IsChildOf(UNPCAbility_Program::StaticClass()))
		{
			if (!FTownProgram::Validate(Def.Steps,Error)) { Error=Key.ToString()+TEXT(" / ")+Error; return false; }
		}
		else if (!Def.Steps.IsEmpty()) return Fail(Key,TEXT("原生能力不能配置组合步骤"));
		if (!FTownGrant::CheckDefinition(Def, Error)) return false;
		Abilities.Add(Def.AbilityTag, Def);
	}
	UDataTable* VisualTable = LoadDefinitionTable<FNPCVisualRow>(TEXT("DT_NPCVisuals"), Tables, Error);
	if (!VisualTable || !CopyTownTable(VisualTable, Visuals, Tables, Error)) return false;
	UDataTable* Sets = LoadDefinitionTable<FNPCAnimationSetRow>(TEXT("DT_NPCAnimationSets"), Tables, Error);
	if (!Sets || !CopyTownTable(Sets, AnimationSets, Tables, Error)) return false;
	FName DefaultVisual;
	TMap<FName, FName> LegacyVisuals;
	for (const auto& Pair : Visuals)
	{
		const auto& Spec = Pair.Value;
		if (Spec.AnimBlueprint.IsNull() ? !AnimationSets.Contains(Spec.AnimationSet) : !Spec.AnimationSet.IsNone())
			return Fail(Pair.Key, TEXT("请配置有效动画集或动画蓝图"));
		if (Spec.Mesh.IsNull() || !FMath::IsWithinInclusive(Spec.Scale, .1f, 3.f) || (Spec.bDefault && !DefaultVisual.IsNone()))
			return Fail(Pair.Key, TEXT("模型、缩放或默认外观无效"));
		if (Spec.bDefault) DefaultVisual = Pair.Key;
		for (FName Id : Spec.LegacyNPCIds)
		{
			if (!TownRowId::IsValid(Id, '1') || LegacyVisuals.Contains(Id)) return Fail(Id, TEXT("旧版外观映射无效"));
			LegacyVisuals.Add(Id, Pair.Key);
		}
	}
	if (DefaultVisual.IsNone()) return Fail(NAME_None, TEXT("必须配置默认外观"));
	if (Identities.Num() != Masters.Num()) return Fail(NAME_None, TEXT("身份表数量不匹配"));
	TSet<FName> CheckedVisuals;
	TSet<FName> UsedIdentities;
	auto IsAction = [this](FGameplayTag Tag){
		const auto* Def = Abilities.Find(Tag);
		return Def && !Def->bPassive;
	};
	for (const auto& Pair : Reactions)
	{
		if (!TownRowId::IsValid(Pair.Key, '4')) return Fail(Pair.Key, TEXT("公共反应编号无效"));
		const auto& Row = Pair.Value;
		using C = ENPCReactionCondition;
		const auto Value = FGameplayTag::RequestGameplayTag(Row.ExtraValue, false);
		switch (Row.ExtraCondition)
		{
		case C::InArea:
		case C::OutsideArea:
			if (!Value.IsValid() || !Value.ToString().StartsWith(TEXT("Area."))) return Fail(Pair.Key,TEXT("区域条件缺少区域标签"));
			break;
		case C::HasState:
		case C::NoState:
			if (!States.Contains(Value)) return Fail(Pair.Key,TEXT("状态条件无效"));
			break;
		case C::HasAbility:
		case C::LacksAbility:
		case C::CanUseAbility:
		case C::CannotUseAbility:
			if (!Abilities.Contains(Value)) return Fail(Pair.Key,TEXT("能力条件无效"));
			break;
		default:
			if (!Row.ExtraValue.IsNone()) return Fail(Pair.Key,TEXT("该条件不接受参数"));
		}
		using E = ENPCReactionTrigger;
		const E Trigger = Row.TriggerType;
		const C Condition = Row.ExtraCondition;
		if (((Trigger == E::TownUnderAttack || Trigger == E::BanditRaidActive) && Condition == C::Safe) ||
			((Trigger == E::Raining || Trigger == E::Storm) && Condition == C::Dry) ||
			(Trigger == E::ClearWeather && Condition == C::Raining) ||
			(Trigger == E::EnemyInSight && Condition == C::NoEnemyVisible) ||
			((Condition == C::LacksAbility || Condition == C::CannotUseAbility) && Value == Row.RequiredAbilityTag))
			return Fail(Pair.Key,TEXT("附加条件与触发条件或所需能力矛盾"));
		if (!IsAction(Row.RequiredAbilityTag) || !RegisteredTownTag(Row.ConditionObjectTag) ||
			!RegisteredTownTag(Row.TargetObjectTag) || Row.TimeWindowStart < 0 || Row.TimeWindowStart >= 1440 ||
			Row.TimeWindowEnd < 0 || Row.TimeWindowEnd > 1440 || Row.TimeWindowStart == Row.TimeWindowEnd)
			return Fail(Pair.Key, TEXT("反应窗口或标签无效"));
	}
	for (const auto& Pair : Schedules)
	{
		const auto& Row = Pair.Value;
		if (!TownRowId::IsValid(Pair.Key, '3') || !Masters.Contains(Row.NPCId) || !IsAction(Row.RequiredAbilityTag) ||
			!RegisteredTownTag(Row.TargetObjectTag) || Row.StartMinute < 0 || Row.EndMinute > 1440 || Row.EndMinute <= Row.StartMinute)
			return Fail(Pair.Key, TEXT("日程引用、标签或时段无效"));
		ScheduleIds.FindOrAdd(Row.NPCId).Add(Pair.Key);
	}
	for (const auto& Pair : Masters)
	{
		const auto& Row = Pair.Value;
		TMap<FName,FGameplayTag> Slots;
		auto ValidSlot=[&](const auto& Activity){
			const FName Key=Activity.TargetBinding;
			if (Key.IsNone()) return true;
			FGuid Id;
			if (Activity.TargetScope != ETownTargetScope::Inherit || Activity.bUseOwnerFilter || !Activity.TargetObjectTag.IsValid() || FGuid::Parse(Key.ToString(),Id) ||
				FTownObjectQuery::RoleTag(Key).IsValid()) return false;
			if (const auto* Type=Slots.Find(Key)) return *Type==Activity.TargetObjectTag;
			Slots.Add(Key,Activity.TargetObjectTag);
			return true;
		};
		for (FName Key : ScheduleIds.FindRef(Pair.Key))
		{
			const auto& Block = Schedules.FindChecked(Key);
			for (int32 I = 0; I < Block.NumActivities(); ++I)
			{
				const auto& A = Block.Activity(I);
				if (!ValidSlot(A)) return Fail(Key,TEXT("日程绑定名、类型或归属冲突"));
				if (A.Weight <= 0 || !IsAction(A.RequiredAbilityTag) || !RegisteredTownTag(A.TargetObjectTag))
					return Fail(Key, *FString::Printf(TEXT("候选 %d 权重、能力或目标无效"), I+1));
			}
		}
		for (const auto& Slot : Row.Reactions)
			if (const auto* R=Reactions.Find(Slot.ReactionId); R && !ValidSlot(*R))
				return Fail(Slot.ReactionId,TEXT("反应绑定名、类型或归属冲突"));
		if (Row.IdentityTable != Links.IdentityTable || Row.BaseScheduleTable != Links.BaseScheduleTable ||
			Row.ReactionLibraryTable != Links.ReactionLibraryTable) return Fail(Pair.Key, TEXT("跨批次引用"));
		if (!TownRowId::IsValid(Pair.Key, '1') || !TownRowId::IsValid(Row.IdentityRowId, '2') ||
			UsedIdentities.Contains(Row.IdentityRowId)) return Fail(Pair.Key, TEXT("主表或身份编号无效"));
		UsedIdentities.Add(Row.IdentityRowId);
		const FNPCIdentityRow* Identity = FindIdentity(Pair.Key);
		if (!Identity || Identity->DisplayName != Row.DisplayName || !RegisteredTownTag(Identity->OwnerTag))
			return Fail(Pair.Key, TEXT("身份或能力配置无效"));
		TSet<FGameplayTag> Configured;
		for (const auto& Grant : Identity->GrantedAbilities)
		{
			const auto* Def = Abilities.Find(Grant.AbilityTag);
			if (!Def) return Fail(Pair.Key,TEXT("未知能力"));
			if (!Grant.Parameters.IsEmpty() && Configured.Contains(Grant.AbilityTag)) return Fail(Pair.Key,TEXT("重复授予带参数的能力"));
			Configured.Add(Grant.AbilityTag);
			FTownGrant Params;
			FString Why;
			if (!Params.Parse(*Def, Grant, Identity->Faction, Why)) return Fail(Pair.Key,*Why);
		}
		// Resolve v4 rows in the runtime snapshot only. Never dirty a published slot.
		FName& Preset = Identities.FindChecked(Row.IdentityRowId).VisualPreset;
		if (Preset.IsNone()) Preset = LegacyVisuals.Contains(Pair.Key) ? LegacyVisuals[Pair.Key] : DefaultVisual;
		if (!CheckedVisuals.Contains(Preset))
		{
			const auto* Spec = Visuals.Find(Preset);
			if (!Spec || !Spec->Mesh.LoadSynchronous() || (!Spec->AnimBlueprint.IsNull() && !Spec->AnimBlueprint.LoadSynchronous()))
				return Fail(Pair.Key, TEXT("外观预设、模型或动画蓝图无效"));
			FTownVisualClips Clips;
			if (Spec->AnimBlueprint.IsNull() && !Clips.Load(Spec->Mesh.Get(), AnimationSets.Find(Spec->AnimationSet), Error))
			{
				Error = Preset.ToString() + TEXT(" / ") + Error;
				return false;
			}
			CheckedVisuals.Add(Preset);
		}
		if (Row.ReactionRowIds.Num() != Row.Reactions.Num()) return Fail(Pair.Key, TEXT("反应数量不匹配"));
		TSet<FName> Bound;
		for (int32 Index = 0; Index < Row.Reactions.Num(); ++Index)
		{
			const FName Id = Row.Reactions[Index].ReactionId;
			if (Id != Row.ReactionRowIds[Index] || !Reactions.Contains(Id) || Bound.Contains(Id))
				return Fail(Pair.Key, TEXT("反应引用或顺序无效"));
			Bound.Add(Id);
		}
		TArray<FName>& Ids = ScheduleIds.FindOrAdd(Pair.Key);
		Ids.Sort([this](FName A, FName B) { return Schedules[A].StartMinute < Schedules[B].StartMinute; });
		if (Ids != Row.ScheduleRowIds) return Fail(Pair.Key, TEXT("日程引用或顺序无效"));
		int32 Next = 0;
		for (int32 Index=0; Index<Ids.Num(); ++Index)
		{
			const FName Id = Ids[Index];
			const auto& Schedule = Schedules[Id];
			if (Schedule.bStartNextOnSuccess && (!Schedule.bOncePerSlot || NextContinuousSlot(Ids,Index).IsNone()))
				return Fail(Id, TEXT("提前接续要求当前时段为单次，紧邻的下一时段为持续"));
			if (Schedule.StartMinute != Next) return Fail(Id, TEXT("日程重叠或缺口"));
			if (Schedule.bContinuesPreviousDay)
			{
				const auto& Evening = Schedules.FindChecked(Ids.Last());
				if (Schedule.StartMinute != 0 || Ids.Num() < 2 || (Schedule.Alternatives.IsEmpty() && !Schedule.bOncePerSlot) ||
					Schedule.bOncePerSlot != Evening.bOncePerSlot || Schedule.bStartNextOnSuccess != Evening.bStartNextOnSuccess ||
					Schedule.NumActivities() != Evening.NumActivities()) return Fail(Id,TEXT("无效的跨午夜日程"));
				for (int32 I = 0; I < Schedule.NumActivities(); ++I)
					if (!Schedule.Activity(I).SameActivity(Evening.Activity(I))) return Fail(Id,TEXT("跨午夜候选不一致"));
			}
			Next = Schedule.EndMinute;
		}
		if (Next != 1440) return Fail(Pair.Key, TEXT("日程未覆盖全天"));
	}
	return true;
}

#if WITH_EDITOR
const FNPCIdentityRow* FTownDatabase::FindEditorIdentity(UDataTable* Master, FName NPCId, UDataTable*& OutIdentities)
{
	OutIdentities = nullptr;
	if (!IsValid(Master) || Master->GetRowStruct() != FNPCMasterRow::StaticStruct()) return nullptr;
	const auto* Row = Master->FindRow<FNPCMasterRow>(NPCId, TEXT("Spawner"), false);
	if (!Row || Row->IdentityRowId.IsNone()) return nullptr;

	// The importer rewrites IdentityTable to the sibling DT_NPCIdentities on each slot commit.
	OutIdentities = Row->IdentityTable.LoadSynchronous();
	if (!IsValid(OutIdentities) || OutIdentities->GetRowStruct() != FNPCIdentityRow::StaticStruct()) return nullptr;
	return OutIdentities->FindRow<FNPCIdentityRow>(Row->IdentityRowId, TEXT("Spawner"), false);
}

UDataTable* FTownDatabase::ImportGolden(TArray<TObjectPtr<UDataTable>>& Tables, FString& Error)
{
	const FString Dir = FPaths::ProjectDir() / TEXT("Tools/EcoForge_Pipeline/output/town_golden");
	const TMap<FString, UScriptStruct*> Types = {
		{TEXT("DT_NPCMaster"), FNPCMasterRow::StaticStruct()}, {TEXT("DT_NPCIdentities"), FNPCIdentityRow::StaticStruct()},
		{TEXT("DT_NPCSchedules"), FNPCScheduleRow::StaticStruct()}, {TEXT("DT_NPCReactions"), FNPCReactionRow::StaticStruct()}
	};
	TMap<FString, UDataTable*> Imported;
	for (const auto& Pair : Types)
	{
		FString Json;
		if (!FFileHelper::LoadFileToString(Json, *(Dir / (Pair.Key + TEXT(".json")))))
		{
			Error = TEXT("无法读取黄金表 / ") + Pair.Key;
			return nullptr;
		}
		UDataTable* Table = NewObject<UDataTable>(GetTransientPackage(), NAME_None, RF_Transient);
		Tables.Add(Table);
		Imported.Add(Pair.Key, Table);
		Table->RowStruct = Pair.Value;
		// Normalize legacy golden fixtures in memory before strict import.
		if (Pair.Value == FNPCIdentityRow::StaticStruct() || Pair.Value==FNPCScheduleRow::StaticStruct() || Pair.Value==FNPCReactionRow::StaticStruct())
		{
			TArray<TSharedPtr<FJsonValue>> Rows;
			if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Rows))
			{
				const TCHAR* Field = Pair.Value==FNPCIdentityRow::StaticStruct() ? TEXT("VisualPreset") : TEXT("TargetBinding");
				for (auto& Value : Rows)
				{
					const auto& Row = Value->AsObject();
					if (!Row) continue;
					if (Pair.Value == FNPCIdentityRow::StaticStruct())
					{
						Row->RemoveField(TEXT("SpawnObjectTag"));
						for (const auto& Item : Row->GetArrayField(TEXT("GrantedAbilities")))
						{
							auto Grant = Item->AsObject();
							if (Grant->HasField(TEXT("TagName")))
							{
								auto Tag = MakeShared<FJsonObject>();
								Tag->SetStringField(TEXT("TagName"),Grant->GetStringField(TEXT("TagName")));
								Grant->RemoveField(TEXT("TagName"));
								Grant->SetObjectField(TEXT("AbilityTag"), Tag);
							}
							if (!Grant->HasField(TEXT("Parameters"))) Grant->SetArrayField(TEXT("Parameters"),{});
						}
					}
					if (!Row->HasField(Field)) Row->SetStringField(Field,TEXT("None"));
					if (Pair.Value != FNPCIdentityRow::StaticStruct() && !Row->HasField(TEXT("TargetScope")))
						Row->SetStringField(TEXT("TargetScope"),TEXT("Inherit"));
					if (Pair.Value == FNPCReactionRow::StaticStruct())
					{
						if (!Row->HasField(TEXT("ExtraCondition"))) Row->SetStringField(TEXT("ExtraCondition"),TEXT("Always"));
						if (!Row->HasField(TEXT("ExtraValue"))) Row->SetStringField(TEXT("ExtraValue"),TEXT("None"));
					}
					if (Pair.Value == FNPCScheduleRow::StaticStruct())
					{
						const TArray<TSharedPtr<FJsonValue>>* Choices = nullptr;
						if (Row->TryGetArrayField(TEXT("Alternatives"), Choices))
							for (auto& V : *Choices)
								if (auto Alt = V->AsObject(); Alt && !Alt->HasField(TEXT("TargetScope")))
									Alt->SetStringField(TEXT("TargetScope"),TEXT("Inherit"));
						if (!Row->HasField(TEXT("Weight"))) Row->SetNumberField(TEXT("Weight"),1);
						if (!Row->HasField(TEXT("Alternatives"))) Row->SetArrayField(TEXT("Alternatives"),{});
						if (!Row->HasField(TEXT("bContinuesPreviousDay"))) Row->SetBoolField(TEXT("bContinuesPreviousDay"),false);
						if (!Row->HasField(TEXT("bOncePerSlot"))) Row->SetBoolField(TEXT("bOncePerSlot"),false);
						if (!Row->HasField(TEXT("bStartNextOnSuccess"))) Row->SetBoolField(TEXT("bStartNextOnSuccess"),false);
					}
				}
				Json.Reset();
				FJsonSerializer::Serialize(Rows, TJsonWriterFactory<>::Create(&Json));
			}
		}
		const TArray<FString> Issues = Table->CreateTableFromJSONString(Json);
		if (!Issues.IsEmpty())
		{
			Error = Pair.Key + TEXT(" / ") + FString::Join(Issues, TEXT(" | "));
			return nullptr;
		}
	}
	UDataTable* Master = Imported.FindChecked(TEXT("DT_NPCMaster"));
	for (FName Id : Master->GetRowNames())
	{
		auto* Row = Master->FindRow<FNPCMasterRow>(Id, TEXT("TownGolden"));
		if (!Row) return nullptr;
		for (auto* Ref : { &Row->IdentityTable, &Row->BaseScheduleTable, &Row->ReactionLibraryTable })
		{
			UDataTable* Linked = Imported.FindRef(Ref->GetAssetName());
			if (!Linked || Ref->ToString() != TEXT("/Game/EcoForge/DataTown/SlotA/") + Ref->GetAssetName() + TEXT(".") + Ref->GetAssetName())
			{
				Error = TEXT("无效黄金表路径 / ") + Ref->ToString();
				return nullptr;
			}
			*Ref = Linked;
		}
	}
	return Master;
}
#endif
