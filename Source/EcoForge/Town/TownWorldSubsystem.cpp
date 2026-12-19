#include "TownWorldSubsystem.h"
#include "NPCBehaviorScheduler.h"
#include "TownNPCCharacter.h"
#include "TownArea.h"
#include "TownEventBox.h"
#include "TownNPCSpawner.h"
#include "TownTags.h"
#include "TownWorldObject.h"
#include "EcoForgeGameMode.h"
#include "Ecology/EcoWeatherVisuals.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#if WITH_EDITOR
#include "Editor.h"
#endif
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "TimerManager.h"

bool UTownWorldSubsystem::DoesSupportWorldType(EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UTownWorldSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	UWorld* Source=&InWorld;
#if WITH_EDITOR
	auto* EditorWorld=GEditor && InWorld.WorldType==EWorldType::PIE ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (EditorWorld && UTownObjectCatalog::PackageName(*EditorWorld)==UTownObjectCatalog::PackageName(InWorld))
		Source=EditorWorld;
#endif
	auto Snapshot=UTownObjectCatalog::Assemble(*Source,Source!=&InWorld);
	CatalogConflicts=MoveTemp(Snapshot.Conflicts);
	for (const auto& Row : Snapshot.Records)
	{
		ObjectIndex.Put(Row);
		// Only use legacy name-only recovery for unambiguous WP actors.
		if (auto* Existing=AuthoredIds.Find(Row.ActorName)) Existing->Invalidate();
		else AuthoredIds.Add(Row.ActorName,Row.Id);
	}
	for (auto& A : Snapshot.Layout.Areas)
		if (A.IsTown() || A.IsShop())
		{
			Places.bHasPlaces=true;
			if (A.HasEvents())
			{
				bUsesPlacesForEvents=bUsesBoxes=true;
				// A venue that has never streamed in must not promote its subscribers to town scope.
				Places.Missing.Add(A.PlaceId,{A.Transform,A.Extent});
			}
			CatalogAreas.Add(A.PlaceId,MoveTemp(A));
		}
	// Seed all available bounds once. BeginPlay of N areas should not reclassify all objects N times.
	for (TActorIterator<ATownArea> It(&InWorld); It; ++It) Areas.AddUnique(*It);
	if (!Areas.IsEmpty() || !CatalogAreas.IsEmpty()) RebuildPlaces();
	// Actor BeginPlay registers the scene anchors after the subsystem callback.
	InWorld.GetTimerManager().SetTimerForNextTick(this, &ThisClass::StartTown);
}

void UTownWorldSubsystem::StartTown()
{
	UWorld* World = GetWorld();
	if (!World) return;
	const auto* Mode = World->GetAuthGameMode<AEcoForgeGameMode>();
	if (World->GetNetMode() != NM_DedicatedServer && (!Mode || Mode->bEnableWeatherVisuals))
	{
		TActorIterator<AEcoWeatherVisuals> Existing(World);
		if (!Existing)
		{
			FActorSpawnParameters Params;
			Params.ObjectFlags |= RF_Transient;
			World->SpawnActor<AEcoWeatherVisuals>(Params);
		}
	}
	if (World->GetNetMode() != NM_Client) ReloadTownDatabase();
}

void UTownWorldSubsystem::Deinitialize()
{
	Areas.Reset();
	OnBoxesChanged.Clear();
	EventBoxes.Reset();
	PlaceBoxes.Reset();
	OnWorldEvent.Clear();
	OnBindingChanged.Clear();
	OnEnvironmentChanged.Clear();
	Objects.Reset();
	ObjectIndex=FTownObjectIndex();
	CatalogAreas.Reset();
	ObjectLayout.Areas.Reset();
	CatalogConflicts.Reset();
	AuthoredIds.Reset();
	Instances.Reset();
	Spawned.Reset();
	NPCs.Reset();
	Database = FTownDatabase();
	LoadedTownTables.Reset();
	Super::Deinitialize();
}

