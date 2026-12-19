#include "NPCVisualCatalog.h"
#include "TownDefinitions.h"
#include "Town/TownVisualClips.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimData/IAnimationDataController.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Animation/Skeleton.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/SkeletalMesh.h"
#include "Misc/PackageName.h"
#include "Misc/AutomationTest.h"
#include "UObject/SavePackage.h"

namespace
{
const FString Characters = TEXT("/Game/EcoForge/Models/Characters");
const FString Shared = Characters / TEXT("SharedAnimations");

UDataTable* AnimationSets(FString& Error)
{
	auto* Table=TownDefinitions::Load(TEXT("DT_NPCAnimationSets"));
	if (Table && Table->GetRowStruct()==FNPCAnimationSetRow::StaticStruct()) return Table;
	Error=TEXT("动画集表缺失或类型错误");
	return nullptr;
}

// Bake to the actual character rest pose once. Even the stock Large mannequin
// uses a different head offset from the three Large playable meshes.
bool BakeClip(const FString& SourcePath, const FString& OutputPath, USkeleton* Target)
{
	const FSoftObjectPath Output(OutputPath);
	const FString PackageName = Output.GetLongPackageName();
	if (!PackageName.StartsWith(Shared/TEXT("Rig_Large/Rig_Large_Town/"))) return false;
	if (FPackageName::DoesPackageExist(PackageName))
	{
		const auto* Existing = LoadObject<UAnimSequence>(nullptr,*OutputPath);
		return Existing && Existing->GetSkeleton()==Target;
	}
	auto* Source = LoadObject<UAnimSequence>(nullptr, *SourcePath);
	if (!Source || !Source->GetSkeleton() || !Source->GetDataModel()) return false;
	const auto& From = Source->GetSkeleton()->GetReferenceSkeleton();
	const auto& To = Target->GetReferenceSkeleton();
	const auto* Model = Source->GetDataModel();
	TArray<FName> Names;
	Model->GetBoneTrackNames(Names);
	if (Names.IsEmpty() || Model->GetNumberOfFrames() < 1) return false;
	for (FName Name : Names)
		if (From.FindBoneIndex(Name)==INDEX_NONE || To.FindBoneIndex(Name)==INDEX_NONE)
		{
			UE_LOG(LogTemp, Error, TEXT("Retarget missing bone %s in %s"),*Name.ToString(),*SourcePath);
			return false;
		}

	UPackage* Package = CreatePackage(*PackageName);
	auto* Clip = NewObject<UAnimSequence>(Package, *Output.GetAssetName(), RF_Public | RF_Standalone);
	Clip->SetSkeleton(Target);
	auto& Controller = Clip->GetController();
	Controller.InitializeModel();
	{
		IAnimationDataController::FScopedBracket Bracket(Controller, FText::FromString(TEXT("Adapt Town animation")), false);
		Controller.SetFrameRate(Model->GetFrameRate(),false);
		Controller.SetNumberOfFrames(Model->GetNumberOfFrames(),false);
		for (FName Name : Names)
		{
			const auto& A = From.GetRefBonePose()[From.FindBoneIndex(Name)];
			const auto& B = To.GetRefBonePose()[To.FindBoneIndex(Name)];
			const double Length = A.GetTranslation().Size();
			const double Ratio = Length > .01 ? B.GetTranslation().Size()/Length : 1.;
			TArray<FTransform> Keys;
			Model->GetBoneTrackTransforms(Name,Keys);
			TArray<FVector> Positions, Scales;
			TArray<FQuat> Rotations;
			for (const auto& Key : Keys)
			{
				Positions.Add(B.GetTranslation() + (Key.GetTranslation()-A.GetTranslation())*Ratio);
				Rotations.Add((B.GetRotation()*A.GetRotation().Inverse()*Key.GetRotation()).GetNormalized());
				Scales.Add(B.GetScale3D()*Key.GetScale3D()*FTransform::GetSafeScaleReciprocal(A.GetScale3D()));
			}
			if (Keys.IsEmpty() || !Controller.AddBoneCurve(Name,false) ||
				!Controller.SetBoneTrackKeys(Name,Positions,Rotations,Scales,false)) return false;
		}
		Controller.NotifyPopulated();
	}
	FAssetRegistryModule::AssetCreated(Clip);
	Clip->MarkPackageDirty();
	FSavePackageArgs Args;
	Args.TopLevelFlags = RF_Public | RF_Standalone;
	const FString File = FPackageName::LongPackageNameToFilename(PackageName,FPackageName::GetAssetPackageExtension());
	return UPackage::SavePackage(Package,Clip,*File,Args);
}
}

