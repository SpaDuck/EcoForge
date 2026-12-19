#include "TownNPCSpawner.h"
#include "TownNPCCharacter.h"
#include "TownEventBox.h"
#include "TownWorldObject.h"
#include "TownWorldSubsystem.h"
#include "EcoForgeGameMode.h"
#include "NPCBehaviorScheduler.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "NavigationSystem.h"
#include "Misc/PackageName.h"
#if WITH_EDITOR
#include "TownDatabase.h"
#include "TownTags.h"
#include "Ecology/EcoUiStyle.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Components/ArrowComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "EngineUtils.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerStart.h"
#include "GameFramework/WorldSettings.h"
#include "LevelEditorViewport.h"
#include "Misc/App.h"
#include "RHIGlobals.h"
#include "UObject/UnrealType.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

namespace
{
	bool CanDrawSpawnerLabel(const UWorld* World)
	{
		return !IsRunningCommandlet() && FApp::CanEverRender() && !GUsingNullRHI && FSlateApplication::IsInitialized() && World &&
			World->WorldType == EWorldType::Editor && !World->bIsTearingDown;
	}

	TSharedRef<SWidget> FitSpawnerLine(const TSharedRef<STextBlock>& Line)
	{
		return SNew(SScaleBox)
			.Stretch(EStretch::ScaleToFit).StretchDirection(EStretchDirection::DownOnly)
			.HAlign(HAlign_Center).VAlign(VAlign_Center)
			[ Line ];
	}

	UDataTable* EditorTownMaster(const UWorld& World)
	{
		const auto* Settings = World.GetWorldSettings(false, false);
		UClass* ModeClass = Settings ? Settings->DefaultGameMode.Get() : nullptr;
		if (!ModeClass || !ModeClass->IsChildOf(AEcoForgeGameMode::StaticClass()))
		{
			ModeClass = LoadClass<AEcoForgeGameMode>(nullptr,
				TEXT("/Game/EcoForge/Blueprints/BP_EcoForgeGameMode.BP_EcoForgeGameMode_C"));
		}
		if (!ModeClass) return nullptr;
		const auto& Ref = ModeClass->GetDefaultObject<AEcoForgeGameMode>()->ActiveTownMasterTable;
		if (Ref.IsNull()) return nullptr;
		return Ref.IsValid() || FPackageName::DoesPackageExist(Ref.ToSoftObjectPath().GetLongPackageName())
			? Ref.LoadSynchronous() : nullptr;
	}
}
#endif

ATownNPCSpawner::ATownNPCSpawner()
{
	PrimaryActorTick.bCanEverTick = false;
	SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("Root")));
#if WITH_EDITOR
	auto ConfigureMarker = [this](UPrimitiveComponent& Marker)
	{
		Marker.SetupAttachment(GetRootComponent());
		Marker.SetHiddenInGame(true);
		Marker.SetCollisionProfileName(TEXT("NoCollision"));
		Marker.SetGenerateOverlapEvents(false);
		Marker.SetCanEverAffectNavigation(false);
		Marker.SetCastShadow(false);
	};

	// The cyan pin ends at the spawn origin. Only the gold arrow follows the NPC's facing.
	if (auto* Pin = CreateEditorOnlyDefaultSubobject<UArrowComponent>(TEXT("SpawnPin")))
	{
		ConfigureMarker(*Pin);
		Pin->SetArrowFColor(FColor(0, 235, 255));
		Pin->SetUseInEditorScaling(false);
		Pin->SetArrowSize(3.f);
		Pin->SetArrowLength(45.f);
		Pin->SetRelativeLocationAndRotation(FVector(0, 0, 135), FRotator(-90, 0, 0));
	}
	if (auto* Direction = CreateEditorOnlyDefaultSubobject<UArrowComponent>(TEXT("SpawnDirection")))
	{
		ConfigureMarker(*Direction);
		Direction->SetArrowFColor(FColor(255, 185, 20));
		Direction->SetUseInEditorScaling(false);
		Direction->SetArrowSize(2.f);
		Direction->SetArrowLength(55.f);
		Direction->SetRelativeLocation(FVector(0, 0, 14));
	}
	if (auto* Label = CreateEditorOnlyDefaultSubobject<UTownSpawnerLabelComponent>(TEXT("SpawnLabel")))
	{
		ConfigureMarker(*Label);
		Label->SetRelativeLocation(FVector(0, 0, 185));
		Label->SetRelativeScale3D(FVector(.35));
		Label->SetWidgetSpace(EWidgetSpace::World);
		Label->SetTwoSided(true);
		Label->SetBlendMode(EWidgetBlendMode::Transparent);
		Label->SetPivot(FVector2D(.5, .5));
		Label->SetDrawSize(FVector2D(360, 112));
		Label->SetDrawAtDesiredSize(false);
		Label->SetManuallyRedraw(true);
		Label->SetWindowFocusable(false);
		Label->PrimaryComponentTick.bCanEverTick = false;
	}