bool UTownWorldSubsystem::ReloadTownDatabase()
{
	const auto* Mode = GetWorld()->GetAuthGameMode<AEcoForgeGameMode>();
	if (!Mode) Mode = GetDefault<AEcoForgeGameMode>();
	// The importer commits the slot on the GameMode CDO, including during PIE.
	const auto* Defaults = Mode->GetClass()->GetDefaultObject<AEcoForgeGameMode>();
	const auto& Ref = Defaults->ActiveTownMasterTable;
	const FString Package = Ref.ToSoftObjectPath().GetLongPackageName();
	TArray<TObjectPtr<UDataTable>> NewTables;
	FTownDatabase Candidate;
	FString Error;
	UDataTable* Master = nullptr;
	bool bPreview = false;
	if (Ref.IsValid() || (!Package.IsEmpty() && FPackageName::DoesPackageExist(Package))) Master = Ref.LoadSynchronous();
#if WITH_EDITOR
	else if (Package == TEXT("/Game/EcoForge/DataTown/SlotA/DT_NPCMaster"))
	{
		Master = FTownDatabase::ImportGolden(NewTables, Error);
		bPreview = true;
	}
#endif
	if (!Master || !Candidate.Load(Master, NewTables, Error))
	{
		Env.DatabaseError = Error.IsEmpty() ? TEXT("主表加载失败 / ") + Ref.ToString() : Error;
		UE_LOG(LogTemp, Error, TEXT("%s"), *Env.DatabaseError);
		return false;
	}

	for (const auto& RefNPC : NPCs)
		if (RefNPC.IsValid()) RefNPC->Destroy();
	NPCs.Reset();
	Spawned.Reset();
	LoadedTownTables = MoveTemp(NewTables);
	Database = MoveTemp(Candidate);
	Env.DatabaseError.Reset();
	Env.ActiveBatchSlot = FPaths::GetCleanFilename(FPaths::GetPath(Package));
	if (bPreview) Env.ActiveBatchSlot += TEXT(" · JSON 预览");
#if WITH_EDITOR
	if (bPreview && Mode->bPreviewMissingTownObjects && Objects.IsEmpty())
		ATownNPCSpawner::PreviewAnchors(*this);
#endif
	SpawnRoster();
	NotifyWorldEvent(TEXT("四表重载"));
	return true;
}

void UTownWorldSubsystem::SpawnAllTownNPCs()
{
	NPCs.RemoveAll([](const auto& Ref) { return !Ref.IsValid(); });
	if (NPCs.IsEmpty() && !Database.Masters.IsEmpty()) SpawnRoster();
}

void UTownWorldSubsystem::SpawnRoster()
{
	// Definitions are a catalog. Only the level author controls population.
	for (TActorIterator<ATownNPCSpawner> It(GetWorld()); It; ++It)
	{
		if (!It->NPCId.IsNone() && !Database.FindIdentity(It->NPCId))
		{
			UE_LOG(LogTemp, Warning, TEXT("%s: unknown NPCId %s, skipping spawn"),
				*It->GetName(), *It->NPCId.ToString());
			continue;
		}
		if (auto* Character=It->SpawnAssigned(*this,NPCs)) Spawned.Add(*It,Character);
	}

	// Start schedulers only after all NPCs are spawned so sight/combat sees the full roster.
	for (const auto& Ref : NPCs)
		if (Ref.IsValid()) Ref->Scheduler->Start();
}

void UTownWorldSubsystem::RegisterEventBox(ATownEventBox* Box)
{
	if (!IsValid(Box) || EventBoxes.Contains(Box)) return;
	bUsesBoxes = true;
	Box->Events->bUnderAttack = Box->bUnderAttack;
	Box->Events->Weather = Box->Weather;
	EventBoxes.Add(Box);
	if (!bUsesPlacesForEvents) OnBoxesChanged.Broadcast();
}

void UTownWorldSubsystem::UnregisterEventBox(ATownEventBox* Box)
{
	EventBoxes.Remove(Box);
	if (SelectedBox == Box->Events.Get()) SelectedBox.Reset();
	if (!bUsesPlacesForEvents && !GetWorld()->bIsTearingDown) OnBoxesChanged.Broadcast();
}

UTownEventBoxComponent* UTownWorldSubsystem::BoxFor(ULevel* Level) const
{
	if (!Level || bUsesPlacesForEvents) return nullptr;
	UTownEventBoxComponent* Found = nullptr;
	for (const auto& Ref : EventBoxes)
		if (Ref.IsValid() && ATownEventBox::SourceLevel(*Ref.Get()) == Level)
		{
			if (Found) return nullptr;
			Found = Ref->Events;
		}
	return Found;
}

UTownEventBoxComponent* UTownWorldSubsystem::BoxFor(const ATownNPCCharacter& NPC) const
{
	if (NPC.EventBinding.Mode == ETownEventMode::None) return nullptr;
	if (!bUsesPlacesForEvents)
		return NPC.EventBinding.Mode == ETownEventMode::Automatic ? BoxFor(NPC.BirthLevel.Get()) : nullptr;
	return PlaceBoxes.FindRef(NPC.HomeMembership(Places).Direct()).Get();
}

UTownEventBoxComponent* UTownWorldSubsystem::BoxFor(const FTownObjectRecord& Record) const
{
	if (!bUsesPlacesForEvents || Record.EventBinding.Mode == ETownEventMode::None) return nullptr;
	return PlaceBoxes.FindRef(Record.Membership.Direct()).Get();
}

