#include "TownEventBox.h"
#include "TownWorldSubsystem.h"
#include "TownWorldObject.h"
#include "TownTags.h"
#include "TownNPCCharacter.h"
#include "Components/ArrowComponent.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "WorldPartition/WorldPartitionRuntimeCellInterface.h"

ATownEventBox::ATownEventBox()
{
	PrimaryActorTick.bCanEverTick = false;
	Events = CreateDefaultSubobject<UTownEventBoxComponent>(TEXT("Events"));
#if WITH_EDITORONLY_DATA
	bIsSpatiallyLoaded = false;
#endif
	auto* Arrow = CreateDefaultSubobject<UArrowComponent>(TEXT("EventSource"));
	Arrow->ArrowColor = FColor(255, 178, 74);
	Arrow->SetHiddenInGame(true);
	SetRootComponent(Arrow);
}

ULevel* ATownEventBox::SourceLevel(const AActor& Marker)
{
	ULevel* Level = Marker.GetLevel();
	// Generated partition cells belong to the physical world that authored them.
	if (Level && Level->IsWorldPartitionRuntimeCell())
		if (const auto* Cell = Level->GetWorldPartitionRuntimeCell())
			if (auto* Outer = Cell->GetOuterWorld()) return Outer->PersistentLevel;
	return Level;
}

FString ATownEventBox::Label() const
{
	return BoxName.IsEmpty() ? FPackageName::GetShortName(SourceLevel(*this)->GetOutermost()) : BoxName;
}

void ATownEventBox::BeginPlay()
{
	Super::BeginPlay();
	if (auto* Town = GetWorld()->GetSubsystem<UTownWorldSubsystem>()) Town->RegisterEventBox(this);
}

void ATownEventBox::EndPlay(const EEndPlayReason::Type Reason)
{
	if (auto* Town = GetWorld()->GetSubsystem<UTownWorldSubsystem>()) Town->UnregisterEventBox(this);
	Events->OnChanged.Clear();
	Super::EndPlay(Reason);
}

void ATownEventBox::SetUnderAttack(bool bActive)
{
	bUnderAttack = bActive;
	Events->SetUnderAttack(bActive);
}

void ATownEventBox::SetLocalWeather(ETownWeatherType Value)
{
	Weather = Value;
	Events->SetLocalWeather(Value);
}

UTownEventBoxComponent* UTownEventBoxComponent::RootBox() const
{
	const auto* Area = Cast<ATownArea>(GetOwner());
	if (Area && Area->IsShop()) return Parent.Get();
	return const_cast<UTownEventBoxComponent*>(this);
}

FString UTownEventBoxComponent::Label() const
{
	if (const auto* Area = Cast<ATownArea>(GetOwner()))
		return Parent.IsValid() ? Parent->Label() + TEXT(" › ") + Area->PlaceName : Area->PlaceName;
	return GetOwner<ATownEventBox>()->Label();
}

void UTownEventBoxComponent::ResetLinks()
{
	Parent.Reset();
	Children.Reset();
	OpenDoors.Reset();
	OpenVenues.Reset();
	Members.Reset();
}

void UTownEventBoxComponent::AttachToTown(UTownEventBoxComponent& Town)
{
	check(GetOwner<ATownArea>()->IsShop() && Town.GetOwner<ATownArea>()->IsTown());
	Parent = &Town;
	Town.Children.AddUnique(this);
}

void UTownEventBoxComponent::SyncMembers()
{
	// A Blueprint can unregister a member during the callback.
	TArray<TWeakObjectPtr<ATownWorldObject>> Snapshot;
	Members.GenerateValueArray(Snapshot);
	for (const auto& Ref : Snapshot)
		if (Ref.IsValid() && Members.FindRef(Ref->InstanceId) == Ref)
			Ref->SyncTownState(this);
}

void UTownEventBoxComponent::PublicChange(const FString& Cause)
{
	const auto Routes = Children;
	OnChanged.Broadcast(Cause);
	for (const auto& Child : Routes)
		if (Child.IsValid() && Child->Parent.Get()==this) Child->OnChanged.Broadcast(Cause);
}

void UTownEventBoxComponent::PublishState(const FString& Cause)
{
	SyncMembers();
	const auto Routes = Children;
	for (const auto& Child : Routes)
		if (Child.IsValid() && Child->Parent.Get()==this) Child->SyncMembers();
	PublicChange(Cause);
}

