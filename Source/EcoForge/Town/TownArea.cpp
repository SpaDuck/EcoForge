#include "TownArea.h"
#include "TownWorldSubsystem.h"
#include "TownEventBox.h"
#include "Components/BoxComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"

void ATownArea::PostLoad()
{
	Super::PostLoad();
	if (!PlaceId.IsValid() && !IsTemplate())
		PlaceId = FGuid::NewDeterministicGuid(UWorld::RemovePIEPrefix(GetPathName()));
}

void ATownArea::PostActorCreated()
{
	Super::PostActorCreated();
	if (!IsTemplate() && !PlaceId.IsValid()) PlaceId = FGuid::NewGuid();
}

#if WITH_EDITOR
void ATownArea::PostEditImport()
{
	Super::PostEditImport();
	PlaceId = FGuid::NewGuid();
}
#endif

static bool IsShopTags(const FGameplayTagContainer& AreaTags)
{
	static const auto Town = FGameplayTag::RequestGameplayTag("Area.Town");
	for (auto Tag : AreaTags) if (Tag != Town && Tag.MatchesTag(Town)) return true;
	return false;
}

bool ATownArea::IsShop() const { return IsShopTags(AreaTags); }
bool FTownAreaRecord::IsShop() const { return IsShopTags(AreaTags); }
bool FTownAreaRecord::IsTown() const
{
	static const auto Town = FGameplayTag::RequestGameplayTag("Area.Town");
	return AreaTags.HasTagExact(Town) && !IsShop();
}

FTownAreaRecord FTownAreaRecord::Capture(const ATownArea& Area)
{
	FTownAreaRecord Row;
	Row.PlaceId=Area.PlaceId;
	Row.ParentTownId=Area.ParentTownId;
	Row.PlaceName=Area.PlaceName;
	Row.AreaTags=Area.AreaTags;
	Row.Transform=Area.BoundsBox->GetComponentTransform();
	Row.Extent=Area.BoundsBox->GetUnscaledBoxExtent();
	Row.bEnableEvents=Area.bEnableEvents;
	return Row;
}

bool FTownAreaRecord::Contains(const FVector& Point) const
{
	const FVector P=Transform.InverseTransformPosition(Point).GetAbs();
	return P.X<=Extent.X && P.Y<=Extent.Y && P.Z<=Extent.Z;
}

bool ATownArea::IsTown() const
{
	static const auto Town = FGameplayTag::RequestGameplayTag("Area.Town");
	return AreaTags.HasTagExact(Town) && !IsShop();
}

void FTownPlaces::Add(ATownArea* Area)
{
	if (IsValid(Area) && (Area->IsTown() || Area->IsShop()))
	{
		if (Areas.Contains(Area)) return;
		Areas.Add(Area);
		Layout.Areas.Add(FTownAreaRecord::Capture(*Area));
		Missing.Remove(Area->PlaceId);
		bHasPlaces = true;
	}
}

void FTownPlaces::Collect(UWorld& World)
{
	*this = {};
	for (TActorIterator<ATownArea> It(&World); It; ++It)
		if (!It->IsEditorOnly()) Add(*It);
}

void FTownPlaces::RememberMissing(const ATownArea& Area)
{
	Missing.Add(Area.PlaceId,FAbsentArea{Area.BoundsBox->GetComponentTransform(),Area.BoundsBox->GetUnscaledBoxExtent()});
}

ATownArea* FTownPlaces::Find(FGuid Id) const
{
	if (!Id.IsValid()) return nullptr;
	ATownArea* Match = nullptr;
	for (const auto& Ref : Areas)
		if (Ref.IsValid() && Ref->PlaceId == Id)
		{
			if (Match) return nullptr;
			Match = Ref.Get();
		}
	return Match;
}

const FTownAreaRecord* FTownPlaceLayout::Find(FGuid Id) const
{
	if (!Id.IsValid()) return nullptr;
	const FTownAreaRecord* Found=nullptr;
	for (const auto& A : Areas)
		if (A.PlaceId==Id)
		{
			if (Found) return nullptr;
			Found=&A;
		}
	return Found;
}

FGuid FTownPlaces::ParentOf(const ATownArea& Shop) const
{
	const auto* Record = Layout.Find(Shop.PlaceId);
	return Record ? Layout.ParentOf(*Record) : FGuid();
}

FGuid FTownPlaceLayout::ParentOf(const FTownAreaRecord& Shop) const
{
	if (!Shop.IsShop()) return {};
	if (Shop.ParentTownId.IsValid())
	{
		const auto* Town = Find(Shop.ParentTownId);
		return Town && Town->IsTown() ? Town->PlaceId : FGuid();
	}
	FGuid Parent;
	for (const auto& Ref : Areas)
		if (Ref.IsTown() && Ref.Contains(Shop.Transform.GetLocation()))
		{
			if (Parent.IsValid()) return {};
			Parent = Ref.PlaceId;
		}
	return Parent;
}