void UTownWorldSubsystem::ObjectChanged(ATownWorldObject& Object, const FString& Cause, bool bRemoved)
{
	if (GetWorld()->bIsTearingDown || Object.EventBinding.Mode==ETownEventMode::None) return;
	if (!bUsesPlacesForEvents)
	{
		if (Object.EventBinding.Mode==ETownEventMode::Automatic) NotifyWorldEvent(Cause);
		return;
	}
	if (!bRemoved && FindInstance(Object.InstanceId) != &Object) return;
	if (const auto* Record = ObjectIndex.Find(Object.InstanceId))
		if (auto* Box = BoxFor(*Record)) Box->ObjectChanged(Object,Cause,bRemoved);
}

void UTownWorldSubsystem::SendLocalEvent(const ATownNPCCharacter& NPC, const FString& Cause)
{
	if (auto* Box = BoxFor(NPC)) Box->OnChanged.Broadcast(Cause);
	else if (!bUsesBoxes && NPC.EventBinding.Mode==ETownEventMode::Automatic) NotifyWorldEvent(Cause);
}

TArray<UTownEventBoxComponent*> UTownWorldSubsystem::TownBoxes() const
{
	TArray<UTownEventBoxComponent*> Roots;
	if (bUsesPlacesForEvents)
	{
		for (const auto& Ref : Areas)
			if (Ref.IsValid() && Ref->IsTown() && PlaceBoxes.FindRef(Ref->PlaceId).Get()==Ref->Events.Get())
				Roots.Add(Ref->Events.Get());
	}
	else
	{
		for (const auto& Ref : EventBoxes)
			if (Ref.IsValid() && BoxFor(ATownEventBox::SourceLevel(*Ref.Get())) == Ref->Events.Get())
				Roots.Add(Ref->Events.Get());
	}
	return Roots;
}

UTownEventBoxComponent* UTownWorldSubsystem::GMBox() const
{
	const auto Roots = TownBoxes();
	if (SelectedBox.IsValid() && Roots.Contains(SelectedBox.Get())) return SelectedBox.Get();
	return Roots.IsEmpty() ? nullptr : Roots[0];
}

void UTownWorldSubsystem::CycleEventBox()
{
	const auto Roots = TownBoxes();
	if (!Roots.IsEmpty()) SelectedBox = Roots[(Roots.IndexOfByKey(GMBox())+1)%Roots.Num()];
}

FTownWorldEnvState UTownWorldSubsystem::EnvironmentFor(const UTownEventBoxComponent* Box) const
{
	auto Local = Env;
	static_cast<FTownPublicEvents&>(Local) = PublicEventsFor(Box);
	if (bUsesPlacesForEvents)
	{
		const auto* Root = Box ? Box->RootBox() : nullptr;
		Local.bTavernDoorOpen = Root && Root->IsOpen();
		Local.bManualDoor = Root && Root->bManualDoor;
	}
	return Local;
}

FTownPublicEvents UTownWorldSubsystem::PublicEventsFor(const UTownEventBoxComponent* Box) const
{
	FTownPublicEvents Local = Env;
	if (!bUsesBoxes) return Local;
	const auto* Root = IsValid(Box) ? Box->RootBox() : nullptr;
	Local.bHasLocalEvents = IsValid(Root);
	Local.bBanditRaidActive = Root && Root->bUnderAttack;
	if (Root) Local.Weather = Root->Weather;
	return Local;
}

FString UTownWorldSubsystem::EventLabel(const UTownEventBoxComponent* Box) const
{
	if (IsValid(Box)) return Box->Label();
	return bUsesBoxes ? TEXT("无事件归属或目标未加载") : TEXT("全图兼容模式");
}

void UTownWorldSubsystem::RegisterArea(ATownArea* Area)
{
	if (!IsValid(Area) || Areas.Contains(Area)) return;
	Areas.Add(Area);
	RebuildPlaces();
}

void UTownWorldSubsystem::UnregisterArea(ATownArea* Area, bool bStreamedOut)
{
	Areas.Remove(Area);
	// Preserve authored boundaries and event owners, not temporary runtime volumes.
	if (bStreamedOut && (CatalogAreas.Contains(Area->PlaceId) || Area->HasEvents()))
		CatalogAreas.Add(Area->PlaceId,FTownAreaRecord::Capture(*Area));
	else
	{
		CatalogAreas.Remove(Area->PlaceId);
		Places.Missing.Remove(Area->PlaceId);
	}
	if (Area->HasEvents())
	{
		Area->Events->ResetLinks();
		if (bStreamedOut) Places.RememberMissing(*Area);
	}
	if (!GetWorld()->bIsTearingDown) RebuildPlaces();
}

