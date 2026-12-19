#include "TownWorldObject.h"
#include "TownNPCCharacter.h"
#include "TownTags.h"
#include "TownWorldSubsystem.h"
#include "TownEventBox.h"
#include "NPCAbilityComponent.h"
#include "NPCBehaviorScheduler.h"
#include "Ecology/EcoOverheadTagWidget.h"
#include "Components/StaticMeshComponent.h"
#include "Components/WidgetComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Materials/MaterialInterface.h"
#include "TimerManager.h"

ATownWorldObject::ATownWorldObject()
{
	PrimaryActorTick.bCanEverTick = false;
	PublicState.bHasLocalEvents = false;
	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);
	DoorPivot = CreateDefaultSubobject<USceneComponent>(TEXT("DoorPivot"));
	DoorPivot->SetupAttachment(Root);
	VisualMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("VisualMesh"));
	VisualMesh->SetupAttachment(DoorPivot);
	VisualMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	VisualMesh->SetCanEverAffectNavigation(false);
	LabelWidget = CreateDefaultSubobject<UWidgetComponent>(TEXT("LabelWidget"));
	EcoOverheadTag::Configure(*LabelWidget, *Root, 155.f);
}

void ATownWorldObject::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	SyncVisualParts();
}

void ATownWorldObject::PostRegisterAllComponents()
{
	Super::PostRegisterAllComponents();
	if (!InstanceId.IsValid() && !IsTemplate())
	{
		InstanceId = FGuid::NewDeterministicGuid(UWorld::RemovePIEPrefix(GetPathName()));
		bDerivedInstanceId=true;
	}
	// Streamed actors and PIE duplicates can skip construction.
	SyncVisualParts();
}

void ATownWorldObject::SyncVisualParts()
{
	if (IsTemplate() || bSyncingVisualParts || !Root || !GetWorld()) return;
	TGuardValue<bool> Guard(bSyncingVisualParts, true);

	for (int32 I = PartComponents.Num() - 1; I >= VisualParts.Num(); --I)
		if (IsValid(PartComponents[I])) PartComponents[I]->DestroyComponent();
	PartComponents.SetNum(VisualParts.Num());

	for (int32 I = 0; I < VisualParts.Num(); ++I)
	{
		const FTownObjectVisualPart& Part = VisualParts[I];
		UStaticMesh* Mesh = Part.Mesh.LoadSynchronous();
		UStaticMeshComponent* Component = PartComponents[I];
		if (!Mesh)
		{
			if (IsValid(Component)) Component->DestroyComponent();
			PartComponents[I] = nullptr;
			continue;
		}

		if (!IsValid(Component))
		{
			Component = NewObject<UStaticMeshComponent>(this, NAME_None, RF_Transactional);
			AddInstanceComponent(Component);
			PartComponents[I] = Component;
		}
		Component->SetMobility(EComponentMobility::Movable);
		if (!Component->IsRegistered()) Component->SetupAttachment(Root);
		else if (Component->GetAttachParent() != Root)
			Component->AttachToComponent(Root, FAttachmentTransformRules::KeepRelativeTransform);

		if (!Part.bSolidCollision) Component->SetCanEverAffectNavigation(false);
		if (Component->SetStaticMesh(Mesh)) Component->EmptyOverrideMaterials();
		if (UMaterialInterface* Material = Part.Material.LoadSynchronous())
		{
			for (int32 Slot = 0; Slot < Component->GetNumMaterials(); ++Slot)
				Component->SetMaterial(Slot, Material);
		}
		else Component->EmptyOverrideMaterials();

		Component->SetRelativeTransform(FTransform(Part.RelativeRotation, Part.RelativeLocation, Part.RelativeScale));
		Component->SetCastShadow(Part.bCastShadow);
		Component->SetGenerateOverlapEvents(false);
		Component->SetCollisionProfileName(Part.bSolidCollision ? TEXT("BlockAll") : TEXT("NoCollision"));
		if (Part.bSolidCollision) Component->SetCanEverAffectNavigation(true);
		if (!Component->IsRegistered() && Root->IsRegistered()) Component->RegisterComponent();
	}
}

ETownInteractionKind ATownWorldObject::InteractionKind() const
{
	if (Interaction != ETownInteractionKind::FromTag) return Interaction;
	if (ObjectTag == TownTags::Interact_Forge) return ETownInteractionKind::Forge;
	if (ObjectTag == TownTags::Interact_TavernSeat) return ETownInteractionKind::TavernSeat;
	if (ObjectTag == TownTags::Interact_Bed) return ETownInteractionKind::Bed;
	return ETownInteractionKind::Generic;
}