FTownMembership FTownPlaces::At(const FVector& Point) const
{
	FTownMembership M = Layout.Resolve(Point,{});
	// Do not silently promote a seat to town membership when its venue streams out.
	for (const auto& Pair : Missing)
	{
		const auto& Shape = Pair.Value;
		const auto P = Shape.Transform.InverseTransformPosition(Point).GetAbs();
		if (P.X<=Shape.Extent.X && P.Y<=Shape.Extent.Y && P.Z<=Shape.Extent.Z) M.bConflict = true;
	}
	return M;
}

FTownMembership FTownPlaceLayout::Resolve(const FVector& Point,const FTownEventBinding& Binding) const
{
	FTownMembership M;
	if (Binding.Mode==ETownEventMode::Manual)
	{
		const auto* A = Find(Binding.PlaceId);
		if (A && A->HasEvents())
		{
			if (A->IsTown()) M.Town=A->PlaceId;
			else { M.Place=A->PlaceId; M.Town=ParentOf(*A); }
		}
		M.bConflict=!M.Town.IsValid();
		return M;
	}
	const FTownAreaRecord* Shop = nullptr;
	for (const auto& Area : Areas)
	{
		const auto* A=&Area;
		if ((!A->IsTown() && !A->IsShop()) || !A->Contains(Point)) continue;
		auto& Id = A->IsTown() ? M.Town : M.Place;
		if (Id.IsValid() || !A->PlaceId.IsValid()) M.bConflict = true;
		Id = A->PlaceId;
		if (A->IsShop()) Shop = A;
	}
	if (Shop)
	{
		const FGuid Parent = ParentOf(*Shop);
		if (!Parent.IsValid() || (M.Town != Parent && (!Shop->ParentTownId.IsValid() || M.Town.IsValid())))
			M.bConflict = true;
		else M.Town = Parent;
	}
	return M;
}

FTownMembership FTownPlaces::Resolve(const FVector& Point, const FTownEventBinding& Binding) const
{
	return Binding.Mode==ETownEventMode::Manual ? Layout.Resolve(Point,Binding) : At(Point);
}

FString FTownPlaces::Describe(const FTownMembership& M) const
{
	return Layout.Describe(M);
}

FString FTownPlaceLayout::Describe(const FTownMembership& M) const
{
	if (M.bConflict) return TEXT("归属冲突或目标未加载");
	const auto* Root = Find(M.Town);
	const auto* Shop = Find(M.Place);
	if (!Root) return TEXT("城镇外");
	return Root->PlaceName + (Shop ? FString(TEXT(" › ")) + Shop->PlaceName : FString());
}

FString FTownPlaces::Describe(const FVector& Point) const
{
	return bHasPlaces ? Describe(At(Point)) : FString(TEXT("未划分场所"));
}

ATownArea::ATownArea()
{
	PrimaryActorTick.bCanEverTick = false;
	Events = CreateDefaultSubobject<UTownEventBoxComponent>(TEXT("Events"));
#if WITH_EDITORONLY_DATA
	bIsSpatiallyLoaded = false;
#endif
	BoundsBox = CreateDefaultSubobject<UBoxComponent>(TEXT("AreaBounds"));
	SetRootComponent(BoundsBox);
	BoundsBox->InitBoxExtent(FVector(500.f, 500.f, 300.f));
	BoundsBox->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	BoundsBox->SetGenerateOverlapEvents(false);
	BoundsBox->SetCanEverAffectNavigation(false);
	BoundsBox->SetHiddenInGame(true);
	BoundsBox->ShapeColor = FColor(54, 217, 176);
}

bool ATownArea::Contains(const FVector& Location) const
{
	const FVector Local = BoundsBox->GetComponentTransform().InverseTransformPosition(Location).GetAbs();
	const FVector Half = BoundsBox->GetUnscaledBoxExtent();
	return Local.X <= Half.X && Local.Y <= Half.Y && Local.Z <= Half.Z;
}

void ATownArea::BeginPlay()
{
	Super::BeginPlay();
	if (auto* Town = GetWorld()->GetSubsystem<UTownWorldSubsystem>()) Town->RegisterArea(this);
}

void ATownArea::EndPlay(const EEndPlayReason::Type Reason)
{
	if (auto* Town = GetWorld()->GetSubsystem<UTownWorldSubsystem>()) Town->UnregisterArea(this,Reason==EEndPlayReason::RemovedFromWorld);
	Super::EndPlay(Reason);
}