TOptional<bool> UTownWorldSubsystem::IsInsideArea(const FVector& Location, FGameplayTag Tag) const
{
	TOptional<bool> Result; // No authored bounds is unknown, even for an inverted test.
	for (const auto& Ref : Areas)
	{
		const auto* Area = Ref.Get();
		if (!Area || !Area->AreaTags.HasTag(Tag)) continue;
		if (Area->Contains(Location)) return true;
		// A tavern is in town, but its boundary alone cannot define the outer town boundary.
		if (Area->AreaTags.HasTagExact(Tag)) Result = false;
	}
	return Result;
}

void UTownWorldSubsystem::RegisterSpawner(ATownNPCSpawner* Marker)
{
	// Initial map actors precede StartTown. A later streamed marker joins the existing roster.
	if (!IsValid(Marker) || Database.Masters.IsEmpty() || Spawned.FindRef(Marker).IsValid() ||
		GetWorld()->GetNetMode()==NM_Client || GetWorld()->bIsTearingDown) return;
	if (auto* NPC=Marker->SpawnAssigned(*this,NPCs))
	{
		Spawned.Add(Marker,NPC);
		NPC->Scheduler->Start();
	}
}

void UTownWorldSubsystem::UnregisterSpawner(ATownNPCSpawner* Marker)
{
	TWeakObjectPtr<ATownNPCCharacter> Character;
	if (!Spawned.RemoveAndCopyValue(Marker,Character)) return;
	NPCs.Remove(Character);
	if (Character.IsValid() && !GetWorld()->bIsTearingDown)
	{
		Character->Scheduler->Stop();
		Character->Destroy();
	}
}

void UTownWorldSubsystem::RegisterObject(ATownWorldObject* Object)
{
	if (!IsValid(Object) || !Object->ObjectTag.IsValid()) return;
	// Legacy placements without serialized GUIDs may move to another package during partition cooking.
	if (Object->bDerivedInstanceId)
		if (const auto* Authored=AuthoredIds.Find(Object->GetFName()); Authored && Authored->IsValid()) Object->InstanceId=*Authored;
	if (CatalogConflicts.Contains(Object->InstanceId)) return;
	Objects.FindOrAdd(Object->ObjectTag).AddUnique(Object);
	Instances.FindOrAdd(Object->InstanceId).AddUnique(Object);
	IndexRecord(FTownObjectRecord::Capture(*Object));
	OnBindingChanged.Broadcast();
	ObjectChanged(*Object,TEXT("场景登记"));
	if (const auto* Row = ObjectIndex.Find(Object->InstanceId)) Object->SyncTownState(BoxFor(*Row));
}

void UTownWorldSubsystem::UnregisterObject(ATownWorldObject* Object,bool bStreamedOut)
{
	if (!Object) return;
	auto Remove=[Object](auto& Index,const auto& Key){
		if (auto* List=Index.Find(Key))
		{
			List->RemoveAll([Object](const auto& Weak){return !Weak.IsValid() || Weak.Get()==Object;});
			if (List->IsEmpty()) Index.Remove(Key);
		}
	};
	if (bUsesPlacesForEvents) ObjectChanged(*Object,TEXT("场景移除"),true);
	Remove(Objects,Object->ObjectTag);
	Remove(Instances,Object->InstanceId);
	if (auto* Remaining=FindInstance(Object->InstanceId)) IndexRecord(FTownObjectRecord::Capture(*Remaining));
	else if (bStreamedOut)
	{
		// Registration already captured the authored identity and scope. Never persist
		// live reservations, or reclassify against a half-unloaded set of Places.
		if (ObjectIndex.Find(Object->InstanceId)) ObjectIndex.SetOccupancy(Object->InstanceId,0);
		else IndexRecord(FTownObjectRecord::Capture(*Object));
	}
	else ObjectIndex.Remove(Object->InstanceId);
	OnBindingChanged.Broadcast();
	if (!GetWorld()->bIsTearingDown) Object->SyncTownState(nullptr);
	if (!bUsesPlacesForEvents) NotifyWorldEvent(TEXT("场景移除"));
}