#endif
}

ATownNPCCharacter* ATownNPCSpawner::SpawnAssigned(UTownWorldSubsystem& Town,
	TArray<TWeakObjectPtr<ATownNPCCharacter>>& Out) const
{
	if (!TownRowId::IsValid(NPCId, '1') || !Town.GetDatabase().FindIdentity(NPCId))
		return nullptr;
	if (ATownNPCCharacter* NPC = SpawnSingleRow(Town, NPCId, GetActorLocation(), GetActorRotation(), true, NPCClassOverride.Get()))
	{
		if (InstanceId.IsValid()) NPC->InstanceId=InstanceId;
		NPC->BirthLevel = ATownEventBox::SourceLevel(*this);
		NPC->HomeOrigin = GetActorLocation();
		NPC->EventBinding = EventBinding;
		NPC->BindingIds=BindingIds;
		NPC->BindingKeys=BindingKeys;
		Out.Add(NPC);
		return NPC;
	}
	return nullptr;
}

void ATownNPCSpawner::SpawnAll(UTownWorldSubsystem& Town, TArray<TWeakObjectPtr<ATownNPCCharacter>>& Out) const
{
	// The single-marker entry point never has authority to fill an entire table.
	if (ATownNPCCharacter* NPC = SpawnAssigned(Town, Out)) NPC->Scheduler->Start();
}

ATownNPCCharacter* ATownNPCSpawner::SpawnSingleRow(UTownWorldSubsystem& Town, FName Id, const FVector& PreferredOrigin,
	const FRotator& PreferredRotation, bool bUseExactOrigin, UClass* ClassOverride)
{
	UWorld* World = Town.GetWorld();
	const auto& DB = Town.GetDatabase();
	const auto* RowPtr = DB.FindIdentity(Id);
	if (!World || !RowPtr) return nullptr;
	const auto& Row = *RowPtr;

	const auto* Mode = World->GetAuthGameMode<AEcoForgeGameMode>();
	UClass* Type = ClassOverride;
	if (!Type && Mode && (Mode->DefaultNPCClass.IsValid() ||
		FPackageName::DoesPackageExist(Mode->DefaultNPCClass.ToSoftObjectPath().GetLongPackageName())))
		Type = Mode->DefaultNPCClass.LoadSynchronous();
	if (!Type || !Type->IsChildOf(ATownNPCCharacter::StaticClass()) || Type->HasAnyClassFlags(CLASS_Abstract))
		Type = ATownNPCCharacter::StaticClass();

	const float Height = Type->GetDefaultObject<ATownNPCCharacter>()->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
	// Placed markers specify the feet, not the capsule centre. Projection and collision
	// adjustment would silently move a second instance off its authored transform.
	FVector Point = PreferredOrigin;
	if (!bUseExactOrigin)
	{
		auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
		FNavLocation Projected;
		FHitResult Hit;
		if (Nav && Nav->ProjectPointToNavigation(Point, Projected, FVector(220, 220, 600)))
			Point = Projected.Location;
		else if (World->LineTraceSingleByChannel(Hit, Point + FVector(0, 0, 200), Point - FVector(0, 0, 1200), ECC_WorldStatic))
			Point = Hit.ImpactPoint;
		Point.Z += 3.f;
	}
	Point.Z += Height;

	const FTransform Transform(PreferredRotation, Point);
	auto* NPC = World->SpawnActorDeferred<ATownNPCCharacter>(Type, Transform, nullptr, nullptr,
		bUseExactOrigin ? ESpawnActorCollisionHandlingMethod::AlwaysSpawn : ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn);
	if (!NPC)
	{
		UE_LOG(LogTemp, Error, TEXT("Failed to spawn %s"), *Id.ToString());
		return nullptr;
	}
	NPC->NPCId = Id;
	NPC->Identity = Row;
	NPC->FinishSpawning(Transform);
	if (!IsValid(NPC)) return nullptr;
	if (!NPC->InitializeNPC(Id, Row))
	{
		NPC->Destroy();
		return nullptr;
	}
	if (!NPC->GetController()) NPC->SpawnDefaultController();
	return NPC;
}