bool ATownWorldObject::CanInteract(ATownNPCCharacter* User, FTownDuty Duty) const
{
	if (InteractionKind() == ETownInteractionKind::Disabled || !CanClaim(User, Duty)) return false;
	if (InteractionKind() != ETownInteractionKind::TavernSeat) return true;
	if (GetWorld()->GetTimeSeconds() < RetryAfter.FindRef(User)) return false;
	const auto* Town = GetWorld()->GetSubsystem<UTownWorldSubsystem>();
	return !Town || Town->TavernOpen(*this);
}

FTownApproach ATownWorldObject::BeginApproach(ATownNPCCharacter* User)
{
	PlanApproach(User);
	const bool bPrecise = InteractionKind() == ETownInteractionKind::TavernSeat;
	return {GetStandLocation(User), bPrecise ? 35.f : IsVacant() ? 55.f : 120.f, bPrecise};
}

void ATownWorldObject::ApproachFailed(ATownNPCCharacter* User)
{
	if (InteractionKind() != ETownInteractionKind::TavernSeat) return;
	const double Now = GetWorld()->GetTimeSeconds();
	for (auto It = RetryAfter.CreateIterator(); It; ++It)
		if (!It.Key().IsValid() || It.Value() <= Now) It.RemoveCurrent();
	RetryAfter.Add(User, Now + 5.);
}

bool ATownWorldObject::BeginInteraction(ATownNPCCharacter* User, FTownDuty Duty)
{
	if (!CanInteract(User, Duty)) return false;
	// Re-evaluate the stand after navigation. A different slot may have become free.
	const FVector Delta = User->GetActorLocation() - GetStandLocation(User);
	const double Tolerance = InteractionKind() == ETownInteractionKind::TavernSeat ? 60. : IsVacant() ? 130. : 185.;
	if (Delta.Size2D() > Tolerance || FMath::Abs(Delta.Z) > 150.)
	{
		ApproachFailed(User);
		return false;
	}
	if (!TryClaimSlotWithPriority(User, Duty)) return false;
	switch (InteractionKind())
	{
	case ETownInteractionKind::Forge:
		User->SetInteractionPose(ETownInteractionPose::Work);
		User->Gesture(13.f, -6.f);
		if (!GetWorldTimerManager().IsTimerActive(WorkTimer))
			GetWorldTimerManager().SetTimer(WorkTimer, this, &ThisClass::WorkPulse, .9f, true);
		break;
	case ETownInteractionKind::TavernSeat:
		User->SetInteractionPose(ETownInteractionPose::Sit);
		MarkSeatedNeedsService(User);
		User->Abilities->AddStateTag(TownTags::State_Seated);
		break;
	case ETownInteractionKind::Bed:
		User->SetInteractionPose(ETownInteractionPose::Sleep);
		break;
	default: break;
	}
	return true;
}

void ATownWorldObject::WorkPulse()
{
	for (const auto& Ref : Occupants)
		if (auto* NPC = Cast<ATownNPCCharacter>(Ref.Get())) NPC->Gesture(13.f, -6.f);
}

void ATownWorldObject::EndInteraction(ATownNPCCharacter* User)
{
	CancelApproach(User);
	ReleaseSlot(User);
}

bool ATownWorldObject::CanServe(AActor* Server, AActor* Guest) const
{
	return IsValid(Server) && IsValid(Guest) && NextGuest() == Guest &&
		FVector::Dist2D(Server->GetActorLocation(), Guest->GetActorLocation()) <= 240.f;
}

bool ATownWorldObject::TryServe(ATownNPCCharacter* Server, AActor* Guest)
{
	if (!CanServe(Server, Guest)) return false;
	CompleteService();
	return true;
}

bool ATownWorldObject::CanOperateDoor(bool bOpen) const
{
	return IsDoor() && InteractionKind() != ETownInteractionKind::Disabled && bIsDoorOpen != bOpen;
}

FVector ATownWorldObject::DoorApproach(AActor* User, int32 Attempt) const
{
	return GetStandLocation(User) - GetActorRightVector() * ((Attempt % 2) ? 100.f : 0.f);
}