bool UNPCVisualCatalog::PrepareLargeAnimations()
{
	FString Error;
	auto* Sets = AnimationSets(Error);
	if (!Sets) return false;
	const auto* Medium = Sets->FindRow<FNPCAnimationSetRow>(TEXT("Medium"),TEXT("Town"));
	const auto* Large = Sets->FindRow<FNPCAnimationSetRow>(TEXT("Large"),TEXT("Town"));
	if (!Large || !Medium) return false;
	auto* Target=LoadObject<USkeleton>(nullptr,*(Characters/TEXT("Barbarian_Large/Barbarian_Large_Skeleton.Barbarian_Large_Skeleton")));
	if (!Target) return false;
	const FString Base = Shared/TEXT("Rig_Large");
	return BakeClip(Base/TEXT("Rig_Large_General/Idle_A.Idle_A"),Large->Idle,Target) &&
		BakeClip(Base/TEXT("Rig_Large_MovementBasic/Walking_A.Walking_A"),Large->Walk,Target) &&
		BakeClip(Base/TEXT("Rig_Large_MovementBasic/Running_A.Running_A"),Large->Run,Target) &&
		BakeClip(Base/TEXT("Rig_Large_CombatMelee/Melee_1H_Slash.Melee_1H_Slash"),Large->Action,Target) &&
		BakeClip(Medium->Work,Large->Work,Target) &&
		BakeClip(Medium->Interact,Large->Interact,Target) &&
		BakeClip(Medium->Sit,Large->Sit,Target) && BakeClip(Medium->Sleep,Large->Sleep,Target);
}

FString UNPCVisualCatalog::SyncVisuals()
{
	FString Report;
	TMap<FString,FString> Available, Pending;
	if (!Discover(Available,Pending,Report)) return TEXT("ERROR: ")+Report;
	return Report;
}

static bool DiscoverInto(UDataTable* Native, TMap<FString,FString>& Available, TMap<FString,FString>& Pending, FString& Status)
{
	if (!Native || Native->GetRowStruct()!=FNPCVisualRow::StaticStruct() || Native->GetRowMap().IsEmpty())
	{
		Status=TEXT("外观表缺失或类型不正确"); return false;
	}
	TSet<FName> Names, Paths;
	TMap<FName,FNPCVisualRow> NewRows;
	for (FName Key : Native->GetRowNames())
	{
		const auto* Spec=Native->FindRow<FNPCVisualRow>(Key,TEXT("Studio"));
		if (Key.IsNone() || Spec->Mesh.IsNull())
		{
			Status=TEXT("外观表有无效行或空模型"); return false;
		}
		const FString Path=Spec->Mesh.ToSoftObjectPath().ToString();
		Names.Add(Key);
		Paths.Add(FName(*Path));
		Available.Add(Key.ToString(),Path);
	}
	auto& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
	TArray<FAssetData> Assets;
	Registry.GetAssetsByPath(FName(*Characters),Assets,true);
	Assets.Sort([](const FAssetData& A,const FAssetData& B){return A.PackageName.LexicalLess(B.PackageName);});
	UDataTable* Sets = nullptr;
	const int32 Before = Native->GetRowMap().Num();
	for (const FAssetData& Asset : Assets)
	{
		const FString Path = Asset.GetSoftObjectPath().ToString();
		if (Asset.AssetClassPath != USkeletalMesh::StaticClass()->GetClassPathName() ||
			Path.StartsWith(Shared+TEXT("/")) || Paths.Contains(FName(*Path))) continue;
		if (!Sets)
		{
			Sets = AnimationSets(Status);
			if (!Sets) return false;
		}
		USkeletalMesh* Mesh = Cast<USkeletalMesh>(Asset.GetAsset());
		FString Name = Asset.AssetName.ToString();
		// Interchange may suffix the mesh with 1 when the material has the same name.
		const FString Folder = FPaths::GetCleanFilename(Asset.PackagePath.ToString());
		if (Name==Folder+TEXT("1")) Name=Folder;
		if (Names.Contains(FName(*Name))) Name=Folder+TEXT("_")+Asset.AssetName.ToString();
		const FString Stem=Name;
		for (int32 I=2; Names.Contains(FName(*Name)); ++I) Name=Stem+TEXT("_")+FString::FromInt(I);
		Names.Add(FName(*Name));
		FString SetName, Reason;
		if (Mesh && Mesh->GetSkeleton())
		{
			for (FName Id : Sets->GetRowNames())
			{
				const auto* Set = Sets->FindRow<FNPCAnimationSetRow>(Id,TEXT("Town"));
				if (Id==TEXT("Local") && !FPackageName::DoesPackageExist(Asset.PackagePath.ToString()/Set->Idle)) continue;
				FTownVisualClips Clips;
				if (Clips.Load(Mesh,Set,Reason)) { SetName=Id.ToString(); break; }
			}
		}
		if (SetName.IsEmpty())
		{
			Pending.Add(Name,Path);
			UE_LOG(LogTemp,Warning,TEXT("[TownVisuals] Pending %s %s"),*Path,*Reason);
			continue;
		}
		const double Height = 2.*Mesh->GetBounds().BoxExtent.Z;
		const double Scale = FMath::Clamp(FMath::RoundToDouble(18000./FMath::Max(Height,1.))/100.,.1,3.);
		auto& Row=NewRows.Add(FName(*Name));
		Row.Mesh=Mesh;
		Row.Scale=Scale;
		Row.AnimationSet=FName(*SetName);
		Available.Add(Name,Path);
		Paths.Add(FName(*Path));
		UE_LOG(LogTemp,Display,TEXT("[TownVisuals] %s %s %.2f"),*Name,*SetName,Scale);
	}
	if (!NewRows.IsEmpty())
	{
		const bool Transient=Native->HasAnyFlags(RF_Transient);
		if (!Transient && (Native->GetOutermost()->IsDirty() || Native->GetRowMap().Num()!=Before))
		{
			Status=TEXT("请先保存外观表"); return false;
		}
		for (const auto& Pair : NewRows) Native->AddRow(Pair.Key,Pair.Value);
		if (!Transient)
		{
			Native->MarkPackageDirty();
			if (!TownDefinitions::Save(Native))
			{
				for (const auto& Pair : NewRows) Native->RemoveRow(Pair.Key);
				Native->GetOutermost()->SetDirtyFlag(false);
				Status=TEXT("外观表保存失败"); return false;
			}
			if (!TownDefinitions::Sync(Status)) return false;
		}
	}
	Status=FString::Printf(TEXT("可用外观 %d · 新增 %d · 待适配 %d"),Available.Num(),NewRows.Num(),Pending.Num());
	return true;
}

