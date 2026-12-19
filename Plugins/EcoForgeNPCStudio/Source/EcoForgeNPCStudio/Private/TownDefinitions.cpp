#include "TownDefinitions.h"
#include "TownScopeOptions.h"
#include "Engine/DataTable.h"
#include "DataTableUtils.h"
#include "UObject/SavePackage.h"
#include "UObject/ObjectSaveContext.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "HAL/FileManager.h"
#include "Town/TownTypes.h"
#include "Town/TownProgram.h"
#include "Json.h"

namespace TownDefinitions
{
static const FString Root=TEXT("/Game/EcoForge/DataTown/Definitions/");
static FDelegateHandle Handle;

UDataTable* Load(const FString& Name)
{
	return LoadObject<UDataTable>(nullptr,*(Root+Name+TEXT(".")+Name));
}

bool Save(UDataTable* Table)
{
	auto* Package=Table->GetOutermost();
	if (!Package->GetName().StartsWith(Root)) return false;
	const FString File=FPackageName::LongPackageNameToFilename(Package->GetName(),FPackageName::GetAssetPackageExtension());
	FSavePackageArgs Args;
	Args.TopLevelFlags=RF_Standalone|RF_Public;
	return UPackage::SavePackage(Package,Table,*File,Args);
}

static bool Export(UDataTable* Table)
{
	if (!Table || Table->GetRowMap().IsEmpty()) return false;
	const FString File=FPaths::ProjectDir()/TEXT("Tools/EcoForge_Pipeline/definitions")/(Table->GetName()+TEXT(".json"));
	FString Old,Json;
	// UE may emit class-qualified paths depending on which assets are already loaded.
	TArray<TSharedPtr<FJsonValue>> Rows;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Table->GetTableAsJSON(EDataTableExportFlags::UseJsonObjectsForStructs)),Rows)) return false;
	for (auto& Value : Rows)
	{
		const auto& Row=Value->AsObject();
		const FName Name(*Row->GetStringField(TEXT("Name")));
		if (Table->RowStruct==FNPCVisualRow::StaticStruct())
		{
			const auto* Spec=Table->FindRow<FNPCVisualRow>(Name,TEXT("Studio"));
			Row->SetStringField(TEXT("Mesh"),Spec->Mesh.ToSoftObjectPath().ToString());
			Row->SetStringField(TEXT("AnimBlueprint"),Spec->AnimBlueprint.IsNull()?TEXT("None"):Spec->AnimBlueprint.ToSoftObjectPath().ToString());
			Row->SetField(TEXT("Scale"),MakeShared<FJsonValueNumberString>(FString::SanitizeFloat(Spec->Scale)));
		}
		if (Table->RowStruct==FNPCAbilityDefinitionRow::StaticStruct())
		{
			const auto* Def=Table->FindRow<FNPCAbilityDefinitionRow>(Name,TEXT("Studio"));
			Row->SetStringField(TEXT("DefaultTargetScope"),TownScopeOptions::Key(Def->DefaultTargetScope));
			Row->SetStringField(TEXT("AbilityClass"),Def->AbilityClass?Def->AbilityClass->GetPathName():TEXT(""));
		}
	}
	if (!FJsonSerializer::Serialize(Rows,TJsonWriterFactory<>::Create(&Json))) return false;
	if (FFileHelper::LoadFileToString(Old,*File) && Old==Json) return true;
	const FString Temp=File+TEXT(".")+FGuid::NewGuid().ToString()+TEXT(".tmp");
	if (FFileHelper::SaveStringToFile(Json,*Temp,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) &&
		IFileManager::Get().Move(*File,*Temp,true,false)) return true;
	IFileManager::Get().Delete(*Temp);
	return false;
}

bool Sync(FString& Error)
{
	for (const TCHAR* Name : {TEXT("DT_StateDefinitions"),TEXT("DT_AbilityDefinitions"),TEXT("DT_NPCVisuals"),TEXT("DT_NPCAnimationSets")})
	{
		UDataTable* Table=Load(Name);
		if (!Table || Table->GetOutermost()->IsDirty() || !Export(Table))
		{
			Error=FString(Name)+TEXT(" 缺失、未保存或导出失败。请先保存定义表。");
			return false;
		}
	}
	return true;
}

void Start()
{
	Handle=UPackage::PackageSavedWithContextEvent.AddLambda([](const FString&,UPackage* Package,FObjectPostSaveContext Context){
		if (!Package || !Package->GetName().StartsWith(Root) || Context.IsCooking() || Context.IsProceduralSave() ||
			(Context.GetSaveFlags() & SAVE_FromAutosave)) return;
		const FString Name=FPackageName::GetShortName(Package);
		if (Name!="DT_StateDefinitions" && Name!="DT_AbilityDefinitions" && Name!="DT_NPCVisuals" && Name!="DT_NPCAnimationSets") return;
		if (!Export(FindObject<UDataTable>(Package,*Name))) UE_LOG(LogTemp,Warning,TEXT("Definition export failed: %s"),*Name);
	});
}
void Stop() { UPackage::PackageSavedWithContextEvent.Remove(Handle); }
}