#if WITH_EDITOR
UDataTable* ATownNPCSpawner::GetEditorMaster() const
{
	const UWorld* World=GetWorld();
	return World ? EditorTownMaster(*World) : nullptr;
}
#endif

TArray<FString> ATownNPCSpawner::GetNPCIdOptions() const
{
	TArray<FString> Options;
#if WITH_EDITOR
	if (const UDataTable* Table = GetEditorMaster())
		for (FName Id : Table->GetRowNames()) Options.Add(Id.ToString());
	if (!NPCId.IsNone()) Options.AddUnique(NPCId.ToString());
	Options.Sort();
#endif
	Options.Insert(TEXT("None"), 0);
	return Options;
}

void ATownNPCSpawner::PostLoad()
{
	Super::PostLoad();
	if (!InstanceId.IsValid() && !IsTemplate()) InstanceId=FGuid::NewDeterministicGuid(UWorld::RemovePIEPrefix(GetPathName()));
#if WITH_EDITOR
	UpdateEditorMarker(false);
#endif
}

#if WITH_EDITOR
void ATownNPCSpawner::PostRegisterAllComponents()
{
	Super::PostRegisterAllComponents();
	if (!InstanceId.IsValid() && !IsTemplate())
		InstanceId = FGuid::NewDeterministicGuid(UWorld::RemovePIEPrefix(GetPathName()));
	if (GetWorld() && GetWorld()->WorldType == EWorldType::Editor && !MarkerSourceHandle.IsValid())
		MarkerSourceHandle = FCoreUObjectDelegates::OnObjectPropertyChanged.AddUObject(this, &ATownNPCSpawner::OnMarkerSourceChanged);
	// Loaded actors need not rerun construction, and PostLoad can precede the world settings.
	UpdateEditorMarker(false);
}

void ATownNPCSpawner::PostUnregisterAllComponents()
{
	if (MarkerSourceHandle.IsValid())
	{
		FCoreUObjectDelegates::OnObjectPropertyChanged.Remove(MarkerSourceHandle);
		MarkerSourceHandle.Reset();
	}
	WatchMarkerTable(MarkerMaster, nullptr);
	WatchMarkerTable(MarkerIdentities, nullptr);
	Super::PostUnregisterAllComponents();
}

void ATownNPCSpawner::OnMarkerSourceChanged(UObject* Object, FPropertyChangedEvent& Change)
{
	if ((Change.GetPropertyName() == GET_MEMBER_NAME_CHECKED(AEcoForgeGameMode, ActiveTownMasterTable) &&
			Object && Object->IsA<AEcoForgeGameMode>() && Object->HasAnyFlags(RF_ClassDefaultObject)) ||
		(Change.GetPropertyName() == GET_MEMBER_NAME_CHECKED(AWorldSettings, DefaultGameMode) &&
			GetWorld() && Object == GetWorld()->GetWorldSettings(false, false)))
		RefreshEditorMarker();
}

void ATownNPCSpawner::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	UpdateEditorMarker(false);
}

void ATownNPCSpawner::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	const bool bIdChanged = PropertyChangedEvent.GetPropertyName() == GET_MEMBER_NAME_CHECKED(ATownNPCSpawner, NPCId);
	Super::PostEditChangeProperty(PropertyChangedEvent);
	if (bIdChanged) RefreshEditorMarker();
}

void ATownNPCSpawner::WatchMarkerTable(TObjectPtr<UDataTable>& Previous, UDataTable* Table)
{
	if (Previous.Get() == Table) return;
	if (IsValid(Previous.Get())) Previous->OnDataTableChanged().RemoveAll(this);
	Previous = Table;
	if (Table) Table->OnDataTableChanged().AddUObject(this, &ATownNPCSpawner::RefreshEditorMarker);
}