bool UNPCVisualCatalog::Discover(TMap<FString,FString>& Available, TMap<FString,FString>& Pending, FString& Status)
{
	if (!TownDefinitions::Sync(Status)) return false;
	auto* Native=TownDefinitions::Load(TEXT("DT_NPCVisuals"));
	return DiscoverInto(Native,Available,Pending,Status);
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNPCVisualDiscoveryTest,"EcoForge.Studio.VisualDiscovery",
	EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)

bool FNPCVisualDiscoveryTest::RunTest(const FString&)
{
	auto* Table=NewObject<UDataTable>(GetTransientPackage(),NAME_None,RF_Transient);
	Table->RowStruct=FNPCVisualRow::StaticStruct();
	FNPCVisualRow Manual;
	Manual.Mesh=TSoftObjectPtr<USkeletalMesh>(FSoftObjectPath(TEXT("/Game/EcoForge/Models/Characters/Barbarian/Barbarian.Barbarian")));
	Manual.Scale=.731f;
	Manual.AnimationSet=TEXT("Local");
	Table->AddRow(TEXT("Manual"),Manual);
	TMap<FString,FString> Found, Pending;
	FString Status;
	TestTrue(TEXT("Scan native table"), DiscoverInto(Table,Found,Pending,Status));
	AddInfo(Status);
	TestTrue(TEXT("Keep mapping"),Found.Contains(TEXT("Manual")) && !Found.Contains(TEXT("Barbarian")));
	for (const auto& Pair : TMap<FName,FName>{{"Skeleton_Mage","Local"},{"BlackKnight","Large"},{"Farmer_A","Medium"}})
	{
		const auto* Row=Table->FindRow<FNPCVisualRow>(Pair.Key,TEXT("Test"));
		TestTrue(Pair.Key.ToString(),Row && Row->AnimationSet==Pair.Value);
	}
	for (const auto& Pair : Found) TestFalse(TEXT("Exclude animation packs"),Pair.Value.Contains(TEXT("/SharedAnimations/")));
	TestEqual(TEXT("Keep scale"),Table->FindRow<FNPCVisualRow>(TEXT("Manual"),TEXT("Test"))->Scale,.731f);
	const auto First=Table->GetTableAsJSON();
	Found.Reset();
	Pending.Reset();
	TestTrue(TEXT("Reload"),DiscoverInto(Table,Found,Pending,Status));
	TestTrue(TEXT("No change on second scan"),First==Table->GetTableAsJSON());
	return true;
}
#endif