bool ATownWorldObject::TryOperateDoor(ATownNPCCharacter* User, bool bOpen)
{
	if (!IsValid(User) || !CanOperateDoor(bOpen)) return false;
	const FVector Delta = User->GetActorLocation() - GetActorLocation();
	if (Delta.Size2D() > 260. || FMath::Abs(Delta.Z) > 150. ||
		FVector::DotProduct(Delta, GetActorForwardVector()) < 65.) return false;
	SetDoorOpen(bOpen);
	return true;
}

bool ATownWorldObject::IsDoor() const
{
	return bIsDoor || ObjectTag == TownTags::Interact_TavernDoor;
}

void ATownWorldObject::SyncTownState(const UTownEventBoxComponent* Box)
{
	const auto* RootBox = Box ? Box->RootBox() : nullptr;
	FTownPublicEvents State;
	State.bHasLocalEvents = IsValid(RootBox);
	if (State.bHasLocalEvents)
	{
		State.bBanditRaidActive = RootBox->bUnderAttack;
		State.Weather = RootBox->Weather;
	}
	if (State.bHasLocalEvents == PublicState.bHasLocalEvents &&
		State.bBanditRaidActive == PublicState.bBanditRaidActive && State.Weather == PublicState.Weather) return;
	PublicState = State;
	OnTownStateChanged(State);
}

void ATownWorldObject::BeginPlay()
{
	Super::BeginPlay();
	SyncVisualParts();
	if (IsDoor())
	{
		DoorPivot->SetRelativeRotation(FRotator(0, bIsDoorOpen ? DoorOpenYaw : 0.f, 0));
		UpdateDoorCollision(!bIsDoorOpen);
	}
	if (auto* Town = GetWorld()->GetSubsystem<UTownWorldSubsystem>()) Town->RegisterObject(this);
	Changed(TEXT("场景物就绪"));
}

void ATownWorldObject::EndPlay(const EEndPlayReason::Type Reason)
{
	GetWorldTimerManager().ClearTimer(DoorTimer);
	GetWorldTimerManager().ClearTimer(WorkTimer);
	if (auto* Town = GetWorld()->GetSubsystem<UTownWorldSubsystem>()) Town->UnregisterObject(this,Reason==EEndPlayReason::RemovedFromWorld);
	ReleaseAllSlots();
	Super::EndPlay(Reason);
}

int32 ATownWorldObject::FreeIndex(AActor* User) const
{
	int32 Free = INDEX_NONE;
	int32 Unplanned = INDEX_NONE;
	for (int32 I = 0; I < FMath::Max(1, MaxSlots); ++I)
	{
		if (Occupants.IsValidIndex(I) && Occupants[I].IsValid()) continue;
		if (Free == INDEX_NONE) Free = I;
		const auto* Planned = Approaches.Find(I);
		if (User && Planned && Planned->Get() == User) return I;
		if (Unplanned == INDEX_NONE && (!Planned || !Planned->IsValid())) Unplanned = I;
	}
	return Unplanned != INDEX_NONE ? Unplanned : Free;
}

void ATownWorldObject::PlanApproach(AActor* User)
{
	if (!IsValid(User) || (MaxSlots < 2 && InteractionKind() != ETownInteractionKind::TavernSeat)) return;
	const int32 Index = FreeIndex(User);
	if (Index != INDEX_NONE && !Approaches.FindRef(Index).IsValid()) Approaches.Add(Index, User);
}

void ATownWorldObject::CancelApproach(AActor* User)
{
	for (auto It = Approaches.CreateIterator(); It; ++It)
		if (!It.Value().IsValid() || It.Value().Get() == User) It.RemoveCurrent();
}

bool ATownWorldObject::IsVacant() const { return FreeIndex() != INDEX_NONE; }

bool ATownWorldObject::IsOccupiedBy(AActor* User) const
{
	return IsValid(User) && Occupants.Contains(User);
}

namespace
{
	bool PlayerClaim(const AActor* User)
	{
		const auto* Pawn = Cast<APawn>(User);
		return Pawn && Pawn->IsPlayerControlled();
	}

	FString ClaimantName(const AActor* User, bool bBrief = false)
	{
		if (PlayerClaim(User)) return TEXT("玩家");
		if (const auto* NPC = Cast<ATownNPCCharacter>(User))
		{
			if (bBrief) return TEXT("NPC · ") + NPC->Identity.DisplayName + TEXT(" / ") + NPC->InstanceId.ToString().Left(8);
			return NPC->Identity.DisplayName + TEXT("/") + NPC->InstanceId.ToString();
		}
		return GetNameSafe(User);
	}
}