void UTownWorldSubsystem::RebuildPlaces()
{
	// Once areas have been authored, streaming out the last one cannot widen a search.
	Places.Areas.Reset();
	Places.Layout.Areas.Reset();
	++Places.Revision;
	TSet<FGuid> LiveAreas;
	for (const auto& Ref : Areas)
		if (Ref.IsValid() && !CatalogConflicts.Contains(Ref->PlaceId))
		{
			LiveAreas.Add(Ref->PlaceId);
			Places.Add(Ref.Get());
		}
	ObjectLayout=Places.Layout;
	for (const auto& Pair : CatalogAreas)
		if (!LiveAreas.Contains(Pair.Key)) ObjectLayout.Areas.Add(Pair.Value);
	if (Places.bHasPlaces) ObjectIndex.UpdatePlaces(ObjectLayout);

	// Keep global fallback off even if the last event Place streams out.
	PlaceBoxes.Reset();
	for (const auto& Ref : Places.Areas)
	{
		auto* Area = Ref.Get();
		Area->Events->ResetLinks();
		if (!Area->HasEvents()) continue;
		bUsesPlacesForEvents = bUsesBoxes = true;
		if (Area->IsTown() && Places.Find(Area->PlaceId) == Area)
			PlaceBoxes.Add(Area->PlaceId,Area->Events.Get());
	}
	if (!bUsesPlacesForEvents) return;
	for (const auto& Ref : Places.Areas)
	{
		auto* Area = Ref.Get();
		if (!Area->IsShop() || Places.Find(Area->PlaceId)!=Area) continue;
		auto* Root = PlaceBoxes.FindRef(Places.ParentOf(*Area)).Get();
		if (!Root) continue;
		if (Area->HasEvents()) Area->Events->AttachToTown(*Root);
		PlaceBoxes.Add(Area->PlaceId,Area->HasEvents() ? Area->Events.Get() : Root);
	}
	// Synchronize live doors before any late subscriber reads its first snapshot.
	TArray<FGuid> LiveIds;
	Instances.GenerateKeyArray(LiveIds);
	for (const auto& Id : LiveIds)
		if (auto* Object = FindInstance(Id))
			if (const auto* Row = ObjectIndex.Find(Id))
				if (auto* Box = BoxFor(*Row)) Box->ObjectChanged(*Object, FString(), false, true);
	for (const auto& Id : LiveIds)
		if (auto* Object = FindInstance(Id))
			if (const auto* Row = ObjectIndex.Find(Id)) Object->SyncTownState(BoxFor(*Row));
	OnBoxesChanged.Broadcast();
}

void UTownWorldSubsystem::IndexRecord(FTownObjectRecord Record)
{
	if (Places.bHasPlaces) Record.Membership = ObjectLayout.Resolve(Record.Location,Record.EventBinding);
	ObjectIndex.Put(Record);
}

ETownTargetScope UTownWorldSubsystem::ResolveScope(FGameplayTag Ability, FGameplayTag Target, ETownTargetScope Override) const
{
	if (const auto* Def = Database.Abilities.Find(Ability))
		return Def->ScopeFor(Target,Override,Places.bHasPlaces);
	return Override == ETownTargetScope::Inherit ? ETownTargetScope::Automatic : Override;
}

namespace
{
	struct FTownRange
	{
		ETownTargetScope Scope;
		FTownMembership Origin;
		FTownRange(const FTownPlaces& Places, const ATownNPCCharacter* NPC, ETownTargetScope Mode) : Scope(Mode)
		{
			if (NPC && Restricted()) Origin = Scope == ETownTargetScope::CurrentPlace ?
				Places.At(NPC->GetActorLocation()) : NPC->HomeMembership(Places);
		}
		FGuid Group() const
		{
			if (Origin.bConflict || !Origin.Town.IsValid()) return {};
			return Scope == ETownTargetScope::HomeTown ? Origin.Town : Origin.Place;
		}
		bool Restricted() const { return Scope != ETownTargetScope::Automatic && Scope != ETownTargetScope::Inherit; }
		bool Matches(const FTownMembership& Other) const
		{
			if (!Restricted()) return true;
			if (Origin.bConflict || Other.bConflict || !Origin.Town.IsValid() || Origin.Town != Other.Town) return false;
			return Scope == ETownTargetScope::HomeTown || (Origin.Place.IsValid() && Origin.Place == Other.Place);
		}
	};
}

namespace
{
	bool InSameShop(const FTownObjectRecord* A, const FTownObjectRecord* B)
	{
		if (!A || !B) return false;
		const auto& X = A->Membership;
		const auto& Y = B->Membership;
		return !X.bConflict && !Y.bConflict && X.Place.IsValid() && X.Place == Y.Place && X.Town == Y.Town;
	}
}

bool UTownWorldSubsystem::SameVenue(const ATownWorldObject& Door, const ATownWorldObject& Seat) const
{
	return !Places.bHasPlaces || InSameShop(ObjectIndex.Find(Door.InstanceId),ObjectIndex.Find(Seat.InstanceId));
}

bool UTownWorldSubsystem::TavernOpen(const ATownWorldObject& Seat) const
{
	if (const auto* Row = ObjectIndex.Find(Seat.InstanceId)) return TavernOpen(*Row);
	return !Places.bHasPlaces && (!Objects.Contains(TownTags::Interact_TavernDoor) || Env.bTavernDoorOpen);
}

