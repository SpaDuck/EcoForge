#include "TownWorldSubsystem.h"

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS
#include "TownEventBox.h"
#include "TownNPCCharacter.h"
#include "TownNPCSpawner.h"
#include "TownWorldObject.h"
#include "TownTags.h"
#include "NPCBehaviorScheduler.h"
#include "Components/BoxComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownPlacesTest, "EcoForge.Town.PlacesAndBirthEvents",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTownPlacesTest::RunTest(const FString&)
{
	using namespace TownTags;
	using S = ETownTargetScope;
	UWorld* World = UWorld::CreateWorld(EWorldType::Game,false);
	if (!World) return false;
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
	auto* Town = World->GetSubsystem<UTownWorldSubsystem>();
	if (!Town || !Town->ReloadTownDatabase()) return false;
	auto& DB = Town->Database;
	const FName Id("100006"), Raid("400002"), Rain("400001"), Service("400007");
	DB.ScheduleIds.FindChecked(Id).Reset();
	auto& Slots = DB.Masters.FindChecked(Id).Reactions;
	Slots.Reset();
	for (FName Key : {Raid, Rain, Service})
	{
		Slots.AddDefaulted_GetRef().ReactionId = Key;
		auto& Rule = DB.Reactions.FindChecked(Key);
		Rule = FNPCReactionRow();
		Rule.TimeWindowEnd = 1440;
		Rule.RequiredAbilityTag = Ability_Wait;
		Rule.TriggerType = ENPCReactionTrigger::TownUnderAttack;
	}
	auto& SafeRain = DB.Reactions.FindChecked(Rain);
	SafeRain.TriggerType = ENPCReactionTrigger::Raining;
	SafeRain.ExtraCondition = ENPCReactionCondition::Safe;
	auto& Serve = DB.Reactions.FindChecked(Service);
	Serve.TriggerType = ENPCReactionTrigger::GuestNeedsService;
	Serve.RequiredAbilityTag = Ability_ServeCustomer;
	Serve.ConditionObjectTag = Serve.TargetObjectTag = Interact_TavernSeat;

	// Two physical sources, but all spawned characters reside in the same persistent level.
	auto* LevelB = NewObject<ULevel>(World, NAME_None, RF_Transient);
	LevelB->OwningWorld = World;
	FActorSpawnParameters Params;
	Params.OverrideLevel = LevelB;
	Params.ObjectFlags |= RF_Transient;
	auto* A = World->SpawnActor<ATownEventBox>();
	auto* B = World->SpawnActor<ATownEventBox>(Params);
	if (!A || !B || A->GetLevel() == B->GetLevel()) return false;
	Town->RegisterEventBox(A);
	Town->RegisterEventBox(B);
	auto Marker = [&](int32 X, ULevel* Level) {
		Params.OverrideLevel = Level;
		auto* M = World->SpawnActor<ATownNPCSpawner>(FVector(X,0,0), FRotator::ZeroRotator, Params);
		M->NPCId = Id;
		Town->RegisterSpawner(M);
		return M;
	};
	auto* West = Marker(0,World->PersistentLevel);
	auto* East = Marker(2000,World->PersistentLevel);
	auto* Abroad = Marker(8000,LevelB);
	auto* Boss = Town->Spawned.FindRef(West).Get();
	auto* Other = Town->Spawned.FindRef(East).Get();
	auto* Away = Town->Spawned.FindRef(Abroad).Get();
	if (!Boss || !Other || !Away) return false;
	auto Winner = [](ATownNPCCharacter* N) {
		N->Scheduler->EvaluateNow(TEXT("感知复查"));
		return N->Scheduler->GetSnapshot().Current.WinningRowId;
	};
	TestTrue(TEXT("Source follows marker, not spawned actor"), Away->GetLevel() == Boss->GetLevel() &&
		Away->Scheduler->GetEventBox() == B->Events && Boss->Scheduler->GetEventBox() == A->Events);
	TestTrue(TEXT("All members subscribe"), A->Events->OnChanged.IsBoundToObject(Boss->Scheduler.Get()) &&
		A->Events->OnChanged.IsBoundToObject(Other->Scheduler.Get()) && !B->Events->OnChanged.IsBoundToObject(Boss->Scheduler.Get()));
	Boss->SetActorLocation(FVector(8100,0,0));
	A->SetLocalWeather(ETownWeatherType::Rainy);
	Town->CycleEventBox();
	Town->ToggleBanditRaid();
	for (int I=0; I<4; ++I)
		TestTrue(TEXT("Walking across town keeps safe rain in A and raid in B"),
			Winner(Boss) == Rain && Winner(Other) == Rain && Winner(Away) == Raid);
	auto* Late = Marker(8300,LevelB);
	auto* NewNPC = Town->Spawned.FindRef(Late).Get();
	if (!NewNPC) return false;
	TestEqual(TEXT("Initial decision synchronizes active raid"), NewNPC->Scheduler->GetSnapshot().Current.WinningRowId, Raid);
	Town->StopBanditRaid();
	TestTrue(TEXT("Raid does not replay"), Winner(NewNPC).IsNone() && Winner(Away).IsNone());
	Town->UnregisterEventBox(B);
	B->SetUnderAttack(true);
	TestTrue(TEXT("Missing source never reads A"), !Away->Scheduler->GetEventBox() && Winner(Away).IsNone());
	Town->RegisterEventBox(B);
	TestTrue(TEXT("Late box reattaches"), Winner(Away) == Raid);
	Params.OverrideLevel = LevelB;
	auto* Duplicate = World->SpawnActor<ATownEventBox>(Params);
	Town->RegisterEventBox(Duplicate);
	TestTrue(TEXT("Ambiguity disables only the affected level"), Winner(Away).IsNone() && Winner(Boss) == Rain);
	Town->UnregisterEventBox(Duplicate);
	TestTrue(TEXT("Unique box restored"), Winner(Away) == Raid);
	Town->UnregisterSpawner(Late);
	TestFalse(TEXT("Unload unhooks member"), B->Events->OnChanged.IsBoundToObject(NewNPC->Scheduler.Get()));

	// Reproduce the late combat cleanup with a live component whose level has already detached.
	{
		auto* Events = B->Events.Get();
		const uint32 Round = Events->GetRaidRound();
		int32 Updates = 0;
		const auto Handle = Events->OnChanged.AddLambda([&Updates](const FString&) { ++Updates; });
		ON_SCOPE_EXIT { Events->OnChanged.Remove(Handle); };
		Events->SetRaider(*Away, Round, true);
		TestTrue(TEXT("A live roster notifies once when the pawn joins"), Events->IsRaider(*Away) && Updates == 1);
		const bool bRegistered = Events->IsRegistered();
		if (bRegistered) Events->UnregisterComponent();
		LevelB->OwningWorld = nullptr;
		ON_SCOPE_EXIT
		{
			LevelB->OwningWorld = World;
			if (bRegistered) Events->RegisterComponentWithWorld(World);
		};
		TestTrue(TEXT("A valid event component can outlive its world link"), IsValid(Events) && !Events->GetWorld());
		Events->SetRaider(*Away, Round, false);
		TestTrue(TEXT("Late departure removes the pawn without waking listeners"), Events->GetRaiders().IsEmpty() && Updates == 1);
		Events->SetRaider(*Away, Round, true);
		TestTrue(TEXT("Detached boxes reject new joins"), Events->GetRaiders().IsEmpty() && Updates == 1);
	}
	Town->SetWeather(ETownWeatherType::Sunny);
	B->SetUnderAttack(false);

	auto Area = [&](FName Name, double X, double Radius) {
		auto* Volume = World->SpawnActor<ATownArea>(FVector(X,0,0),FRotator::ZeroRotator);
		Volume->AreaTags.AddTag(FGameplayTag::RequestGameplayTag(Name));
		Volume->BoundsBox->SetBoxExtent(FVector(Radius,800,400));
		Town->RegisterArea(Volume);
		return Volume;
	};
	auto* Root = Area("Area.Town",1000,3200);
	auto* Remote = Area("Area.Town",8000,1800);
	auto* Shop = Area("Area.Town.Tavern",0,700);
	auto* Shop2 = Area("Area.Town.Tavern",2000,700);
	Area("Area.Town.Tavern",8000,700);
	Area("Area.Indoor",0,700);
	TestTrue(TEXT("Shop instances are independent"), Shop->PlaceId.IsValid() && Shop->PlaceId != Shop2->PlaceId);
	auto Object = [&](FGameplayTag Tag, double X) {
		auto* O = World->SpawnActor<ATownWorldObject>(FVector(X,120,0),FRotator::ZeroRotator);
		O->ObjectTag = Tag;
		O->bIsDoorOpen = true;
		Town->RegisterObject(O);
		return O;
	};
	auto* Door1 = Object(Interact_TavernDoor, 350);
	Object(Interact_TavernDoor, 2350);
	Object(Interact_TavernDoor, 8350);
	auto* Seat1 = Object(Interact_TavernSeat, 250);
	auto* Seat2 = Object(Interact_TavernSeat, 2250);
	auto* Foreign = Object(Interact_TavernSeat, 8250);
	Boss->SetActorLocation(FVector(2100,0,0));
	auto Find = [&](S Mode, FGuid Exact = FGuid()) {
		FTownTarget Target;
		FString Reason;
		Town->SelectTarget(*Boss,{Interact_TavernSeat,{},Exact,Mode},Foreign->InstanceId,Target,Reason,
			[&](const FTownTarget& T){return !T.Actor.IsValid() || T.Actor->CanInteract(Boss);});
		return Target.Id;
	};
	TestEqual(TEXT("Manager uses work place"), Town->ResolveScope(Ability_ServeCustomer,Interact_TavernSeat,S::Inherit), S::HomePlace);
	TestEqual(TEXT("Customer uses home town"), Town->ResolveScope(Ability_Interact,Interact_TavernSeat,S::Inherit), S::HomeTown);
	TestTrue(TEXT("Work and current place diverge"), Find(S::HomePlace)==Seat1->InstanceId && Find(S::CurrentPlace)==Seat2->InstanceId);
	TestEqual(TEXT("Exact binding wins"), Find(S::HomePlace,Foreign->InstanceId), Foreign->InstanceId);
	// Keep the guest within serving distance. A fixture without a navmesh would otherwise
	// fail MoveTo synchronously and enter the genuine half-second program retry cooldown.
	Away->SetActorLocation(FVector(2100,50,0));
	TestTrue(TEXT("Seat two available"), Seat2->TryClaimSlot(Away));
	Seat2->MarkSeatedNeedsService(Away);
	TestTrue(TEXT("B guest does not summon A manager"), Winner(Boss).IsNone() && Winner(Other) == Service);
	Serve.TargetScope = S::CurrentPlace;
	TestTrue(TEXT("Override changes condition and execution together"), Winner(Boss)==Service &&
		Boss->Scheduler->GetSnapshot().Current.Context.TargetId == Seat2->InstanceId);
	Serve.TargetScope = S::Inherit;
	auto& Default = DB.Abilities.FindChecked(Ability_ServeCustomer).DefaultTargetScope;
	Default = S::CurrentPlace;
	TestEqual(TEXT("Ability default reaches reaction"), Winner(Boss), Service);
	Serve.TargetScope = S::HomePlace;
	TestTrue(TEXT("Explicit override wins over default"), Winner(Boss).IsNone());
	Default = S::Inherit;
	TestTrue(TEXT("Seat one available"), Seat1->TryClaimSlot(Other));
	TestFalse(TEXT("No foreign overflow"), Find(S::HomeTown).IsValid());
	Door1->SetDoorOpen(false);
	TestTrue(TEXT("Closing west releases only west and east guest stays"),
		Seat1->IsVacant() && !Seat1->CanInteract(Boss) && Seat2->IsOccupiedBy(Away) && Seat2->NextGuest()==Away);
	Town->UnregisterObject(Seat1, true);
	TestFalse(TEXT("Closed shop excludes unloaded seats"), Find(S::HomePlace).IsValid());
	Door1->SetDoorOpen(true);
	TestTrue(TEXT("Unloaded seat retains home membership"), Find(S::HomePlace) == Seat1->InstanceId);
	Seat1->SetActorLocation(FVector(2200,0,0));
	Town->RegisterObject(Seat1);
	TestFalse(TEXT("Moved seat no longer belongs to west"),Find(S::HomePlace).IsValid());
	Seat1->SetActorLocation(FVector(200,0,0));
	Town->UnregisterObject(Seat1);
	Town->RegisterObject(Seat1);
	auto* Overlap = Area("Area.Town.Tavern",0,400);
	TestFalse(TEXT("Conflicting venue never expands to nearest"), Find(S::HomePlace).IsValid());
	Town->UnregisterArea(Overlap);
	TestEqual(TEXT("Membership recalculated"), Find(S::HomePlace), Seat1->InstanceId);
	// Switch the existing world to two logical towns sharing a level. Spawners, objects and
	// areas can arrive in any order. No physical-level source may bleed into these boxes.
	for (auto* Place : {Root, Remote, Shop, Shop2}) Place->bEnableEvents = true;
	Town->RebuildPlaces();
	auto* WestBox = Shop->Events.Get();
	auto* EastBox = Shop2->Events.Get();
	auto* Public = Root->Events.Get();
	TestTrue(TEXT("Late Place wins over physical source"), Boss->Scheduler->GetEventBox()==WestBox &&
		Other->Scheduler->GetEventBox()==EastBox && Away->Scheduler->GetEventBox()==Remote->Events.Get() &&
		!A->Events->OnChanged.IsBoundToObject(Boss->Scheduler.Get()));
	TestTrue(TEXT("Late component synchronizes existing doors"), Public->IsOpen() && WestBox->IsOpen());
	int32 LocalCount=0, SiblingCount=0, TownCount=0, ForeignCount=0, GlobalCount=0;
	WestBox->OnChanged.AddLambda([&](const FString&){++LocalCount;});
	EastBox->OnChanged.AddLambda([&](const FString&){++SiblingCount;});
	Public->OnChanged.AddLambda([&](const FString&){++TownCount;});
	Remote->Events->OnChanged.AddLambda([&](const FString&){++ForeignCount;});
	Town->OnWorldEvent.AddLambda([&](const FString&){++GlobalCount;});
	TestTrue(TEXT("Claim local seat"),Seat1->TryClaimSlot(Other));
	Seat1->MarkSeatedNeedsService(Other);
	TestTrue(TEXT("Seat occupancy and service stay inside one shop"), LocalCount==2 &&
		SiblingCount==0 && TownCount==0 && ForeignCount==0 && GlobalCount==0);
	auto* SecondDoor=Object(Interact_TavernDoor,450);
	Door1->SetDoorOpen(false);
	TestTrue(TEXT("First door closed still trading"), TownCount==0 && Seat1->IsOccupiedBy(Other));
	SecondDoor->SetDoorOpen(false);
	TestTrue(TEXT("Last door reports one business change"), TownCount==1 && SiblingCount==1 &&
		Seat1->IsVacant() && !WestBox->IsOpen() && Public->IsOpen() && ForeignCount==0 && GlobalCount==0);
	Door1->SetDoorOpen(true);
	TestTrue(TEXT("Reopen once"),TownCount==2 && WestBox->IsOpen());
	Public->SetUnderAttack(true);
	TestTrue(TEXT("Town raid reaches children only in home town"), TownCount==3 && SiblingCount==3 &&
		Winner(Boss)==Raid && Winner(Other)==Raid && Winner(Away)!=Raid && ForeignCount==0 && GlobalCount==0);
	TestTrue(TEXT("Public state reaches LD objects through their own shop only"),
		Seat1->PublicState.bBanditRaidActive && Seat2->PublicState.bBanditRaidActive && !Foreign->PublicState.bBanditRaidActive);
	Town->UnregisterArea(Shop);
	TestFalse(TEXT("Missing shop clears object state"),Seat1->PublicState.bHasLocalEvents);
	TestTrue(TEXT("Missing shop cannot widen to parent"), !Boss->Scheduler->GetEventBox() &&
		!Town->BoxFor(*Town->GetObjectIndex().Find(Seat1->InstanceId)));
	Town->RegisterArea(Shop);
	TestTrue(TEXT("Reload restores active raid and open doors"), Boss->Scheduler->GetEventBox()==WestBox &&
		Winner(Boss)==Raid && WestBox->IsOpen() && Seat1->PublicState.bBanditRaidActive);
	Public->SetUnderAttack(false);
	Public->SetLocalWeather(ETownWeatherType::Rainy);

	// An outside spawner and terrace seat are explicitly assigned across levels.
	Params.OverrideLevel=LevelB;
	auto* Outside=World->SpawnActor<ATownNPCSpawner>(FVector(15000,0,0),FRotator::ZeroRotator,Params);
	Outside->NPCId=Id;
	Outside->EventBinding.Mode=ETownEventMode::Manual;
	Outside->EventBinding.PlaceId=Shop->PlaceId;
	Town->RegisterSpawner(Outside);
	auto* Guest=Town->Spawned.FindRef(Outside).Get();
	TestTrue(TEXT("Manual outside spawner"),Guest && Guest->Scheduler->GetEventBox()==WestBox);
	auto* Patio=World->SpawnActor<ATownWorldObject>(FVector(15500,120,0),FRotator::ZeroRotator,Params);
	Patio->ObjectTag=Interact_TavernSeat;
	Patio->EventBinding=Outside->EventBinding;
	Town->RegisterObject(Patio);
	TestTrue(TEXT("Late object snapshots home weather"),Patio->PublicState.bHasLocalEvents && Patio->PublicState.Weather==Public->Weather);
	auto PatioBox=[&](){return Town->BoxFor(*Town->GetObjectIndex().Find(Patio->InstanceId));};
	TestTrue(TEXT("Explicit terrace assignment also drives seat eligibility"),PatioBox()==WestBox &&
		Town->SameVenue(*Door1,*Patio) && Patio->CanInteract(Other));
	Town->UnregisterObject(Patio,true);
	Patio->EventBinding.PlaceId=FGuid::NewGuid();
	Town->RegisterObject(Patio);
	TestTrue(TEXT("Missing manual id fails closed"),!PatioBox() && !Town->TavernOpen(*Patio));
	Town->UnregisterObject(Patio);
	Patio->SetActorLocation(FVector(350,100,0));
	Patio->EventBinding.Mode=ETownEventMode::None;
	Town->RegisterObject(Patio);
	TestTrue(TEXT("Opt out keeps physical shop and mutes events"),!PatioBox() && Town->SameVenue(*Door1,*Patio));
	const auto Before=LocalCount;
	Town->ObjectChanged(*Patio,TEXT("Muted"));
	TestTrue(TEXT("No global fallback for muted member"),LocalCount==Before && GlobalCount==0);
	Town->UnregisterSpawner(Outside);
	Town->UnregisterArea(Root);
	TestTrue(TEXT("Unloaded town never switches to legacy box"),!Boss->Scheduler->GetEventBox() &&
		!Other->Scheduler->GetEventBox() && Away->Scheduler->GetEventBox()==Remote->Events.Get());
	Town->RegisterArea(Root);
	TestTrue(TEXT("Town reconnects"),Boss->Scheduler->GetEventBox()==WestBox);
	for (auto* M : {West, East, Abroad}) Town->UnregisterSpawner(M);
	return true;
}
#endif