void ATownNPCSpawner::RefreshEditorMarker()
{
	UpdateEditorMarker(true);
}

void ATownNPCSpawner::UpdateEditorMarker(bool bSyncLabel)
{
	UWorld* World = GetWorld();
	if (bUpdatingMarker || IsTemplate() || !World || World->IsGameWorld() || World->bIsTearingDown) return;
	TGuardValue<bool> Updating(bUpdatingMarker, true);

	EditorMarkerTitle = FText::FromString(TEXT("NPCSpawner"));
	UDataTable* Master = NPCId.IsNone() ? nullptr : GetEditorMaster();
	UDataTable* Identities = nullptr;
	const auto* Identity = FTownDatabase::FindEditorIdentity(Master, NPCId, Identities);
	if (Identity && !Identity->DisplayName.IsEmpty())
		EditorMarkerSubtitle = FText::FromString(Identity->DisplayName);
	else if (NPCId.IsNone())
		EditorMarkerSubtitle = FText::FromString(TEXT("未配置 (空ID)"));
	else
		EditorMarkerSubtitle = FText::FromString(TEXT("未找到ID: ") + NPCId.ToString());

	// SetActorLabel invokes PostEditChangeProperty and may re-register every component.
	// Never do that from PostLoad, construction or registration itself.
	if (bSyncLabel)
	{
		FString Desired = TEXT("NPCSpawner_未配置");
		if (!NPCId.IsNone())
		{
			FString Name = Identity && !Identity->DisplayName.IsEmpty() ? Identity->DisplayName : TEXT("未找到");
			for (TCHAR& Ch : Name)
				if (Ch == TEXT('·') || FChar::IsWhitespace(Ch) || Ch == TEXT('　')) Ch = TEXT('_');
			Desired = TEXT("NPCSpawner_") + NPCId.ToString() + TEXT("_") + Name;
		}
		if (!GetActorLabel(false).Equals(Desired, ESearchCase::CaseSensitive))
			SetActorLabel(Desired, false); // Derived label changes alone must not dirty level packages.
	}

	if (!HasActorRegisteredAllComponents()) return;
	WatchMarkerTable(MarkerMaster, Master);
	WatchMarkerTable(MarkerIdentities, Identities);
	if (!CanDrawSpawnerLabel(World)) return;
	auto* Label = FindComponentByClass<UTownSpawnerLabelComponent>();
	if (Label && Label->IsRegistered()) Label->InitWidget();
}

void UTownSpawnerLabelComponent::InitWidget()
{
	if (!IsRegistered() || !CanDrawSpawnerLabel(GetWorld())) return;
	const auto* Spawner = Cast<ATownNPCSpawner>(GetOwner());
	if (!Spawner || Spawner->GetEditorMarkerTitle().IsEmpty()) return;
	FaceEditorViewport();
	if (!FWorldDelegates::OnWorldTickStart.IsBoundToObject(this))
		FWorldDelegates::OnWorldTickStart.AddUObject(this, &UTownSpawnerLabelComponent::TickEditorFacing);

	const FText& Subtitle = Spawner->GetEditorMarkerSubtitle();
	TSharedPtr<STextBlock> NameLine = SubtitleLabel.Pin();
	if (!GetSlateWidget().IsValid() || !NameLine)
	{
		static const FSlateRoundedBoxBrush Plate(FLinearColor(.004f, .012f, .025f), 10.f,
			FLinearColor(.02f, .85f, 1.f), 3.f);
		const auto Title = SNew(STextBlock).Text(Spawner->GetEditorMarkerTitle())
			.Font(FEcoUiStyle::MakeFont(28, true)).ColorAndOpacity(FLinearColor(1.f, .65f, .04f));
		const auto Name = SNew(STextBlock).Text(Subtitle)
			.Font(FEcoUiStyle::MakeFont(29, true)).ColorAndOpacity(FLinearColor::White);
		SubtitleLabel = Name;
		SetSlateWidget(SNew(SBorder)
			.Visibility(EVisibility::HitTestInvisible).BorderImage(&Plate).Padding(FMargin(10, 5))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().FillHeight(1.f) [ FitSpawnerLine(Title) ]
				+ SVerticalBox::Slot().FillHeight(1.f) [ FitSpawnerLine(Name) ]
			]);
	}
	else
	{
		if (GetRenderTarget() && NameLine->GetText().EqualTo(Subtitle)) return;
		NameLine->SetText(Subtitle);
	}

	// UE 5.5 ShouldDrawWidget calls IsVisible(), which rejects bHiddenInGame even in the
	// editor. Paint on registration/data changes without waiting for a component tick.
	DrawWidgetToRenderTarget(0.f);
	if (GEditor) GEditor->RedrawLevelEditingViewports(false);
}