bool UTownWorldSubsystem::TavernOpen(const FTownObjectRecord& Seat) const
{
	if (!Places.bHasPlaces)
	{
		const auto* Doors = Objects.Find(TownTags::Interact_TavernDoor);
		if (!Doors) return true;
		for (const auto& Ref : *Doors) if (Ref.IsValid() && Ref->bIsDoorOpen) return true;
		return false;
	}
	if (const auto* Doors = ObjectIndex.InArea(TownTags::Interact_TavernDoor, Seat.Membership.Place))
		for (const auto& Id : *Doors)
			if (const auto* Door = FindInstance(Id); Door && Door->bIsDoorOpen && InSameShop(ObjectIndex.Find(Id),&Seat))
				return true;
	return false;
}

TArray<ATownWorldObject*> UTownWorldSubsystem::FindObjects(FGameplayTag Tag, FGameplayTag OwnerFilter,
	const ATownNPCCharacter* NPC, ETownTargetScope Scope) const
{
	const FTownRange Range(Places, NPC, Scope);
	TArray<ATownWorldObject*> Result;
	if (Range.Restricted())
	{
		if (const auto* Group = ObjectIndex.InArea(Tag,Range.Group()))
			for (const auto& Id : *Group)
				if (auto* O = FindInstance(Id); O && (!OwnerFilter.IsValid() || OwnerFilter == O->OwnerTag) &&
					Range.Matches(ObjectIndex.Find(Id)->Membership)) Result.Add(O);
	}
	else if (const auto* List = Objects.Find(Tag))
		for (const auto& Ref : *List)
			if (Ref.IsValid() && (!OwnerFilter.IsValid() || OwnerFilter == Ref->OwnerTag)) Result.Add(Ref.Get());
	Result.Sort([](const ATownWorldObject& A, const ATownWorldObject& B)
	{
		return A.SequenceIndex == B.SequenceIndex ? A.GetFName().LexicalLess(B.GetFName()) : A.SequenceIndex < B.SequenceIndex;
	});
	return Result;
}

void UTownWorldSubsystem::NotifyWorldEvent(const FString& Cause)
{
	if (!bUsesPlacesForEvents)
	{
		Env.bTavernDoorOpen = false;
		for (auto* Door : FindObjects(TownTags::Interact_TavernDoor)) Env.bTavernDoorOpen |= Door->bIsDoorOpen;
	}
	OnWorldEvent.Broadcast(Cause);
}

void UTownWorldSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!Env.bClockPaused)
	{
		const float Minute = Env.MinuteOfDay + DeltaTime * Env.TimeScaleMinutesPerSec;
		// Direct GM time edits stay on this day. Only real rollovers start a new draw.
		if (Minute >= 1440.f && FMath::IsFinite(Minute)) Env.DayIndex += FMath::FloorToInt(Minute / 1440.f);
		AdvanceClock(Minute);
	}
}

TStatId UTownWorldSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UTownWorldSubsystem, STATGROUP_Tickables);
}

void UTownWorldSubsystem::AdvanceClock(float Minute)
{
	if (!FMath::IsFinite(Minute)) return;
	const int32 Before = FMath::FloorToInt(Env.MinuteOfDay);
	Env.MinuteOfDay = FMath::Fmod(Minute, 1440.f);
	if (Env.MinuteOfDay < 0.f) Env.MinuteOfDay += 1440.f;
	if (Before != FMath::FloorToInt(Env.MinuteOfDay))
	{
		OnEnvironmentChanged.Broadcast(Env);
		OnWorldEvent.Broadcast(TEXT("时钟"));
	}
}

void UTownWorldSubsystem::ToggleTavernDoor()
{
	const auto Doors = FindObjects(TownTags::Interact_TavernDoor);
	if (Doors.IsEmpty()) return;
	// Keep the innkeeper from immediately reversing a manual collision test.
	auto* Root = GMBox();
	if (bUsesPlacesForEvents && !Root) return;
	if (bUsesPlacesForEvents) Root->bManualDoor = true;
	else Env.bManualDoor = true;
	const bool bOpen = !EnvironmentFor(Root).bTavernDoorOpen;
	for (auto* Door : Doors)
	{
		if (bUsesPlacesForEvents)
		{
			const auto* Row = ObjectIndex.Find(Door->InstanceId);
			const auto* Box = Row ? BoxFor(*Row) : nullptr;
			if (!Box || Box->RootBox() != Root) continue;
		}
		Door->SetDoorOpen(bOpen);
	}
}

void UTownWorldSubsystem::ResumeDoorSchedule()
{
	if (bUsesPlacesForEvents)
	{
		if (auto* Root = GMBox(); Root && Root->bManualDoor)
		{
			Root->bManualDoor = false;
			Root->PublicChange(TEXT("酒馆恢复自动管理"));
		}
		return;
	}
	if (!Env.bManualDoor) return;
	Env.bManualDoor = false;
	NotifyWorldEvent(TEXT("酒馆恢复自动管理"));
}