FString ATownWorldObject::OccupancyReason(FNPCDecisionCause* Detail) const
{
	if (IsVacant()) return {};
	for (const auto& Slot : Occupants)
	{
		if (!Slot.IsValid()) continue;
		const FString Resource = DisplayName.IsEmpty() ? ObjectTag.ToString() : DisplayName;
		if (Detail) *Detail = {ClaimantName(Slot.Get(), true), TEXT("「") + Resource + TEXT("」已被占用")};
		return Resource + TEXT(" 被占用 · ") + ClaimantName(Slot.Get());
	}
	return {};
}

bool ATownWorldObject::OnDuty(const ATownNPCCharacter& NPC, FTownDuty Duty) const
{
	if (Duty.Row.IsNone()) return false;
	const auto* Town = GetWorld()->GetSubsystem<UTownWorldSubsystem>();
	const auto* Row = Town->GetDatabase().Schedules.Find(Duty.Row);
	if (!Row || Row->NPCId != NPC.NPCId || Duty.Choice < 0 || Duty.Choice >= Row->NumActivities() ||
		!TownTime::Contains(FMath::FloorToInt(Town->GetEnvironment().MinuteOfDay), Row->StartMinute, Row->EndMinute)) return false;
	const auto& Selected = Row->Activity(Duty.Choice);
	return !Selected.TargetBinding.IsNone() && Selected.TargetObjectTag == ObjectTag &&
		InstanceId.IsValid() && NPC.BindingIds.FindRef(Selected.TargetBinding) == InstanceId;
}

bool ATownWorldObject::CanClaim(AActor* User, FTownDuty Duty) const
{
	if (!IsValid(User)) return false;
	// Choose distinct tavern seats while walking. A reservation is not an occupant or an order.
	if (InteractionKind() == ETownInteractionKind::TavernSeat && !IsOccupiedBy(User))
	{
		const int32 Index = FreeIndex(User);
		const auto Planned = Approaches.FindRef(Index);
		return Index != INDEX_NONE && (!Planned.IsValid() || Planned.Get() == User);
	}
	if (IsOccupiedBy(User) || IsVacant()) return true;
	if (MaxSlots != 1 || !bAllowPreemption) return false;
	const auto* Other = Cast<ATownNPCCharacter>(Occupants[0].Get());
	if (!Other || PlayerClaim(Other)) return false;
	if (PlayerClaim(User)) return true;
	const auto* NPC = Cast<ATownNPCCharacter>(User);
	return NPC && OnDuty(*NPC, Duty) && !OnDuty(*Other, OccupantDuty);
}

bool ATownWorldObject::TryClaimSlotWithPriority(AActor* User, FTownDuty Duty)
{
	if (!CanClaim(User, Duty)) return false;
	if (IsOccupiedBy(User)) return true;
	if (!IsVacant())
	{
		// Commit the replacement before cleanup broadcasts. No vacancy is visible during handover.
		OccupantDuty = Duty;
		RemoveOccupant(Occupants[0].Get(), User);
		return IsOccupiedBy(User);
	}
	if (!TryClaimSlot(User)) return false;
	if (MaxSlots == 1 && IsOccupiedBy(User)) OccupantDuty = Duty;
	return IsOccupiedBy(User);
}

bool ATownWorldObject::TryClaimSlot(AActor* User)
{
	if (!IsValid(User)) return false;
	if (IsOccupiedBy(User)) return true;
	if (InteractionKind() == ETownInteractionKind::TavernSeat && !CanClaim(User)) return false;
	const int32 I = FreeIndex(User);
	if (I == INDEX_NONE) return PlayerClaim(User) && TryClaimSlotWithPriority(User);
	if (MaxSlots == 1) OccupantDuty = {};
	if (!Occupants.IsValidIndex(I)) Occupants.SetNum(I + 1);
	Approaches.Remove(I);
	Occupants[I] = User;
	Changed(TEXT("占用"));
	return true;
}

void ATownWorldObject::ReleaseSlot(AActor* User)
{
	RemoveOccupant(User, nullptr);
}

