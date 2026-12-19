#include "TownScenery.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "NavigationSystem.h"
#include "Editor/UnrealEdTypes.h"
#include "Engine/BookMark.h"
#include "GameFramework/WorldSettings.h"
#include "AI/NavigationSystemBase.h"
#include "Materials/MaterialInterface.h"

bool UTownScenery::SetViewBookmark(AActor* Camera, int32 Index)
{
	UWorld* World = IsValid(Camera) ? Camera->GetWorld() : nullptr;
	if (!World || World->WorldType != EWorldType::Editor || Index < 0) return false;
	auto* Mark = Cast<UBookMark>(World->GetWorldSettings()->GetOrAddBookmark(Index,false));
	if (!Mark) return false;
	Mark->Modify();
	Mark->Location = Camera->GetActorLocation();
	Mark->Rotation = Camera->GetActorRotation();
	if (Index == 1 && World->EditorViews.IsValidIndex(ELevelViewportType::LVT_Perspective))
	{
		auto& Initial = World->EditorViews[ELevelViewportType::LVT_Perspective];
		Initial.CamPosition = Mark->Location;
		Initial.CamRotation = Mark->Rotation;
	}
	return true;
}

// Blank worlds created by Python commandlets have no initial navigation system.
bool UTownScenery::BuildPaths(UWorld* World)
{
	if (!World || World->WorldType != EWorldType::Editor) return false;
	if (!World->GetNavigationSystem())
		FNavigationSystem::AddNavigationSystemToWorld(*World, FNavigationSystemRunMode::EditorMode);
	auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
	if (!Nav) return false;
	Nav->Build();
	return Nav->GetDefaultNavDataInstance(FNavigationSystem::DontCreate) != nullptr;
}

AActor* UTownScenery::CreateGroup(UWorld* World, const FString& Label, FName Folder, FVector Pivot)
{
	if (!World || World->WorldType != EWorldType::Editor) return nullptr;
	FActorSpawnParameters Params;
	Params.ObjectFlags |= RF_Transactional;
	AActor* Host = World->SpawnActor<AActor>(Params);
	if (!Host) return nullptr;
	auto* Root = NewObject<USceneComponent>(Host,TEXT("Root"),RF_Transactional);
	Host->AddInstanceComponent(Root);
	Root->SetMobility(EComponentMobility::Static);
	Host->SetRootComponent(Root);
	Root->SetWorldLocation(Pivot);
	Root->RegisterComponent();
	Host->SetActorLabel(Label);
	Host->SetFolderPath(Folder);
	return Host;
}

bool UTownScenery::AddPieces(AActor* Group, UStaticMesh* Mesh, UMaterialInterface* Material,
	const TArray<FTransform>& Pieces, bool bSolid, bool bShadow)
{
	if (!IsValid(Group) || !Group->GetWorld() || Group->GetWorld()->WorldType != EWorldType::Editor ||
		!Group->GetRootComponent() || !Mesh || !Material || Pieces.IsEmpty()) return false;
	auto* Part = NewObject<UInstancedStaticMeshComponent>(Group, NAME_None, RF_Transactional);
	Group->AddInstanceComponent(Part);
	Part->SetupAttachment(Group->GetRootComponent());
	Part->SetMobility(EComponentMobility::Static);
	Part->SetStaticMesh(Mesh);
	Part->SetMaterial(0,Material);
	Part->SetCollisionProfileName(bSolid ? TEXT("BlockAll") : TEXT("NoCollision"));
	Part->SetGenerateOverlapEvents(false);
	Part->SetCanEverAffectNavigation(bSolid);
	Part->SetCastShadow(bShadow);
	TArray<FTransform> Local;
	Local.Reserve(Pieces.Num());
	for (const auto& Piece : Pieces) Local.Add(Piece.GetRelativeTransform(Group->GetActorTransform()));
	Part->AddInstances(Local,false,false,false);
	Part->RegisterComponent();
	Part->UpdateBounds();
	Group->MarkPackageDirty();
	return Part->GetInstanceCount() == Pieces.Num();
}