void UTownWorldSubsystem::SetMinuteOfDay(float Minute)
{
	ResumeDoorSchedule();
	AdvanceClock(Minute);
}
void UTownWorldSubsystem::SetClockPaused(bool bPaused) { Env.bClockPaused = bPaused; }
void UTownWorldSubsystem::SetTimeScale(float MinutesPerSecond)
{
	if (FMath::IsFinite(MinutesPerSecond)) Env.TimeScaleMinutesPerSec = FMath::Max(0.f, MinutesPerSecond);
}

void UTownWorldSubsystem::StartBanditRaid()
{
	if (bUsesBoxes) { if (auto* Box = GMBox()) Box->SetUnderAttack(true); return; }
	if (Env.bBanditRaidActive) return;
	Env.bBanditRaidActive = true;
	NotifyWorldEvent(TEXT("强盗袭击"));
}

void UTownWorldSubsystem::StopBanditRaid()
{
	if (bUsesBoxes) { if (auto* Box = GMBox()) Box->SetUnderAttack(false); return; }
	if (!Env.bBanditRaidActive) return;
	Env.bBanditRaidActive = false;
	NotifyWorldEvent(TEXT("袭击结束"));
}

void UTownWorldSubsystem::ToggleBanditRaid()
{
	if (PublicEventsFor(GMBox()).bBanditRaidActive) StopBanditRaid();
	else StartBanditRaid();
}

void UTownWorldSubsystem::SetWeather(ETownWeatherType Weather)
{
	for (auto* Root : TownBoxes()) Root->SetLocalWeather(Weather);
	if (Env.Weather == Weather) return;
	Env.Weather = Weather;
	OnEnvironmentChanged.Broadcast(Env);
	if (!bUsesBoxes) OnWorldEvent.Broadcast(TEXT("天气变化"));
}

void UTownWorldSubsystem::CycleWeather()
{
	SetWeather(static_cast<ETownWeatherType>((static_cast<int32>(Env.Weather) + 1) % 3));
}

void UTownWorldSubsystem::NextDay()
{
	++Env.DayIndex;
	OnEnvironmentChanged.Broadcast(Env);
	OnWorldEvent.Broadcast(TEXT("次日同刻"));
}

void UTownWorldSubsystem::CycleTimeOfDay()
{
	for (int32 Minute : { 420, 600, 1050, 1290, 1350 })
		if (Minute > Env.MinuteOfDay) return SetMinuteOfDay(Minute);
	++Env.DayIndex;
	SetMinuteOfDay(420);
}

namespace
{
ATownWorldObject* UniqueLoadedObject(const TArray<TWeakObjectPtr<ATownWorldObject>>* List,FString* Error)
{
	ATownWorldObject* Result=nullptr;
	if (List)
		for (const auto& Ref : *List)
			if (auto* Object=Ref.Get())
			{
				if (Result)
				{
					if (Error) *Error=TEXT("绑定冲突");
					return nullptr;
				}
				Result=Object;
			}
	if (Error && !Result) *Error=TEXT("等待绑定目标加载");
	return Result;
}
}

ATownWorldObject* UTownWorldSubsystem::FindInstance(FGuid Id,FString* Error) const
{
	auto* Result=UniqueLoadedObject(Instances.Find(Id),Error);
	if (!Result && Error) *Error+=TEXT(" ")+Id.ToString();
	return Result;
}

ATownWorldObject* UTownWorldSubsystem::FindAddress(FName Address,FString* Error) const
{
	FString Problem;
	const FGuid Id=ObjectIndex.ByAddress(Address,Problem);
	if (Id.IsValid()) return FindInstance(Id,Error);
	if (Error) *Error=Problem;
	return nullptr;
}

void UTownWorldSubsystem::DeclareObject(const FTownObjectRecord& Record)
{
	if (!Record.Id.IsValid() || !Record.Tag.IsValid() || Instances.Contains(Record.Id)) return;
	IndexRecord(Record);
	OnBindingChanged.Broadcast();
	if (!bUsesPlacesForEvents) NotifyWorldEvent(TEXT("逻辑物件登记"));
	else if (const auto* Row = ObjectIndex.Find(Record.Id))
		if (auto* Box = BoxFor(*Row)) Box->OnChanged.Broadcast(TEXT("逻辑物件登记"));
}

void UTownWorldSubsystem::UpdateOccupancy(const ATownWorldObject* Object,int32 Count)
{
	if (Object && FindInstance(Object->InstanceId)==Object) ObjectIndex.SetOccupancy(Object->InstanceId,Count);
}

