#include "TownCatalogBuilder.h"
#include "Town/TownObjectCatalog.h"
#include "Town/TownWorldObject.h"
#include "Town/TownTags.h"
#include "Town/TownArea.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Editor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "UObject/SavePackage.h"
#include "UObject/ObjectSaveContext.h"
#include "Misc/PackageName.h"
#include "Containers/Ticker.h"

#include "Engine/LevelStreaming.h"
#include "Misc/CommandLine.h"

namespace
{
	FDelegateHandle PackageSaved;
	FTSTicker::FDelegateHandle Pending;
	TSet<TWeakObjectPtr<ULevel>> SavedLevels;
	bool bBuilding=false;

	template<typename T>
	bool SameRows(const TArray<T>& A,const TArray<T>& B)
	{
		if (A.Num()!=B.Num()) return false;
		for (int32 I=0;I<A.Num();++I)
			if (!T::StaticStruct()->CompareScriptStruct(&A[I],&B[I],0)) return false;
		return true;
	}

	bool IsSaved(const ULevel& Level)
	{
		if (Level.GetOutermost()->IsDirty()) return false;
		if (Level.IsUsingExternalActors())
			for (const auto& Ref : Level.Actors)
				if (const auto* A=Ref.Get(); IsValid(A) && (A->IsA<ATownArea>() || A->IsA<ATownWorldObject>()) &&
					A->GetPackage()->IsDirty()) return false;
		return true;
	}

	bool ExportLevel(UWorld& World,ULevel& Level)
	{
		const FName Map=Level.GetOutermost()->GetFName();
		const FString Name=UTownObjectCatalog::PackageName(Map);
		if (Name.IsEmpty()) return false;
		if (!IsSaved(Level))
		{
			UE_LOG(LogTemp,Warning,TEXT("Town · %s 仍有未保存的改动，保留该层原索引"),*Map.ToString());
			return false;
		}
		auto Part=UTownObjectCatalog::CaptureLevel(World,Level);
		TSet<FGuid> Seen;
		auto Check=[&](FGuid Id,const FString& Label)
		{
			if (!Id.IsValid() || Seen.Contains(Id))
			{
				UE_LOG(LogTemp,Error,TEXT("Town · ID 缺失或重复，保留旧索引 %s %s %s"),*Map.ToString(),*Label,*Id.ToString());
				return false;
			}
			Seen.Add(Id);
			return true;
		};
		for (const auto& Row : Part.Records) if (!Check(Row.Id,Row.Label)) return false;
		for (const auto& A : Part.Layout.Areas) if (!Check(A.PlaceId,A.PlaceName)) return false;

		auto* Asset=UTownObjectCatalog::LoadLevel(Map);
		const bool bNew=!Asset;
		if (bNew && FPackageName::DoesPackageExist(Name))
		{
			UE_LOG(LogTemp,Error,TEXT("Town · 无法读取索引，跳过写入 %s"),*Name);
			return false;
		}
		// Maps without town data need no placeholder. A formerly populated map must explicitly clear its rows.
		if (bNew && Seen.IsEmpty()) return true;
		const FString Stamp=Level.IsUsingExternalActors() ? FString() : UTownObjectCatalog::MapStamp(Map);
		if (Asset && Asset->Version==UTownObjectCatalog::CurrentVersion && Asset->SourceLevel==Map &&
			Asset->SourceStamp==Stamp && SameRows(Part.Records,Asset->Records) && SameRows(Part.Layout.Areas,Asset->Areas)) return true;
		if (bNew)
		{
			Asset=NewObject<UTownObjectCatalog>(CreatePackage(*Name),FName(*FPackageName::GetShortName(Name)),RF_Standalone|RF_Public);
		}
		const int32 PreviousVersion=Asset->Version;
		const FName PreviousSource=Asset->SourceLevel;
		const FString PreviousStamp=Asset->SourceStamp;
		Swap(Part.Records,Asset->Records);
		Swap(Part.Layout.Areas,Asset->Areas);
		Asset->SourceLevel=Map;
		Asset->Version=UTownObjectCatalog::CurrentVersion;
		Asset->SourceStamp=Stamp;
		const FString File=FPackageName::LongPackageNameToFilename(Name,FPackageName::GetAssetPackageExtension());
		FSavePackageArgs Args;
		Args.TopLevelFlags=RF_Standalone|RF_Public;
		if (!UPackage::SavePackage(Asset->GetOutermost(),Asset,*File,Args))
		{
			Swap(Part.Records,Asset->Records);
			Swap(Part.Layout.Areas,Asset->Areas);
			Asset->Version=PreviousVersion;
			Asset->SourceLevel=PreviousSource;
			Asset->SourceStamp=PreviousStamp;
			if (bNew)
			{
				Asset->ClearFlags(RF_Standalone|RF_Public);
				Asset->MarkAsGarbage();
			}
			UE_LOG(LogTemp,Error,TEXT("Town · 保存场所和交互物索引失败 %s"),*File);
			return false;
		}
		if (bNew) FAssetRegistryModule::AssetCreated(Asset);
		UE_LOG(LogTemp,Display,TEXT("Town level catalog: %d objects, %d areas in %s"),Asset->Records.Num(),Asset->Areas.Num(),*Name);
		return true;
	}