void ATownWorldObject::RemoveOccupant(AActor* User, AActor* Replacement)
{
	if (!User) return;
	const int32 I = Occupants.IndexOfByKey(User);
	if (I == INDEX_NONE) return;
	Occupants[I] = Replacement;
	if (!Replacement && MaxSlots == 1) OccupantDuty = {};
	Pending.Remove(User);
	ServedGuests.Remove(User);
	if (Replacement || !Occupants.ContainsByPredicate([](const auto& Ref){ return Ref.IsValid(); }))
		GetWorldTimerManager().ClearTimer(WorkTimer);
	if (auto* NPC = Cast<ATownNPCCharacter>(User))
	{
		if (NPC->GetInteractionPose() == ETownInteractionPose::Sit)
			NPC->Abilities->RemoveStateTag(TownTags::State_Seated);
		NPC->SetInteractionPose(ETownInteractionPose::Idle);
	}
	Changed(Replacement ? TEXT("工位交接") : TEXT("释放"));
	// A release may be initiated externally. Cancellation clears Active before calling back here.
	if (auto* NPC = Cast<ATownNPCCharacter>(User))
	{
		if (NPC->Abilities->IsInteractingWith(this))
		{
			if (Replacement)
			{
				const FString Resource = DisplayName.IsEmpty() ? ObjectTag.ToString() : DisplayName;
				const FString Priority = PlayerClaim(Replacement) ? TEXT("玩家优先") : TEXT("当班绑定优先");
				NPC->Scheduler->ReportFailure(Resource + TEXT(" 被抢占 · ") + ClaimantName(Replacement), false,
					{ClaimantName(Replacement, true), TEXT("抢占「") + Resource + TEXT("」（") + Priority + TEXT("）")});
			}
			NPC->Abilities->CancelCurrentAbility();
			NPC->Scheduler->RequestEvaluation(TEXT("离座或让位"));
		}
	}
}

void ATownWorldObject::ReleaseAllSlots()
{
	const auto Previous = Occupants;
	for (const auto& User : Previous)
		if (User.IsValid()) ReleaseSlot(User.Get());
	Occupants.Reset();
	Pending.Reset();
	ServedGuests.Reset();
	Approaches.Reset();
	Changed(TEXT("清空槽位"));
}

FVector ATownWorldObject::GetStandLocation(AActor* User) const
{
	// The frame's local +X points indoors. Never use the rotating leaf as a reference.
	if (IsDoor()) return GetActorLocation() + GetActorForwardVector() * DoorStandOffset;
	if (MaxSlots <= 1) return GetActorLocation();
	int32 Index = User ? Occupants.IndexOfByKey(User) : INDEX_NONE;
	if (Index == INDEX_NONE) Index = FMath::Max(0, FreeIndex(User));
	const float Radius = FMath::Max(100.f, 60.f / FMath::Sin(PI / MaxSlots));
	return GetActorLocation() + GetActorForwardVector().RotateAngleAxis(360.f * Index / MaxSlots, FVector::UpVector) * Radius;
}

AActor* ATownWorldObject::NextGuest() const
{
	for (const auto& Guest : Pending)
		if (Guest.IsValid() && IsOccupiedBy(Guest.Get())) return Guest.Get();
	return nullptr;
}

void ATownWorldObject::MarkSeatedNeedsService(AActor* Guest)
{
	if (!IsOccupiedBy(Guest) || Pending.Contains(Guest)) return;
	ServedGuests.Remove(Guest);
	Pending.Add(Guest);
	Changed(TEXT("顾客落座"));
}

void ATownWorldObject::CompleteService()
{
	if (AActor* Guest = NextGuest())
	{
		Pending.Remove(Guest);
		ServedGuests.AddUnique(Guest);
		Changed(TEXT("服务完成"));
	}
}

void ATownWorldObject::UpdateDoorCollision(bool bClosed)
{
	VisualMesh->SetCanEverAffectNavigation(false);
	VisualMesh->SetCollisionProfileName(bClosed ? TEXT("BlockAll") : TEXT("NoCollision"));
	VisualMesh->SetCollisionEnabled(bClosed ? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::NoCollision);
}

void ATownWorldObject::SetDoorOpen(bool bOpen)
{
	if (!IsDoor() || bIsDoorOpen == bOpen) return;
	bIsDoorOpen = bOpen;
	const auto* Registry = GetWorld()->GetSubsystem<UTownWorldSubsystem>();
	const auto* Record = Registry ? Registry->GetObjectIndex().Find(InstanceId) : nullptr;
	const auto* Venue = Record ? Registry->BoxFor(*Record) : nullptr;
	// Enabled venues clear only their own members when the last door closes.
	if (!bOpen && ObjectTag == TownTags::Interact_TavernDoor && (!Venue || Venue->RootBox()==Venue))
	{
		// An explicit interaction override may give an ordinary prop seating behavior.
		for (TActorIterator<ATownWorldObject> It(GetWorld()); It; ++It)
			if (It->InteractionKind() == ETownInteractionKind::TavernSeat)
				if (auto* Town = GetWorld()->GetSubsystem<UTownWorldSubsystem>(); !Town ||
					(Town->SameVenue(*this, **It) && !Town->TavernOpen(**It))) It->ReleaseAllSlots();
	}
	// The 334 cm leaf sweeps through the operator and across the path to the east seats.
	// Never push a capsule with the moving leaf. Restore the blocker at the closed pose.
	UpdateDoorCollision(false);
	GetWorldTimerManager().SetTimer(DoorTimer, this, &ThisClass::AnimateDoor, 1.f / 60.f, true);
	Changed(bOpen ? TEXT("开门") : TEXT("关门"));
}