void UTownSpawnerLabelComponent::UpdateRenderTarget(FIntPoint DesiredRenderTargetSize)
{
	const bool bNewTarget = !GetRenderTarget();
	Super::UpdateRenderTarget(DesiredRenderTargetSize);
	// Consume InitCustomFormat's deferred clear before the one-shot Slate draw.
	if (bNewTarget && GetRenderTarget()) GetRenderTarget()->UpdateResourceImmediate(false);
}

void UTownSpawnerLabelComponent::OnUnregister()
{
	FWorldDelegates::OnWorldTickStart.RemoveAll(this);
	Super::OnUnregister();
}

void UTownSpawnerLabelComponent::TickEditorFacing(UWorld* World, ELevelTick, float)
{
	if (World != GetWorld() || !CanDrawSpawnerLabel(World) || !IsRegistered()) return;
	FaceEditorViewport();
}

void UTownSpawnerLabelComponent::FaceEditorViewport()
{
	const auto* View = GCurrentLevelEditingViewportClient;
	if (!View || View->GetWorld() != GetWorld()) return;
	FRotator Rotation(0, View->GetViewRotation().Yaw, 0);
	switch (View->GetViewportType())
	{
	case LVT_OrthoXY: Rotation = FRotator(-90, -90, 0); break;
	case LVT_OrthoXZ: Rotation = FRotator(0, -90, 0); break;
	case LVT_OrthoYZ: Rotation = FRotator::ZeroRotator; break;
	case LVT_OrthoNegativeXY: Rotation = FRotator(90, 90, 0); break;
	case LVT_OrthoNegativeXZ: Rotation = FRotator(0, 90, 0); break;
	case LVT_OrthoNegativeYZ: Rotation = FRotator(0, 180, 0); break;
	default:
	{
		const FVector ToLabel = GetComponentLocation() - View->GetViewLocation();
		if (ToLabel.SizeSquared2D() > 1.)
			Rotation.Yaw = ToLabel.Rotation().Yaw;
		break;
	}
	}
	const FQuat NewFacing = Rotation.Quaternion() * FQuat(FVector::UpVector, UE_DOUBLE_PI);
	if (Facing.Equals(NewFacing)) return;
	Facing = NewFacing;
	UpdateBounds();
	MarkRenderTransformDirty();
	if (!View->IsRealtime() && GEditor) GEditor->RedrawLevelEditingViewports(false);
}

FTransform UTownSpawnerLabelComponent::LabelTransform(const FTransform& Anchor) const
{
	return FTransform(Facing, Anchor.GetLocation(), Anchor.GetScale3D());
}

FMatrix UTownSpawnerLabelComponent::GetRenderMatrix() const
{
	return LabelTransform(GetComponentTransform()).ToMatrixWithScale();
}

FBoxSphereBounds UTownSpawnerLabelComponent::CalcBounds(const FTransform& LocalToWorld) const
{
	return Super::CalcBounds(LabelTransform(LocalToWorld));
}