bool UTownEventBoxComponent::IsRaider(const ATownNPCCharacter& NPC) const
{
	const auto* Root = RootBox();
	return Root && Root->bUnderAttack && Root->Raiders.FindRef(NPC.InstanceId).Get() == &NPC;
}

int32 UTownEventBoxComponent::RaiderCount() const
{
	int32 Count = 0;
	const auto* Root = RootBox();
	if (!Root || !Root->bUnderAttack) return 0;
	for (const auto& Pair : Root->Raiders) Count += Pair.Value.IsValid() ? 1 : 0;
	return Count;
}

void UTownEventBoxComponent::SetRaider(ATownNPCCharacter& NPC, uint32 Round, bool bJoining)
{
	if (RootBox() != this || !bUnderAttack || Round != RaidRound || !NPC.InstanceId.IsValid()) return;
	// A streamed place can lose its world before its raiders receive EndPlay.
	// Late exits still remove the matching pawn, but cannot notify or add members.
	auto* World = GetWorld();
	const bool bLive = IsValid(World) && !World->bIsTearingDown;
	if (bJoining)
	{
		if (!bLive) return;
		auto* Town = World->GetSubsystem<UTownWorldSubsystem>();
		auto* Origin = Town ? Town->BoxFor(NPC) : nullptr;
		if (!Origin || Origin->RootBox() != this || IsRaider(NPC)) return;
		Raiders.Add(NPC.InstanceId, &NPC);
	}
	else
	{
		// A late release from a streamed-out pawn must not remove its replacement.
		if (Raiders.FindRef(NPC.InstanceId) != &NPC) return;
		Raiders.Remove(NPC.InstanceId);
	}
	if (bLive) PublicChange(TEXT("攻城名单更新"));
}

void UTownEventBoxComponent::SetUnderAttack(bool bActive)
{
	if (RootBox() != this || bUnderAttack == bActive) return;
	Raiders.Reset();
	++RaidRound;
	bUnderAttack = bActive;
	if (auto* Legacy = Cast<ATownEventBox>(GetOwner())) Legacy->bUnderAttack = bActive;
	PublishState(bActive ? TEXT("强盗袭击") : TEXT("袭击结束"));
}

void UTownEventBoxComponent::SetLocalWeather(ETownWeatherType Value)
{
	if (RootBox() != this || Weather == Value) return;
	Weather = Value;
	if (auto* Legacy = Cast<ATownEventBox>(GetOwner())) Legacy->Weather = Value;
	PublishState(TEXT("天气变化"));
}

void UTownEventBoxComponent::ObjectChanged(ATownWorldObject& Object, const FString& Cause, bool bRemoved, bool bSilent)
{
	if (bRemoved) Members.Remove(Object.InstanceId);
	else Members.Add(Object.InstanceId, &Object);
	if (Object.ObjectTag == TownTags::Interact_TavernDoor)
	{
		const bool bWasOpen = !OpenDoors.IsEmpty();
		if (!bRemoved && Object.bIsDoorOpen) OpenDoors.Add(Object.InstanceId);
		else OpenDoors.Remove(Object.InstanceId);
		const bool bOpen = !OpenDoors.IsEmpty();
		if (bOpen != bWasOpen && Parent.IsValid())
		{
			const auto* Venue = GetOwner<ATownArea>();
			if (bOpen) Parent->OpenVenues.Add(Venue->PlaceId);
			else Parent->OpenVenues.Remove(Venue->PlaceId);
			if (bSilent) return;
			if (!bOpen)
			{
				// Releasing a seat can itself send an occupancy change.
				TArray<TWeakObjectPtr<ATownWorldObject>> Snapshot;
				Members.GenerateValueArray(Snapshot);
				for (const auto& Ref : Snapshot)
					if (Ref.IsValid() && Ref->InteractionKind()==ETownInteractionKind::TavernSeat)
						Ref->ReleaseAllSlots();
			}
			Parent->PublicChange(Venue->PlaceName + (bOpen ? TEXT(" · 开始营业") : TEXT(" · 停止营业")));
			return;
		}
	}
	if (!bSilent) OnChanged.Broadcast(Cause);
}