void ATownWorldObject::AnimateDoor()
{
	const float Goal = bIsDoorOpen ? DoorOpenYaw : 0.f;
	const float Yaw = FMath::FInterpConstantTo(DoorPivot->GetRelativeRotation().Yaw, Goal, 1.f / 60.f, 160.f);
	DoorPivot->SetRelativeRotation(FRotator(0, Yaw, 0));
	if (FMath::IsNearlyEqual(Yaw, Goal))
	{
		GetWorldTimerManager().ClearTimer(DoorTimer);
		if (!bIsDoorOpen) UpdateDoorCollision(true);
	}
}

void ATownWorldObject::Changed(const TCHAR* Event)
{
	int32 OccupiedCount=0;
	for (const auto& User : Occupants) if (User.IsValid()) ++OccupiedCount;
	const bool bOccupied=OccupiedCount>0;
	bNeedsService = NextGuest() != nullptr;
	bServed = !bNeedsService && ServedGuests.ContainsByPredicate([](const auto& Guest) { return Guest.IsValid(); });
	if (auto* Label = Cast<UEcoOverheadTagWidget>(LabelWidget->GetUserWidgetObject()))
	{
		FString Status;
		if (IsDoor()) Status = bIsDoorOpen ? TEXT("营业中") : TEXT("已打烊");
		else if (InteractionKind() == ETownInteractionKind::Forge) Status = bOccupied ? TEXT("占用中") : TEXT("空闲");
		else if (InteractionKind() == ETownInteractionKind::TavernSeat)
			Status = bNeedsService ? TEXT("待服务") : bServed ? TEXT("已服务") : TEXT("空闲");
		Label->UpdateTag(FText::FromString(DisplayName), FText::FromString(Status), FText::GetEmpty(),
			bNeedsService ? FLinearColor(1.f, .55f, .1f) : FLinearColor(.2f, .85f, .65f));
	}
	if (auto* Town = GetWorld()->GetSubsystem<UTownWorldSubsystem>())
	{
		Town->UpdateOccupancy(this,OccupiedCount);
		Town->ObjectChanged(*this, DisplayName + TEXT(" · ") + Event);
	}
}

void ATownWorldObject::PostActorCreated()
{
	Super::PostActorCreated();
	if (!InstanceId.IsValid()) InstanceId = FGuid::NewGuid();
}

#if WITH_EDITOR
void ATownWorldObject::GetActorDescProperties(FPropertyPairsMap& Properties) const
{
	Super::GetActorDescProperties(Properties);
	if (IsTemplate() || !InstanceId.IsValid()) return;
	// Stored by World Partition on each external actor save. Indexing never loads a cell.
	if (EventBinding.Mode==ETownEventMode::None) Properties.AddProperty("Town.EventsOff",FName("1"));
	if (EventBinding.Mode==ETownEventMode::Manual) Properties.AddProperty("Town.Manager",FName(*EventBinding.PlaceId.ToString()));
	Properties.AddProperty("Town.Id",FName(*InstanceId.ToString()));
	Properties.AddProperty("Town.Type",ObjectTag.GetTagName());
	Properties.AddProperty("Town.Owner",OwnerTag.GetTagName());
	Properties.AddProperty("Town.Key",BindingKey);
	Properties.AddProperty("Town.Stand",FName(*GetStandLocation(nullptr).ToString()));
	Properties.AddProperty("Town.Capacity",FName(*FString::FromInt(MaxSlots)));
	if (InteractionKind()==ETownInteractionKind::Disabled) Properties.AddProperty("Town.Disabled");
}

void ATownWorldObject::PostEditImport()
{
	Super::PostEditImport();
	BindingKey=NAME_None;
	bDerivedInstanceId=false;
	InstanceId = FGuid::NewGuid();
}
#endif