void UTownWorldSubsystem::ForgetObject(FGuid Id)
{
	if (Instances.Contains(Id)) return;
	const auto* Row = ObjectIndex.Find(Id);
	auto* Box = Row ? BoxFor(*Row) : nullptr;
	ObjectIndex.Remove(Id);
	OnBindingChanged.Broadcast();
	if (Box) Box->OnChanged.Broadcast(TEXT("逻辑物件移除"));
	else if (!bUsesPlacesForEvents) NotifyWorldEvent(TEXT("逻辑物件移除"));
}

bool UTownWorldSubsystem::LookupTarget(FGuid Id,FTownTarget& Out,FString& Reason) const
{
	Out={};
	const auto* Record=ObjectIndex.Find(Id);
	if (!Record) { Reason=TEXT("目标未登记 ")+Id.ToString(); return false; }
	if (const auto* List=Instances.Find(Id))
	{
		auto* Live=UniqueLoadedObject(List,&Reason);
		if (!Live) return false;
		Out.Actor=Live;
	}
	Out.Id=Id;
	Out.Stand=Out.Actor.IsValid()?Out.Actor->GetActorLocation():Record->Stand;
	return true;
}

FGuid UTownWorldSubsystem::BindingId(const ATownNPCCharacter& NPC,FName Role,FString& Reason) const
{
	if (const auto* Address=NPC.BindingKeys.Find(Role)) return ObjectIndex.ByAddress(*Address,Reason);
	FGuid Id;
	if (!FGuid::Parse(Role.ToString(),Id)) Id=NPC.BindingIds.FindRef(Role);
	if (!Id.IsValid()) Reason=TEXT("Spawner 未配置绑定 ")+Role.ToString();
	return Id;
}

bool UTownWorldSubsystem::SelectTarget(ATownNPCCharacter& NPC,const FTownObjectQuery& Query,
	FGuid Preferred,FTownTarget& Out,FString& Reason,TFunctionRef<bool(const FTownTarget&)> Accept) const
{
	const auto& [Tag,Owner,Exact,Scope]=Query;
	const FTownRange Range(Places, &NPC, Exact.IsValid() ? ETownTargetScope::Automatic : Scope);
	Out={};
	double Best=TNumericLimits<double>::Max();
	auto Consider=[&](FGuid Id){
		if (Range.Restricted())
		{
			const auto* Entry = ObjectIndex.Find(Id);
			if (!Entry || !Range.Matches(Entry->Membership)) return;
		}
		FTownTarget Candidate;
		FString Error;
		if (!LookupTarget(Id,Candidate,Error)) { if (Exact.IsValid()) Reason=Error; return; }
		const auto& Row=*ObjectIndex.Find(Id);
		auto* Live=Candidate.Actor.Get();
		if (Tag.IsValid() && Tag!=(Live?Live->ObjectTag:Row.Tag))
		{ if (Exact.IsValid()) Reason=TEXT("绑定目标类型不符"); return; }
		if (Owner.IsValid() && Owner!=(Live?Live->OwnerTag:Row.Owner))
		{ if (Exact.IsValid()) Reason=TEXT("绑定目标归属不符"); return; }
		if (!Live && Row.Tag == TownTags::Interact_TavernSeat && Places.bHasPlaces && !TavernOpen(Row)) return;
		if (Live) Candidate.Stand=Live->GetStandLocation(&NPC);
		if (!Accept(Candidate)) return;
		const double Score=(Id==Preferred || (Live && Live->IsOccupiedBy(&NPC))) ?
			-1. : FVector::DistSquared(NPC.GetActorLocation(),Candidate.Stand);
		// At the same distance avoid waiting on a streamed-out object when a live one is usable.
		const bool bTieWins=Candidate.Actor.IsValid()!=Out.Actor.IsValid()?Candidate.Actor.IsValid():Id<Out.Id;
		if (Score<Best || (Score==Best && bTieWins)) { Best=Score; Out=Candidate; }
	};
	if (Exact.IsValid()) Consider(Exact);
	else if (const auto* Group=Range.Restricted() ? ObjectIndex.InArea(Tag,Range.Group()) : ObjectIndex.Candidates(Tag,Owner))
	{
		for (const auto& Id : *Group)
		{
			Consider(Id);
			if (Best<0.) break;
		}
	}
	if (!Out.Id.IsValid() && Reason.IsEmpty())
	{
		if (Range.Restricted() && Range.Origin.bConflict) Reason = TEXT("场所重叠或缺少所属城镇");
		else if (Range.Restricted() && !Range.Matches(Range.Origin)) Reason = TEXT("缺少目标范围 · ") + Tag.ToString();
		else Reason = (Range.Restricted() ? TEXT("范围内等待目标 ") : TEXT("等待目标 ")) + Tag.ToString();
	}
	return Out.Id.IsValid();
}