	TArray<ULevel*> AuthoringLevels(UWorld& World)
	{
		TArray<ULevel*> Levels;
		if (World.PersistentLevel) Levels.Add(World.PersistentLevel);
		for (auto* Stream : World.GetStreamingLevels())
			if (Stream && Stream->GetLoadedLevel()) Levels.AddUnique(Stream->GetLoadedLevel());
		return Levels;
	}

	ULevel* SourceLevel(UWorld& World,UPackage& Package)
	{
		const bool bMap=Package.ContainsMap();
		const FString Path=Package.GetName();
		if (!bMap && !Path.Contains(TEXT("/__ExternalActors__/"))) return nullptr;
		for (auto* Level : AuthoringLevels(World))
		{
			if (Level->GetOutermost()==&Package) return Level;
			if (!bMap && Level->IsUsingExternalActors())
				for (const auto& Root : ULevel::GetExternalActorsPaths(Level->GetOutermost()->GetName()))
					if (Path.StartsWith(Root+TEXT("/"))) return Level;
		}
		return nullptr;
	}

	bool FlushSavedLevels(float)
	{
		Pending.Reset();
		auto Batch=MoveTemp(SavedLevels);
		auto* World=GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (!World || World->bIsTearingDown || World->WorldType!=EWorldType::Editor || bBuilding) return false;
		TGuardValue<bool> Guard(bBuilding,true);
		for (auto* Level : AuthoringLevels(*World))
			if (Batch.Contains(Level)) ExportLevel(*World,*Level);
		return false;
	}
}

bool UTownCatalogBuilder::RebuildObjectCatalog()
{
	// Explicit backfill only. Leave absent sublevels untouched even if the persistent map is open.
	UWorld* World=GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!World || World->WorldType!=EWorldType::Editor || World->bIsTearingDown || bBuilding) return false;
	TGuardValue<bool> Guard(bBuilding,true);
	bool bSuccess=true;
	for (auto* Level : AuthoringLevels(*World)) bSuccess &= ExportLevel(*World,*Level);
	return bSuccess;
}