// A transient, unoccupied layout for previewing a JSON bundle before the level is authored.
// It supplies scene geometry only. All NPC assignments and time windows still come from the tables.
void ATownNPCSpawner::PreviewAnchors(UTownWorldSubsystem& Town)
{
	using namespace TownTags;
	UWorld* World = Town.GetWorld();
	TActorIterator<APlayerStart> Start(World);
	const FVector Origin = Start ? Start->GetActorLocation() : FVector::ZeroVector;
	auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
	UStaticMesh* Box = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	auto Place = [&](FGameplayTag Tag, FString Label, FVector Offset, FVector Size, int32 Index = 0,
		FGameplayTag InOwner = FGameplayTag(), int32 Slots = 1)
	{
		FVector Point = Origin + Offset;
		FNavLocation Projected;
		FHitResult Hit;
		if (Nav && Nav->ProjectPointToNavigation(Point, Projected, FVector(260, 260, 800))) Point = Projected.Location;
		else if (World->LineTraceSingleByChannel(Hit, Point + FVector(0, 0, 300), Point - FVector(0, 0, 1500), ECC_WorldStatic))
			Point = Hit.ImpactPoint;
		FActorSpawnParameters Params;
		Params.ObjectFlags |= RF_Transient;
		Params.bDeferConstruction = true;
		const FTransform Transform(Point);
		auto* Obj = World->SpawnActor<ATownWorldObject>(ATownWorldObject::StaticClass(), Transform, Params);
		if (!Obj) return;
		Obj->ObjectTag = Tag;
		Obj->OwnerTag = InOwner;
		Obj->DisplayName = MoveTemp(Label);
		Obj->SequenceIndex = Index;
		Obj->MaxSlots = Slots;
		if (Box && !Size.IsZero())
		{
			Obj->VisualMesh->SetStaticMesh(Box);
			Obj->VisualMesh->SetRelativeScale3D(Size);
			Obj->VisualMesh->SetRelativeLocation(FVector(Obj->IsDoor() ? 0 : 105, Obj->IsDoor() ? 80 : 0, Size.Z * 50));
		}
		Obj->FinishSpawning(Transform);
	};
	Place(Interact_Forge, TEXT("锻造炉"), {650,-650,0}, {1.2,1.5,.95});
	Place(Interact_BlacksmithStand, TEXT("工坊"), {300,-850,0}, {});
	Place(Interact_TavernDoor, TEXT("酒馆大门"), {250,650,0}, {.14,1.6,2.1});
	Place(Interact_TavernCounter, TEXT("柜台"), {850,1050,0}, {1.,2.5,1.1});
	Place(Interact_TavernSeat, TEXT("酒馆客座"), {450,1250,0}, {}, 0, {}, FMath::Max(4, Town.GetDatabase().Masters.Num()));
	Place(World_Camp_Bandit, TEXT("镇外营地"), {-2200,0,0}, {}, 0, {}, Town.GetDatabase().Masters.Num());
	Place(World_RaidTarget_Town, TEXT("镇口"), {-500,0,0}, {});
	for (int32 Index = 0; Index < 4; ++Index)
	{
		const FVector Axis = FVector::ForwardVector.RotateAngleAxis(45.f + Index * 90.f, FVector::UpVector);
		Place(World_PatrolPoint_Town, TEXT("巡逻点"), Axis * 1700., {}, Index);
		Place(World_WalkPoint_Town, TEXT("散步点"), Axis * 550., {}, Index);
	}
	TArray<FName> Ids;
	Town.GetDatabase().Masters.GetKeys(Ids);
	Ids.Sort(FNameLexicalLess());
	TSet<FGameplayTag> Owners;
	for (FName Id : Ids)
	{
		const auto& Identity = Town.GetDatabase().Identities[Town.GetDatabase().Masters[Id].IdentityRowId];
		if (!Identity.OwnerTag.IsValid() || Owners.Contains(Identity.OwnerTag)) continue;
		Place(Interact_Bed, Identity.DisplayName + TEXT(" · 住处"), {1750, Owners.Num() * 370. - 850., 0},
			{1.9,1.,.4}, 0, Identity.OwnerTag);
		Owners.Add(Identity.OwnerTag);
	}
}
#endif

void ATownNPCSpawner::PostActorCreated()
{
	Super::PostActorCreated();
	if (!InstanceId.IsValid()) InstanceId = FGuid::NewGuid();
}

#if WITH_EDITOR
void ATownNPCSpawner::PostEditImport()
{
	Super::PostEditImport();
	InstanceId = FGuid::NewGuid();
}
#endif

void ATownNPCSpawner::BeginPlay()
{
	Super::BeginPlay();
	if (auto* Town=GetWorld()->GetSubsystem<UTownWorldSubsystem>()) Town->RegisterSpawner(this);
}

void ATownNPCSpawner::EndPlay(const EEndPlayReason::Type Reason)
{
	if (auto* Town=GetWorld()->GetSubsystem<UTownWorldSubsystem>()) Town->UnregisterSpawner(this);
	Super::EndPlay(Reason);
}