void UTownCatalogBuilder::Start()
{
	if (FParse::Param(FCommandLine::Get(),TEXT("NoTownCatalogAutoBuild"))) return;
	// Save All may save many maps and external actors before the next editor tick.
	PackageSaved=UPackage::PackageSavedWithContextEvent.AddLambda([](const FString&,UPackage* Package,FObjectPostSaveContext Context){
		if (!GEditor || bBuilding || !Package || Context.IsCooking() || !Context.SaveSucceeded() ||
			Context.IsProceduralSave() || (Context.GetSaveFlags() & SAVE_FromAutosave)) return;
		auto* World=GEditor->GetEditorWorldContext().World();
		if (!World || World->WorldType!=EWorldType::Editor) return;
		auto* Level=SourceLevel(*World,*Package);
		if (!Level) return;
		SavedLevels.Add(Level);
		if (!Pending.IsValid()) Pending=FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&FlushSavedLevels));
	});
}

void UTownCatalogBuilder::Stop()
{
	UPackage::PackageSavedWithContextEvent.Remove(PackageSaved);
	FTSTicker::GetCoreTicker().RemoveTicker(Pending);
	Pending.Reset();
	SavedLevels.Reset();
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"
#include "Town/TownEventBox.h"
#include "Town/TownNPCCharacter.h"
#include "Town/TownWorldSubsystem.h"
#include "Town/NPCBehaviorScheduler.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownShowcasePlacesTest, "EcoForge.Studio.ShowcasePlacesPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTownShowcasePlacesTest::RunTest(const FString&)
{
	if (AutomationCommon::GetAnyGameWorld()) return false;
	ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/EcoForge/Maps/L_EcoForge_Showcase")));
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Start=FPlatformTime::Seconds()](){
		auto* World = AutomationCommon::GetAnyGameWorld();
		auto* Town = World ? World->GetSubsystem<UTownWorldSubsystem>() : nullptr;
		if (!Town || Town->GetNPCs().IsEmpty())
		{
			if (FPlatformTime::Seconds()-Start < 60.) return false;
			AddError(TEXT("Timed out waiting for showcase NPCs"));
			return true;
		}
		// Check the saved map as a player sees it, without repairing it in PIE.
		for (const FName TagName : { FName(TEXT("Area.Town")), FName(TEXT("Area.Town.Tavern")), FName(TEXT("Area.Town.Smithy")) })
		{
			const FGameplayTag Tag = FGameplayTag::RequestGameplayTag(TagName);
			int32 Count = 0;
			for (TActorIterator<ATownArea> It(World); It; ++It)
			{
				if (!It->AreaTags.HasTagExact(Tag)) continue;
				++Count;
				TestTrue(FString::Printf(TEXT("%s has events enabled"), *TagName.ToString()), It->HasEvents());
			}
			TestEqual(FString::Printf(TEXT("One %s in showcase"), *TagName.ToString()), Count, 1);
		}
		auto* Box = Town->GMBox();
		if (!TestNotNull(TEXT("PIE event source"),Box)) return true;
		bool bKeeper = false, bApprentice = false;
		for (const auto& Ref : Town->GetNPCs())
		{
			if (!Ref.IsValid()) continue;
			const auto* Owner=Ref->Scheduler->GetEventBox();
			TestTrue(TEXT("Spawner resolves showcase town"), Owner && Owner->RootBox()==Box);
			if (Ref->NPCId == "100006")
			{
				bKeeper = true;
				TestEqual(TEXT("All four tavern seats are local"),Town->FindObjects(TownTags::Interact_TavernSeat,
					{},Ref.Get(),ETownTargetScope::HomePlace).Num(),4);
				TestEqual(TEXT("Door within tavern bounds"),Town->FindObjects(TownTags::Interact_TavernDoor,
					{},Ref.Get(),ETownTargetScope::HomePlace).Num(),1);
			}
			if (Ref->NPCId == "100002")
			{
				bApprentice = true;
				TestEqual(TEXT("Apprentice works at smithy"),Town->FindObjects(TownTags::Interact_Forge,
					{},Ref.Get(),ETownTargetScope::HomePlace).Num(),1);
			}
		}
		TestTrue(TEXT("Both workplaces checked"), bKeeper && bApprentice);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	return true;
}
#endif
