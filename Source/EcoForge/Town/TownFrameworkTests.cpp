#include "TownWorldSubsystem.h"

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS
#include "EcoForgeGameMode.h"
#include "NPCAbilityComponent.h"
#include "NPCAbility.h"
#include "TownProgram.h"
#include "TownVisualClips.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "TimerManager.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "NPCBehaviorScheduler.h"
#include "TownNPCCharacter.h"
#include "TownNPCSpawner.h"
#include "TownTags.h"
#include "TownWorldObject.h"
#include "TownArea.h"
#include "Components/ArrowComponent.h"
#include "Components/CapsuleComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/WorldSettings.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "RHIGlobals.h"
#include "TextureResource.h"
#include "UObject/UnrealType.h"
#include "NavigationPath.h"
#include "NavigationSystem.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownFrameworkTest, "EcoForge.Town.CommercialFramework",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTownFrameworkTest::RunTest(const FString& Parameters)
{
	using namespace TownTags;
	FString Vocabulary;
	TSharedPtr<FJsonObject> TagGroups;
	if (!FFileHelper::LoadFileToString(Vocabulary, *(FPaths::ProjectDir() / TEXT("Tools/EcoForge_Pipeline/town_tags.json"))) ||
		!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Vocabulary), TagGroups) || !TagGroups.IsValid())
	{
		AddError(TEXT("Missing town_tags.json"));
		return false;
	}
	for (const auto& Group : TagGroups->Values)
		for (const auto& Item : Group.Value->AsArray())
			TestTrue(Item->AsString(), FGameplayTag::RequestGameplayTag(FName(*Item->AsString()), false).IsValid());

	// Synchronous stand points exercise arbitration without a navmesh. See the PIE test below for movement.
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Transient game world"), World)) return false;
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
	auto* Town = World->GetSubsystem<UTownWorldSubsystem>();
	if (!TestNotNull(TEXT("World subsystem"), Town)) return false;
	Town->SetClockPaused(true);
	FString Error;
	auto* Master = FTownDatabase::ImportGolden(Town->LoadedTownTables, Error);
	if (!Master || !Town->Database.Load(Master, Town->LoadedTownTables, Error))
	{
		AddError(TEXT("UE DataTable JSON import / ") + Error);
		return false;
	}
	const auto& DB = Town->GetDatabase();
	if (!TestTrue(TEXT("Golden row counts"), DB.Masters.Num() == 8 && DB.Identities.Num() == 8 &&
		DB.Schedules.Num() == 21 && DB.Reactions.Num() == 8 && Town->LoadedTownTables.Num() == 8)) return false;
	for (const auto& Pair : DB.Masters)
	{
		TestTrue(TEXT("Numeric master and identity"), TownRowId::IsValid(Pair.Key, '1') &&
			TownRowId::IsValid(Pair.Value.IdentityRowId, '2') && DB.FindIdentity(Pair.Key));
		UDataTable* Identities = nullptr;
		const auto* Preview = FTownDatabase::FindEditorIdentity(Master, Pair.Key, Identities);
		TestTrue(TEXT("Editor resolves the same linked identity as gameplay"),
			Preview && Preview->DisplayName == DB.Identities.FindChecked(Pair.Value.IdentityRowId).DisplayName);
		for (FName Id : Pair.Value.ScheduleRowIds)
			TestTrue(TEXT("Numeric schedule link"), TownRowId::IsValid(Id, '3') && DB.Schedules.Contains(Id));
		for (FName Id : Pair.Value.ReactionRowIds)
			TestTrue(TEXT("Numeric reaction link"), TownRowId::IsValid(Id, '4') && DB.Reactions.Contains(Id));
	}
	for (int32 Index = 1; Index <= 8; ++Index)
	{
		const FName Id(*FString::FromInt(100000 + Index));
		const auto* Row = DB.Masters.Find(Id);
		if (!TestTrue(TEXT("Showcase identity mapping"), Row &&
			Row->IdentityRowId == FName(*FString::FromInt(200000 + Index)))) return false;
	}
	TestFalse(TEXT("Wrong segment"), TownRowId::IsValid(TEXT("200001"), '1'));
	TestFalse(TEXT("Non-digit suffix"), TownRowId::IsValid(TEXT("10000A"), '1'));
	const FName SmithId(TEXT("100001"));
	const FName ApprenticeId(TEXT("100002"));
	const FName KeeperId(TEXT("100006"));
	const FName GuardId(TEXT("100005"));
	if (!DB.FindIdentity(SmithId) || !DB.Reactions.Contains(TEXT("400004")))
	{
		AddError(TEXT("Missing golden row keys"));
		return false;
	}
	TestTrue(TEXT("Nested gameplay tag objects"), DB.FindIdentity(SmithId)->OwnerTag == Owner_Blacksmith &&
		DB.FindIdentity(SmithId)->GrantedAbilities.ContainsByPredicate([](const auto& Grant){return Grant.AbilityTag == Ability_Combat;}) &&
		DB.Reactions[TEXT("400004")].ConditionObjectTag == Interact_Forge);
	TestTrue(TEXT("Half-open midnight window"), TownTime::Contains(1320, 1320, 420) &&
		TownTime::Contains(0, 1320, 420) && !TownTime::Contains(420, 1320, 420));

	FActorSpawnParameters Spawn;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	auto* Spawner = World->SpawnActor<ATownNPCSpawner>(Spawn);
	if (!TestNotNull(TEXT("Spawner in game world"), Spawner)) return false;
	TInlineComponentArray<UPrimitiveComponent*> Markers(Spawner);
	TestEqual(TEXT("Pin, facing and world label"), Markers.Num(), 3);
	for (const auto* Marker : Markers)
	{
		TestTrue(Marker->GetName() + TEXT(" editor only, hidden in game"), Marker->IsEditorOnly() && Marker->bHiddenInGame);
		TestTrue(Marker->GetName() + TEXT(" no collision or navigation"),
			Marker->GetCollisionProfileName() == TEXT("NoCollision") && Marker->GetCollisionEnabled() == ECollisionEnabled::NoCollision &&
			!Marker->GetGenerateOverlapEvents() && !Marker->CanEverAffectNavigation());
	}
	TInlineComponentArray<UArrowComponent*> Arrows(Spawner);
	TestEqual(TEXT("Spawn and direction arrows"), Arrows.Num(), 2);
	const auto* Label = Spawner->FindComponentByClass<UWidgetComponent>();
	TestTrue(TEXT("Two-sided world tag without a game widget"), Label && Label->GetWidgetSpace() == EWidgetSpace::World &&
		Label->GetTwoSided() && !Label->GetWidgetClass() && !Label->GetWidget() && !Label->GetSlateWidget().IsValid() &&
		!Label->GetRenderTarget());
	Town->SpawnAllTownNPCs();
	if (!TestTrue(TEXT("An empty placed marker suppresses table fallback"), Town->GetNPCs().IsEmpty())) return false;
	Spawner->Destroy();

	// Exercise runtime changes independently of the saved Showcase component instances.
	auto* Fixture = World->SpawnActor<ATownWorldObject>(Spawn);
	if (!TestNotNull(TEXT("Visual fixture"), Fixture)) return false;
	auto& Part = Fixture->VisualParts.AddDefaulted_GetRef();
	Part.Mesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	Part.RelativeLocation = FVector(100, 0, 0);
	Part.bSolidCollision = true;
	Fixture->SyncVisualParts();
	TInlineComponentArray<UStaticMeshComponent*> Parts(Fixture);
	Parts.Remove(Fixture->VisualMesh.Get());
	if (!TestEqual(TEXT("Construct one mesh"), Parts.Num(), 1)) return false;
	auto* MeshPart = Parts[0];
	Fixture->SetActorLocationAndRotation(FVector(200, 300, 0), FRotator(0, 90, 0));
	TestTrue(TEXT("Child follows translation and rotation"), MeshPart->IsRegistered() &&
		MeshPart->GetComponentLocation().Equals(FVector(200, 400, 0), .01) && MeshPart->CanEverAffectNavigation());
	Part.bSolidCollision = false;
	Part.bCastShadow = false;
	Part.RelativeScale = FVector(2, 3, 4);
	Fixture->SyncVisualParts();
	TestTrue(TEXT("Reconfigure the same mesh"), IsValid(MeshPart) && !MeshPart->CastShadow &&
		MeshPart->GetRelativeScale3D().Equals(Part.RelativeScale) && !MeshPart->CanEverAffectNavigation() &&
		MeshPart->GetCollisionEnabled() == ECollisionEnabled::NoCollision);
	Fixture->VisualParts.Reset();
	Fixture->SyncVisualParts();
	TInlineComponentArray<UStaticMeshComponent*> AfterRemoval(Fixture);
	TestTrue(TEXT("Remove only the generated mesh"), AfterRemoval.Num() == 1 && AfterRemoval[0] == Fixture->VisualMesh);
	Fixture->Destroy();

	auto MakeObject = [&](FGameplayTag Tag, FGameplayTag Owner = FGameplayTag())
	{
		auto* Object = World->SpawnActor<ATownWorldObject>(Spawn);
		if (Object)
		{
			Object->ObjectTag = Tag;
			Object->OwnerTag = Owner;
			Town->RegisterObject(Object);
		}
		return Object;
	};
	auto* Forge = MakeObject(Interact_Forge, Owner_Blacksmith);
	auto* Door = MakeObject(Interact_TavernDoor);
	auto* Seat = MakeObject(Interact_TavernSeat);
	if (!Forge || !Door || !Seat) return false;
	Door->MaxSlots = 2;
	Door->SetActorLocation(FVector(-130, 0, 0));
	TestTrue(TEXT("Inside stand independent of door slots"), Door->GetStandLocation(nullptr).IsNearlyZero());
	Door->SetActorRotation(FRotator(0, 90, 0));
	TestTrue(TEXT("Stand rotates with frame"), Door->GetStandLocation(nullptr).Equals(FVector(-130, 130, 0), .01));
	Door->SetActorRotation(FRotator::ZeroRotator);
	MakeObject(Interact_BlacksmithStand);
	MakeObject(Interact_TavernCounter);
	MakeObject(World_Camp_Bandit);
	MakeObject(World_RaidTarget_Town);
	MakeObject(World_PatrolPoint_Town);
	MakeObject(World_WalkPoint_Town);
	const TMap<FName, FString> ShowcaseMeshes = {
		{TEXT("100001"), TEXT("Barbarian")}, {TEXT("100002"), TEXT("Rogue")},
		{TEXT("100003"), TEXT("Rogue_Hooded")}, {TEXT("100004"), TEXT("SKM_Quinn")},
		{TEXT("100005"), TEXT("Knight")}, {TEXT("100006"), TEXT("Mage")},
		{TEXT("100007"), TEXT("Skeleton_Warrior")}, {TEXT("100008"), TEXT("Skeleton_Rogue")}
	};
	TMap<FName, ATownNPCCharacter*> Roster;
	for (const auto& Pair : DB.Masters)
	{
		const auto& Identity = DB.Identities[Pair.Value.IdentityRowId];
		auto* Home=MakeObject(Interact_Bed);
		auto* NPC = World->SpawnActor<ATownNPCCharacter>(Spawn);
		if (!NPC || !NPC->InitializeNPC(Pair.Key, Identity)) return false;
		NPC->BindingIds.Add("HomeBed",Home->InstanceId);
		if (Pair.Key==SmithId) NPC->BindingIds.Add("WorkForge",Forge->InstanceId);
		auto* Mesh = NPC->GetMesh();
		if (!TestNotNull(TEXT("Showcase mesh component"), Mesh)) return false;
		TestEqual(Pair.Key.ToString() + TEXT(" mesh"), GetNameSafe(Mesh->GetSkeletalMeshAsset()),
			ShowcaseMeshes.FindChecked(Pair.Key));
		if (Pair.Key == TEXT("100004"))
			TestTrue(TEXT("Quinn animation blueprint"), Mesh->GetAnimationMode() == EAnimationMode::AnimationBlueprint &&
				GetNameSafe(Mesh->GetAnimClass()) == TEXT("ABP_Quinn_C"));
		else
			TestTrue(TEXT("KayKit single node animation"), Mesh->GetAnimationMode() == EAnimationMode::AnimationSingleNode);
		Roster.Add(Pair.Key, NPC);
		Town->NPCs.Add(NPC);
	}
	ON_SCOPE_EXIT
	{
		for (const auto& Pair : Roster) Pair.Value->Scheduler->Stop();
	};
	auto* Smith = Roster.FindRef(SmithId);
	auto* Apprentice = Roster.FindRef(ApprenticeId);
	auto* Keeper = Roster.FindRef(KeeperId);
	auto* Guard = Roster.FindRef(GuardId);
	if (!Smith || !Apprentice || !Keeper || !Guard) return false;
	TestTrue(TEXT("Registry loaded"), DB.Abilities.Num() >= 7 && DB.Visuals.Num() >= 8);
	{
		// Override data on the transient world only. The same NPC id and job can use another model.
		auto& PatrolDef = Town->Database.Abilities.FindChecked(Ability_Patrol);
		TGuardValue<bool> Grant(PatrolDef.bDefaultGranted, true);
		TGuardValue<TSubclassOf<UNPCAbility>> Remap(PatrolDef.AbilityClass, UNPCAbility_Interact::StaticClass());
		TGuardValue<TArray<FName>> Blocks(PatrolDef.RequiredFunctions, TArray<FName>{TEXT("Weapon")});
		auto* Probe = World->SpawnActor<ATownNPCCharacter>(Spawn);
		auto Identity = *DB.FindIdentity(SmithId);
		Identity.VisualPreset = TEXT("Mage");
		Identity.GrantedAbilities.Reset();
		if (!TestTrue(TEXT("Data driven character"), Probe && Probe->InitializeNPC(SmithId, Identity))) return false;
		TestEqual(TEXT("Preset overrides ID and occupation"), GetNameSafe(Probe->GetMesh()->GetSkeletalMeshAsset()), FString(TEXT("Mage")));
		TestTrue(TEXT("Catalog grants patrol without explicit grant"), Probe->Abilities->IsAbilityAvailable(Ability_Patrol));
		Probe->Abilities->AddStateTag(State_Disarmed);
		TestFalse(TEXT("Catalog blocks patrol independently of combat"), Probe->Abilities->IsAbilityAvailable(Ability_Patrol));
		Probe->Abilities->RemoveStateTag(State_Disarmed);
		auto* FixtureBed = World->SpawnActor<ATownWorldObject>(Spawn);
		FixtureBed->ObjectTag = Interact_Forge;
		FixtureBed->Interaction = ETownInteractionKind::Bed;
		FNPCAbilityContext TestVisit;
		TestVisit.TargetObject = FixtureBed;
		TestVisit.TargetObjectTag = Interact_Forge;
		TestTrue(TEXT("Preview has no effects"), Probe->Abilities->CanExecuteAbility(Ability_Interact, TestVisit) &&
			FixtureBed->IsVacant() && Probe->GetInteractionPose() == ETownInteractionPose::Idle);
		TestTrue(TEXT("Object chooses pose independently of tag"), Probe->Abilities->ExecuteAbility(Ability_Interact, TestVisit) &&
			FixtureBed->IsOccupiedBy(Probe) && Probe->GetInteractionPose() == ETownInteractionPose::Sleep);
		Probe->Abilities->AddStateTag(State_Stunned);
		TestTrue(TEXT("Interrupt releases object and clears pose"), FixtureBed->IsVacant() &&
			Probe->GetInteractionPose() == ETownInteractionPose::Idle);
		Probe->Abilities->RemoveStateTag(State_Stunned);
		FixtureBed->Interaction = ETownInteractionKind::Disabled;
		TestFalse(TEXT("Object refuses interaction"), Probe->Abilities->ExecuteAbility(Ability_Interact, TestVisit));
		FixtureBed->Interaction = ETownInteractionKind::TavernSeat;
		Door->SetDoorOpen(true);
		TestTrue(TEXT("Class remapping and seat override on a different tag"), Probe->Abilities->ExecuteAbility(Ability_Patrol, TestVisit) &&
			FixtureBed->NextGuest() == Probe && Probe->Abilities->HasStateTag(State_Seated));
		Door->SetDoorOpen(false);
		TestTrue(TEXT("Closing cancels overridden seats and pending service"), FixtureBed->IsVacant() &&
			!FixtureBed->NextGuest() && !Probe->Abilities->HasStateTag(State_Seated) &&
			!Probe->Abilities->IsAbilityExecuting(Ability_Patrol));
		FixtureBed->Destroy();
		Probe->Destroy();
	}
	TestTrue(TEXT("Fixed loadout"), Smith->Abilities->HasAbility(Ability_Combat) &&
		!Apprentice->Abilities->HasAbility(Ability_Combat) && Apprentice->Abilities->Status().Num() == 3 &&
		Keeper->Abilities->HasAbility(Ability_DoorControl) && Keeper->Abilities->HasAbility(Ability_ServeCustomer));
	TestFalse(TEXT("Second initialization rejected"), Apprentice->Abilities->InitializeAbilities({{Ability_Combat, {}}}, ENPCFaction::Town));
	Smith->Abilities->AddStateTag(State_Disarmed);
	TestTrue(TEXT("Disarmed retains combat"), Smith->Abilities->HasAbility(Ability_Combat) &&
		!Smith->Abilities->IsAbilityAvailable(Ability_Combat));
	Smith->Abilities->RemoveStateTag(State_Disarmed);
	TestTrue(TEXT("Immediate recovery"), Smith->Abilities->IsAbilityAvailable(Ability_Combat));

	auto Evaluate = [](ATownNPCCharacter* NPC)
	{
		NPC->Scheduler->EvaluateNow(TEXT("测试事件"));
		return NPC->Scheduler->GetSnapshot().Current.WinningRowId;
	};
	Town->SetMinuteOfDay(420);
	FNPCAbilityContext Visit;
	Visit.TargetObject = Seat;
	Visit.TargetObjectTag = Interact_TavernSeat;
	TestFalse(TEXT("Closed tavern rejects a direct visit"), Smith->Abilities->CanExecuteAbility(Ability_Interact, Visit));
	Smith->Scheduler->Start();
	Apprentice->Scheduler->Start();
	Keeper->Scheduler->Start();
	TestTrue(TEXT("07:00 opens"), Door->bIsDoorOpen &&
		Keeper->Scheduler->GetSnapshot().Current.WinningRowId == TEXT("400005"));
	TestTrue(TEXT("Leaf clears immediately"), Door->VisualMesh->GetCollisionEnabled() == ECollisionEnabled::NoCollision);
	Seat->PlanApproach(Smith);
	TestTrue(TEXT("Reserve one chair without ordering"), Seat->CanClaim(Smith) && !Seat->CanClaim(Apprentice)
		&& !Seat->TryClaimSlot(Apprentice)
		&& Seat->IsVacant() && !Seat->bNeedsService);
	Seat->CancelApproach(Smith);
	TestTrue(TEXT("Interrupted walk releases chair"), Seat->CanClaim(Apprentice));
	TestTrue(TEXT("Primary claim"), Forge->IsOccupiedBy(Smith));
	Town->SetMinuteOfDay(1050);
	Evaluate(Smith);
	TestTrue(TEXT("Seat requests service"), Forge->IsVacant() && Seat->bNeedsService &&
		Smith->Abilities->HasStateTag(State_Seated));
	TestTrue(TEXT("Service wins"), Evaluate(Keeper) == TEXT("400007") &&
		Keeper->Abilities->IsAbilityExecuting(Ability_ServeCustomer));
	Keeper->Abilities->AddStateTag(State_Stunned);
	TestTrue(TEXT("Interrupted service keeps the order"), Seat->bNeedsService && !Seat->bServed &&
		!Keeper->Abilities->IsAbilityExecuting(Ability_ServeCustomer));
	Keeper->Abilities->RemoveStateTag(State_Stunned);
	TestTrue(TEXT("Resume pending service"), Evaluate(Keeper) == TEXT("400007"));
	Seat->CompleteService();
	TestTrue(TEXT("Service acknowledged"), Seat->bServed && !Seat->bNeedsService);
	Evaluate(Keeper);
	TestTrue(TEXT("Vacant takeover"), Evaluate(Apprentice) == TEXT("400004") && Forge->IsOccupiedBy(Apprentice));
	const int32 Before = Apprentice->Scheduler->GetSnapshot().StateHistory.Num();
	Evaluate(Apprentice);
	TestTrue(TEXT("Self occupancy does not oscillate"), Forge->IsOccupiedBy(Apprentice) &&
		Apprentice->Scheduler->GetSnapshot().StateHistory.Num() == Before);
	Town->SetMinuteOfDay(600);
	Evaluate(Smith);
	Evaluate(Apprentice);
	TestTrue(TEXT("Owner reclaims"), Forge->IsOccupiedBy(Smith) && !Forge->IsOccupiedBy(Apprentice));
	const auto& Handover = Apprentice->Scheduler->GetSnapshot().StateHistory.Last();
	TestTrue(TEXT("The apprentice sees the priority owner and the resource, even with no display name"),
		Handover.Transition == ENPCTransition::Interrupted && Handover.Detail.Source.Contains(Smith->Identity.DisplayName) &&
		Handover.Detail.Source.Contains(Smith->InstanceId.ToString().Left(8)) &&
		Handover.Detail.Reason.Contains(Forge->ObjectTag.ToString()) && Handover.Detail.Reason.Contains(TEXT("当班绑定优先")));
	const FTownDuty MorningClaim = Smith->Scheduler->GetSnapshot().Current.Context.Duty;
	TestTrue(TEXT("Only a selected, bound duty qualifies"), !MorningClaim.Row.IsNone() && MorningClaim.Choice == 0);
	Town->SetMinuteOfDay(1050);
	Evaluate(Smith);
	Evaluate(Apprentice);
	TestTrue(TEXT("Off duty cannot reclaim by yesterday's binding or a stale claim"),
		Forge->IsOccupiedBy(Apprentice) && !Forge->CanClaim(Smith) && !Forge->CanClaim(Smith, MorningClaim));
	Apprentice->Abilities->AddStateTag(State_Stunned);
	TestTrue(TEXT("Immediate slot cleanup"), Forge->IsVacant() && !Apprentice->Abilities->IsAbilityExecuting(Ability_Interact));
	Apprentice->Abilities->RemoveStateTag(State_Stunned);
	Evaluate(Apprentice);
	TestTrue(TEXT("Hot plug"), Apprentice->Scheduler->AddReaction(TEXT("400002")) &&
		Apprentice->Scheduler->MoveReaction(2, -1) && Apprentice->Scheduler->MoveReaction(1, -1));
	Town->StartBanditRaid();
	for (const auto& Pair : Roster)
	{
		Pair.Value->Scheduler->Start();
		Evaluate(Pair.Value);
	}
	TestTrue(TEXT("Trace falls through missing ability"),
		Apprentice->Scheduler->GetSnapshot().Trace[0].Reason.Contains(TEXT("缺失能力")));
	TestTrue(TEXT("Higher reaction interrupts"), Evaluate(Apprentice) == TEXT("400001") && Forge->IsVacant());
	TestTrue(TEXT("Shelter reuses the sleep binding without matching a group"),
		Apprentice->Scheduler->GetSnapshot().Current.Context.TargetId==Apprentice->BindingIds.FindRef("HomeBed"));
	TestTrue(TEXT("Disable, remove, restore"), Apprentice->Scheduler->ToggleReaction(0) && Apprentice->Scheduler->RemoveReaction(0));
	Apprentice->Scheduler->RestoreDefaults();
	TestTrue(TEXT("Defenders execute"), Smith->Abilities->IsAbilityExecuting(Ability_Combat) &&
		Guard->Abilities->IsAbilityExecuting(Ability_Combat) && Smith->Abilities->HasStateTag(State_InCombat));
	Smith->Abilities->AddStateTag(State_Disarmed);
	TestFalse(TEXT("Disarm cancels immediately"), Smith->Abilities->HasStateTag(State_InCombat));
	Evaluate(Smith);
	TestTrue(TEXT("Trace shows block"), Smith->Scheduler->GetSnapshot().Trace[0].Reason.Contains(TEXT("状态阻塞")));
	Smith->Abilities->RemoveStateTag(State_Disarmed);
	Evaluate(Smith);
	for (const auto& Pair : Roster)
	{
		if (Pair.Value->Identity.Faction == ENPCFaction::Bandit)
			TestTrue(TEXT("Raiders attack"), Evaluate(Pair.Value) == TEXT("400008") &&
				Pair.Value->Abilities->IsAbilityExecuting(Ability_Combat));
		if (Pair.Key == TEXT("100003") || Pair.Key == TEXT("100004"))
			TestTrue(TEXT("Residents flee"), Evaluate(Pair.Value) == TEXT("400001"));
	}
	Town->SetMinuteOfDay(1290);
	Town->StopBanditRaid();
	for (const auto& Pair : Roster)
	{
		Evaluate(Pair.Value);
		const auto& State = Pair.Value->Scheduler->GetSnapshot();
		TestTrue(Pair.Key.ToString(), State.Current.WinningSource == ENPCSource::Schedule &&
			State.Current.WinningRowId == State.ScheduleId && Pair.Value->Abilities->IsAbilityExecuting(State.Current.AbilityTag));
	}
	Seat->MaxSlots = 2;
	Seat->PlanApproach(Smith);
	Seat->PlanApproach(Apprentice);
	TestTrue(TEXT("Distinct approach points before claiming"), Seat->IsVacant() &&
		FVector::Dist2D(Seat->GetStandLocation(Smith), Seat->GetStandLocation(Apprentice)) >= 100.);
	TestTrue(TEXT("Two seats"), Seat->TryClaimSlot(Smith) && Seat->TryClaimSlot(Apprentice) && !Seat->IsVacant());
	Seat->MarkSeatedNeedsService(Smith);
	Seat->MarkSeatedNeedsService(Apprentice);
	Seat->CompleteService();
	TestTrue(TEXT("Other guest still pending"), Seat->NextGuest() == Apprentice && Seat->bNeedsService);
	Town->SetMinuteOfDay(1320);
	TestTrue(TEXT("22:00 safe close"), Evaluate(Keeper) == TEXT("400006") &&
		!Door->bIsDoorOpen && Seat->IsVacant() && !Seat->bNeedsService);
	Town->ToggleTavernDoor();
	Evaluate(Keeper);
	TestTrue(TEXT("Manual opening survives keeper arbitration"), Door->bIsDoorOpen && Town->GetEnvironment().bManualDoor);
	Town->ToggleTavernDoor();
	TestFalse(TEXT("Manual close"), Door->bIsDoorOpen);
	Town->SetMinuteOfDay(-30.f);
	TestTrue(TEXT("Clock wraps and restores door schedule"), !Town->GetEnvironment().bManualDoor &&
		Town->GetEnvironment().MinuteOfDay == 1410.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownProgramTest,"EcoForge.Town.CompositeActions",
	EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FTownProgramTest::RunTest(const FString&)
{
	using namespace TownTags;
	auto* World=UWorld::CreateWorld(EWorldType::Game,false);
	if (!World) return false;
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
	auto* Town=World->GetSubsystem<UTownWorldSubsystem>();
	if (!Town || !Town->ReloadTownDatabase()) return false;
	auto* NPC=World->SpawnActor<ATownNPCCharacter>();
	auto* Bed=World->SpawnActor<ATownWorldObject>();
	auto* Other=World->SpawnActor<ATownWorldObject>();
	if (!NPC || !Bed || !Other) return false;
	for (auto* O : {Bed,Other}) { O->ObjectTag=Interact_Bed; Town->RegisterObject(O); }
	NPC->BindingIds.Add(TEXT("MyBed"),Bed->InstanceId);
	Bed->OwnerTag=Owner_Blacksmith;
	Other->OwnerTag=Owner_Blacksmith;
	auto& DB=Town->Database;
	if (!TestTrue(TEXT("Native flow registry"), DB.Abilities.FindChecked(Ability_Patrol).AbilityClass==UNPCAbility_Program::StaticClass()
		&& DB.Abilities.FindChecked(Ability_ServeCustomer).AbilityClass==UNPCAbility_Program::StaticClass())) return false;
	auto& Def=DB.Abilities.FindChecked(Ability_Patrol);
	Def.ActivationFunctions.Reset();
	Def.Steps.Reset();
	auto Add=[&](FName Op,FString Arg=TEXT(""),float Seconds=0){
		auto& S=Def.Steps.AddDefaulted_GetRef(); S.Op=Op; S.Arg=Arg; S.Seconds=Seconds;
	};
	Add("GetBinding","MyBed"); Add("ReserveObject"); Add("Interact"); Add("Wait","",5); Add("ReleaseObject");
	Def.RequiredFunctions=FTownProgram::Functions(Def.Steps);
	FString Problem;
	TestTrue(TEXT("Valid example"),FTownProgram::Validate(Def.Steps,Problem));
	auto Identity=*DB.FindIdentity(TEXT("100001"));
	if (!Identity.GrantedAbilities.ContainsByPredicate([](const auto& G){ return G.AbilityTag == Ability_Patrol; }))
		Identity.GrantedAbilities.Add({Ability_Patrol, {}});
	if (!NPC->InitializeNPC(TEXT("100001"),Identity)) return false;
	auto* Abilities=NPC->Abilities.Get();
	TestTrue(TEXT("Binding selects correct bed"),Abilities->ExecuteAbility(Ability_Patrol,{}) && Bed->IsOccupiedBy(NPC) &&
		Other->IsVacant() && NPC->GetInteractionPose()==ETownInteractionPose::Sleep);
	DB.States.FindChecked(State_Disarmed).BlockedFunctions.Add(TEXT("Time"));
	Abilities->AddStateTag(State_Disarmed);
	TestTrue(TEXT("Summary is not an activation gate for optional steps"),Abilities->IsAbilityAvailable(Ability_Patrol));
	TestTrue(TEXT("Block current step releases only own reservation"),Bed->IsVacant() && !Abilities->IsAbilityExecuting(Ability_Patrol));
	Abilities->RemoveStateTag(State_Disarmed);
	NPC->BindingIds.Reset();
	Abilities->ExecuteAbility(Ability_Patrol,{});
	TestTrue(TEXT("Missing binding does not steal another bed"),Bed->IsVacant() && Other->IsVacant() && !Abilities->IsAbilityExecuting(Ability_Patrol));
	TestFalse(TEXT("Failed program waits before retry"),Abilities->CanExecuteAbility(Ability_Patrol,{}));
	Town->UnregisterObject(Other);
	Other->InstanceId=Bed->InstanceId;
	Town->RegisterObject(Other);
	TestNull(TEXT("Duplicate IDs fail closed"),Town->FindInstance(Bed->InstanceId));
	Town->UnregisterObject(Other);
	Other->InstanceId=FGuid::NewGuid();
	Town->RegisterObject(Other);
	NPC->BindingIds.Add(TEXT("MyBed"),Other->InstanceId);
	Town->SetMinuteOfDay(30);
	auto& Schedule=DB.Schedules.FindChecked(DB.ScheduleIds.FindChecked(TEXT("100001"))[0]);
	Schedule.TargetBinding=TEXT("MyBed");
	NPC->Scheduler->Start();
	TestTrue(TEXT("Schedule matches the bound object among same-owner beds"),Other->IsOccupiedBy(NPC) && Bed->IsVacant());
	Schedule.TargetBinding=TEXT("Missing");
	NPC->Scheduler->EvaluateNow(TEXT("Test"));
	TestTrue(TEXT("Missing schedule binding cannot use any other bed"),Other->IsVacant() && Bed->IsVacant());
	NPC->Scheduler->Stop();

	// Simulate two independently streamed levels, including a replacement actor at the same address.
	Town->UnregisterObject(Bed);
	Bed->BindingKey=TEXT("Home.Bed");
	auto* Marker=World->SpawnActor<ATownNPCSpawner>();
	if (!Marker) return false;
	Marker->NPCId=TEXT("100001");
	Marker->BindingKeys.Add(TEXT("MyBed"),Bed->BindingKey);
	DB.Identities.FindChecked(DB.Masters.FindChecked(Marker->NPCId).IdentityRowId)=Identity;
	Schedule.RequiredAbilityTag=Ability_Patrol;
	Schedule.TargetBinding=NAME_None;
	Town->RegisterSpawner(Marker);
	Town->RegisterSpawner(Marker);
	if (!TestEqual(TEXT("Late marker spawns once"),Town->GetNPCs().Num(),1)) return false;
	auto* Guest=Town->GetNPCs()[0].Get();
	if (!Guest) return false;
	TestTrue(TEXT("Absent level waits despite another valid bed"), !Guest->ResolveBinding("MyBed") &&
		Other->IsVacant() && !Guest->Abilities->IsAbilityExecuting(Ability_Patrol));
	Town->RegisterObject(Bed);
	Guest->BindingIds.Add(TEXT("OtherBed"),Other->InstanceId);
	Schedule.TargetBinding=TEXT("OtherBed");
	Guest->Scheduler->EvaluateNow(TEXT("Conflicting schedule"));
	TestTrue(TEXT("Schedule and opening lookup must agree"),Bed->IsVacant() && Other->IsVacant() &&
		Guest->Scheduler->GetSnapshot().ScheduleStatus.Contains(TEXT("绑定冲突")));
	Schedule.TargetBinding=NAME_None;
	Guest->Scheduler->EvaluateNow(TEXT("Loaded"));
	TestTrue(TEXT("Opening GetBinding resumes at the exact bed"),Bed->IsOccupiedBy(Guest) && Other->IsVacant());
	Town->UnregisterObject(Bed);
	TestTrue(TEXT("Unload cancels wait and releases slot immediately"),Bed->IsVacant() &&
		!Guest->Abilities->IsAbilityExecuting(Ability_Patrol) && !Guest->ResolveBinding("MyBed"));
	Town->UnregisterObject(Other);
	Other->BindingKey=Bed->BindingKey;
	Town->RegisterObject(Other);
	TestTrue(TEXT("A new actor with a new GUID resolves by address"),Guest->ResolveBinding("MyBed")==Other);
	Town->RegisterObject(Bed);
	TestNull(TEXT("Ambiguous address is never resolved"),Guest->ResolveBinding("MyBed"));
	Town->UnregisterObject(Bed);
	TestTrue(TEXT("Removing duplicate restores binding"),Guest->ResolveBinding("MyBed")==Other);
	Town->UnregisterSpawner(Marker);
	TestTrue(TEXT("Marker unload removes spawned NPC"),Town->GetNPCs().IsEmpty() && !IsValid(Guest));
	Town->RegisterSpawner(Marker);
	TestTrue(TEXT("Marker reload rejoins loaded bed"),Town->GetNPCs().Num()==1 &&
		Other->IsOccupiedBy(Town->GetNPCs()[0].Get()));
	Town->UnregisterSpawner(Marker);
	TestTrue(TEXT("Marker unload releases bed"),Other->IsVacant());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownReactionFilterTest, "EcoForge.Town.LightweightReactions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTownReactionFilterTest::RunTest(const FString&)
{
	using namespace TownTags;
	using C = ENPCReactionCondition;
	auto* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!World) return false;
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
	auto* Town = World->GetSubsystem<UTownWorldSubsystem>();
	if (!Town || !Town->ReloadTownDatabase()) return false;
	auto& DB = Town->Database;
	const FName Id(TEXT("100001")), First(TEXT("400002")), Second(TEXT("400001"));
	auto& Slots = DB.Masters.FindChecked(Id).Reactions;
	Slots.Reset();
	for (FName Key : {First, Second})
	{
		Slots.AddDefaulted_GetRef().ReactionId = Key;
		auto& Rule = DB.Reactions.FindChecked(Key);
		Rule = FNPCReactionRow();
		Rule.TriggerType = ENPCReactionTrigger::TownUnderAttack;
		Rule.TimeWindowEnd = 1440;
		Rule.RequiredAbilityTag = Ability_Wait;
		Rule.ActionLabel = Key.ToString();
	}
	auto& Rule = DB.Reactions.FindChecked(First);
	Rule.ExtraCondition = C::OutsideArea;
	Rule.ExtraValue = TEXT("Area.Town");
	auto* NPC = World->SpawnActor<ATownNPCCharacter>();
	if (!NPC || !NPC->InitializeNPC(Id, *DB.FindIdentity(Id))) return false;
	auto* Scheduler = NPC->Scheduler.Get();
	Scheduler->Start();
	ON_SCOPE_EXIT { Scheduler->Stop(); };
	auto Winner = [&]() {
		Scheduler->EvaluateNow(TEXT("轻量反应测试"));
		return Scheduler->GetSnapshot().Current.WinningRowId;
	};
	const auto& Snapshot = Scheduler->GetSnapshot();
	Town->StartBanditRaid();
	TestTrue(TEXT("Unknown area does not match a negative test"), Winner() == Second &&
		Snapshot.Trace.Num() == 2 && Snapshot.Trace[0].Reason.Contains(TEXT("区域未配置")));
	auto* Area = World->SpawnActor<ATownArea>();
	if (!Area) return false;
	Area->AreaTags.AddTag(FGameplayTag::RequestGameplayTag(Rule.ExtraValue));
	Town->RegisterArea(Area);
	TestTrue(TEXT("Inside town skips return"), Winner() == Second);
	NPC->SetActorLocation(FVector(1000,0,0));
	TestTrue(TEXT("Outside town takes priority"), Winner() == First && Snapshot.Trace[0].bHit &&
		Snapshot.Trace[1].Reason.Contains(TEXT("未评估")));
	const int32 Starts = Snapshot.StateHistory.Num();
	for (int32 I=0; I<20; ++I) Winner();
	TestEqual(TEXT("Same decision does not interrupt itself"), Snapshot.StateHistory.Num(), Starts);
	Scheduler->MoveReaction(1,-1);
	TestTrue(TEXT("Order changes character response"), Winner() == Second);
	Scheduler->MoveReaction(0,1);
	Town->UnregisterArea(Area);
	TestTrue(TEXT("Unloaded area is unknown"), Winner() == Second);
	Rule.ExtraCondition = C::CanUseAbility;
	Rule.ExtraValue = TEXT("Ability.Combat");
	TestTrue(TEXT("Combat available"), Winner() == First);
	NPC->Abilities->AddStateTag(State_Disarmed);
	TestTrue(TEXT("Blocked combat causes fallback"), Winner() == Second);
	Rule.ExtraCondition = C::HasAbility;
	TestTrue(TEXT("Disarmed still owns combat"), Winner() == First);
	Rule.ExtraCondition = C::HasState;
	Rule.ExtraValue = TEXT("State.Disarmed");
	TestTrue(TEXT("State predicate hits"), Winner() == First);
	NPC->Abilities->RemoveStateTag(State_Disarmed);
	TestTrue(TEXT("State predicate clears"), Winner() == Second);
	Town->StopBanditRaid();
	Rule.TriggerType = ENPCReactionTrigger::Raining;
	Rule.ExtraCondition = C::Safe;
	Rule.ExtraValue = NAME_None;
	Town->SetWeather(ETownWeatherType::Rainy);
	TestTrue(TEXT("Rain while safe"), Winner() == First);
	Town->SetWeather(ETownWeatherType::Stormy);
	TestTrue(TEXT("Rain includes storm"), Winner() == First);
	Town->StartBanditRaid();
	TestTrue(TEXT("Rain yields to raid"), Winner() == Second);
	Town->StopBanditRaid();
	Town->SetWeather(ETownWeatherType::Sunny);
	TestTrue(TEXT("Sun clears weather reaction"), Winner() != First);
	const int32 Day = Town->GetEnvironment().DayIndex;
	const float Minute = Town->GetEnvironment().MinuteOfDay;
	Town->NextDay();
	TestTrue(TEXT("Next day keeps clock"), Town->GetEnvironment().DayIndex == Day+1 &&
		Town->GetEnvironment().MinuteOfDay == Minute);
	return true;
}

static void SetUpAttackPerformance(FNPCAbilityDefinitionRow& Def)
{
	Def.ActivationFunctions.Reset();
	Def.Steps.Reset();
	auto Add = [&](FName Op, FString Arg=TEXT("")){
		auto& Step=Def.Steps.AddDefaulted_GetRef(); Step.Op=Op; Step.Arg=Arg;
	};
	Add("FindNPC","100001"); Add("MoveTo"); Add("FaceTarget"); Add("AttackOnce"); Add("Say",TEXT("你这个负心汉！")); Add("End");
	Def.RequiredFunctions=FTownProgram::Functions(Def.Steps);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownOncePIETest, "EcoForge.Town.Showcase.OncePIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTownOncePIETest::RunTest(const FString&)
{
	using namespace TownTags;
	if (AutomationCommon::GetAnyGameWorld()) return false;
	ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/EcoForge/Maps/L_EcoForge_Showcase")));
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this,Started=FPlatformTime::Seconds(),Stage=0,Since=0.,Swings=0,bLast=false]() mutable {
		if (FPlatformTime::Seconds()-Started>50.)
		{
			AddError(FString::Printf(TEXT("Noon visit timed out at stage %d, %d swings"),Stage,Swings));
			return true;
		}
		auto* World=AutomationCommon::GetAnyGameWorld();
		auto* Town=World ? World->GetSubsystem<UTownWorldSubsystem>() : nullptr;
		if (!Town || World->WorldType!=EWorldType::PIE || Town->GetNPCs().IsEmpty()) return false;
		ATownNPCCharacter *Hua=nullptr, *Smith=nullptr;
		for (const auto& Ref : Town->GetNPCs())
		{
			if (Ref.IsValid() && Ref->NPCId=="100004") Hua=Ref.Get();
			if (Ref.IsValid() && Ref->NPCId=="100001") Smith=Ref.Get();
		}
		if (!Hua || !Smith) return false;
		if (!Stage)
		{
			Town->SetClockPaused(true);
			Town->SetMinuteOfDay(720);
			Stage=1;
			return false;
		}
		auto& DB=Town->Database;
		const auto& State=Hua->Scheduler->GetSnapshot();
		if (Stage==1)
		{
			if (Smith->GetInteractionPose()!=ETownInteractionPose::Work || State.ScheduleId.IsNone()) return false;
			// Change just this instance's program and the copied runtime schedule in PIE.
			auto Def=DB.Abilities.FindChecked(Ability_Patrol);
			SetUpAttackPerformance(Def);
			UNPCAbility_Program* Program=nullptr;
			for (TObjectIterator<UNPCAbility_Program> It; It; ++It)
				if (*It==Hua->Abilities->FindAbility(Ability_Patrol)) { Program=*It; break; }
			if (!TestNotNull(TEXT("Hua has a program instance"),Program)) return true;
			Hua->Abilities->CancelCurrentAbility();
			Program->Initialize(Hua->Abilities,Def);
			auto& Row=DB.Schedules.FindChecked(State.ScheduleId);
			Row.RequiredAbilityTag=Ability_Patrol;
			Row.TargetObjectTag=FGameplayTag(); Row.TargetBinding=NAME_None; Row.bUseOwnerFilter=false;
			Row.Alternatives.Reset(); Row.bOncePerSlot=true;
			Hua->Scheduler->EvaluateNow(TEXT("中午找铁匠"));
			AddInfo(FString::Printf(TEXT("Noon starting distance %.0f cm"), Hua->GetDistanceTo(Smith)));
			Stage=2;
			return false;
		}
		if (Hua->bPlayingAttackOnce && !bLast)
		{
			++Swings;
			TestTrue(TEXT("Reached the intended smith before swinging"),Hua->GetDistanceTo(Smith)<=210.f);
			AddInfo(FString::Printf(TEXT("Noon swing %d at %.0f cm"),Swings,Hua->GetDistanceTo(Smith)));
		}
		bLast=Hua->bPlayingAttackOnce;
		if (Stage==2 && State.ScheduleStatus==TEXT("本时段已完成"))
		{
			TestEqual(TEXT("Line after swing"),Hua->Dialogue,FString(TEXT("你这个负心汉！")));
			Since=World->GetTimeSeconds();
			Stage=3;
		}
		if (Stage==3 && World->GetTimeSeconds()-Since>3.)
		{
			TestEqual(TEXT("One performance across repeated scheduler pulses"),Swings,1);
			TestTrue(TEXT("Smith keeps working"),Smith->GetInteractionPose()==ETownInteractionPose::Work);
			// Only change the execution policy. The same program can now repeat.
			DB.Schedules.FindChecked(State.ScheduleId).bOncePerSlot=false;
			Stage=4;
		}
		return Stage==4 && Swings>=3;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	return true;
}

// Run a temporary program on the live navigation mesh. No changes to the level or tables.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownVisitPIETest, "EcoForge.Town.Showcase.AtomsPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTownVisitPIETest::RunTest(const FString&)
{
	using namespace TownTags;
	if (AutomationCommon::GetAnyGameWorld()) return false;
	ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/EcoForge/Maps/L_EcoForge_Showcase")));
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this,Started=FPlatformTime::Seconds(),Stage=0,Origin=FVector::ZeroVector,
		StartSpeed=0.f,Nearest=1.e9]() mutable {
		if (FPlatformTime::Seconds()-Started>55.)
		{
			AddError(FString::Printf(TEXT("Visit timed out at stage %d"),Stage));
			return true;
		}
		auto* World=AutomationCommon::GetAnyGameWorld();
		auto* Town=World ? World->GetSubsystem<UTownWorldSubsystem>() : nullptr;
		if (!Town || World->WorldType!=EWorldType::PIE || Town->GetNPCs().IsEmpty()) return false;
		ATownNPCCharacter *Hua=nullptr, *Smith=nullptr;
		for (const auto& Ref : Town->GetNPCs())
		{
			if (Ref.IsValid() && Ref->NPCId=="100004") Hua=Ref.Get();
			if (Ref.IsValid() && Ref->NPCId=="100001") Smith=Ref.Get();
		}
		if (!Hua || !Smith) return false;
		if (Stage==0)
		{
			Town->SetClockPaused(true);
			Town->SetMinuteOfDay(720);
			Town->SetWeather(ETownWeatherType::Sunny);
			Stage=1;
			return false;
		}
		auto* Abilities=Hua->Abilities.Get();
		if (Stage==1)
		{
			if (Smith->GetInteractionPose()!=ETownInteractionPose::Work || !World->GetFirstPlayerController() || Hua->Scheduler->GetSnapshot().ScheduleId.IsNone()) return false;
			const auto& Working=Smith->Scheduler->GetSnapshot().Current;
			auto Def=Town->GetDatabase().Abilities.FindChecked(Ability_Patrol);
			Def.ActivationFunctions.Reset();
			Def.Steps.Reset();
			auto Add=[&](FName Op,FString Arg=TEXT(""),float Duration=0.f,int32 Failure=0){
				auto& S=Def.Steps.AddDefaulted_GetRef();
				S.Op=Op; S.Arg=Arg; S.Seconds=Duration; S.OnFailure=Failure;
			};
			Add("CheckWeather","Sunny"); Add("CheckRaid","Safe"); Add("TimeWindow","720-780");
			Add("FindLocalNPC","100001"); Add("RememberTarget","Smith"); Add("FindPlayer"); Add("RecallTarget","Smith");
			Add("TargetActivity",Working.WinningRowId.ToString()); Add("TargetAbility",Working.AbilityTag.ToString());
			Add("WaitForTargetActivity",Working.ActivityLabel,1);
			Add("WaitForTargetNear","1",.3f,13); Add("Abort","Timeout branch was skipped");
			Add("SavePosition"); Add("SetSpeed","450"); Add("FollowTarget","155",8);
			Add("FaceTarget"); Add("PlayEmote","Wave"); Add("ClearFocus"); Add("ReturnToPosition","",15);
			Add("End");
			FString Error;
			if (!FTownProgram::Validate(Def.Steps,Error)) { AddError(Error); return true; }
			Origin=Hua->GetActorLocation();
			StartSpeed=Hua->GetCharacterMovement()->MaxWalkSpeed;
			Abilities->CancelCurrentAbility();
			auto* Program=CastChecked<UNPCAbility_Program>(const_cast<UNPCAbility*>(Abilities->FindAbility(Ability_Patrol)));
			Program->Initialize(Abilities,Def);
			// Point the current slot at the program in this play session only.
			const FName Id=Hua->Scheduler->GetSnapshot().ScheduleId;
			auto& Slot=Town->Database.Schedules.FindChecked(Id);
			Slot.RequiredAbilityTag=Ability_Patrol;
			Slot.TargetObjectTag=FGameplayTag(); Slot.TargetBinding=NAME_None; Slot.bUseOwnerFilter=false;
			Slot.Alternatives.Reset(); Slot.bOncePerSlot=true;
			Hua->Scheduler->EvaluateNow(TEXT("到铁匠身边挥手后返回"));
			Stage=2;
			return false;
		}
		Nearest=FMath::Min(Nearest,double(Hua->GetDistanceTo(Smith)));
		if (Abilities->IsAbilityExecuting(Ability_Patrol)) return false;
		const double Back=FVector::Dist2D(Origin,Hua->GetActorLocation());
		AddInfo(FString::Printf(TEXT("Visit closest %.0f cm, return error %.0f cm, last step %s"),Nearest,Back,*Abilities->LastActionResult));
		TestEqual(TEXT("Reached End after timeout, follow and return"),Abilities->LastActionResult,FString(TEXT("完成")));
		TestTrue(TEXT("Came close to the original smith and returned"),Nearest<260. && Back<=75.);
		TestEqual(TEXT("Speed restored on completion"),Hua->GetCharacterMovement()->MaxWalkSpeed,StartSpeed);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownAtomTest, "EcoForge.Town.AtomLibrary",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTownAtomTest::RunTest(const FString&)
{
	using namespace TownTags;
	auto Step=[](FName Op,FString Arg=TEXT(""),float Seconds=0.f,int32 Fail=0){
		FTownAction S;
		S.Op=Op; S.Arg=Arg; S.Seconds=Seconds; S.OnFailure=Fail;
		return S;
	};
	FString Problem;
	for (auto Bad : {Step("TimeWindow","0-1441"),Step("TimeWindow","30-30"),Step("TimeWindow","0-300abc"),
		Step("WaitRandom","4",3),Step("StunTarget","",31),Step("WaitForTargetNear","100"),
		Step("RememberTarget"," "),Step("FindVisibleNPC","000001"),Step("PlayEmote","/Game/Bad"),
		Step("FollowTarget","5",1),Step("SetSpeed","9000"),Step("SayRandom","a| |b"),Step("InArea","State.Dead"),
		Step("TargetAbility","Area.Town"),Step("Abort","",0,2)})
		TestFalse(Bad.Op.ToString(),FTownProgram::Validate({Bad,Step("End")},Problem));
	TestTrue(TEXT("Abort is a failure in preview"),FTownProgram::Simulate({Step("Abort")}).Contains(TEXT("失败并清理")));

	auto* World=UWorld::CreateWorld(EWorldType::Game,false);
	if (!World) return false;
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	bool bDeferred=false;
	ON_SCOPE_EXIT { if (!bDeferred) { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); } };
	auto* Town=World->GetSubsystem<UTownWorldSubsystem>();
	if (!Town || !Town->ReloadTownDatabase()) return false;
	Town->SetMinuteOfDay(1);
	auto& DB=Town->Database;
	auto Spawn=[&](FName Id,double X) {
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride=ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		auto* NPC=World->SpawnActor<ATownNPCCharacter>(FVector(X,0,0),FRotator::ZeroRotator,Params);
		auto Identity=*DB.FindIdentity(Id);
		if (!Identity.GrantedAbilities.ContainsByPredicate([](const auto& G){return G.AbilityTag==Ability_Patrol;}))
			Identity.GrantedAbilities.Add({Ability_Patrol,{}});
		if (!NPC || !NPC->InitializeNPC(Id,Identity)) return static_cast<ATownNPCCharacter*>(nullptr);
		Town->NPCs.Add(NPC);
		return NPC;
	};
	auto* A=Spawn("100004",0);
	auto* Smith=Spawn("100001",120);
	auto* Far=Spawn("100001",880);
	auto* Seat=World->SpawnActor<ATownWorldObject>();
	if (!A || !Smith || !Far || !Seat) return false;
	World->GetTimerManager().Tick(0.f);
	auto Run=[&](TArray<FTownAction> Steps,FNPCAbilityContext Context=FNPCAbilityContext()){
		const bool Valid=FTownProgram::Validate(Steps,Problem);
		if (!TestTrue(TEXT("Valid combination ")+Problem,Valid)) return false;
		A->Abilities->CancelCurrentAbility();
		auto Def=DB.Abilities.FindChecked(Ability_Patrol);
		Def.ActivationFunctions.Reset();
		Def.Steps=MoveTemp(Steps);
		Def.RequiredFunctions=FTownProgram::Functions(Def.Steps);
		auto* Program=CastChecked<UNPCAbility_Program>(const_cast<UNPCAbility*>(A->Abilities->FindAbility(Ability_Patrol)));
		Program->Initialize(A->Abilities,Def);
		return A->Abilities->ExecuteAbility(Ability_Patrol,Context);
	};
	const float Speed=A->GetCharacterMovement()->MaxWalkSpeed;
	TestTrue(TEXT("Start composite"),Run({Step("TimeWindow","1320-360"),Step("FindLocalNPC","100001"),
		Step("RememberTarget","smith"),Step("FindNPC","199999",0,5),Step("RecallTarget","smith"),Step("HasTarget"),
		Step("WithinDistance","200"),Step("WaitForTargetNear","150",1),Step("SavePosition"),Step("ReturnToPosition"),
		Step("StunTarget","",1),Step("TargetHasState","State.Stunned"),Step("SetSpeed","225"),Step("Wait","",10)}));
	TestTrue(TEXT("Stun and speed apply to their respective actors"),Smith->Abilities->HasStateTag(State_Stunned) &&
		!Far->Abilities->HasStateTag(State_Stunned) && A->GetCharacterMovement()->MaxWalkSpeed==225.f);
	A->Abilities->CancelCurrentAbility();
	TestTrue(TEXT("Cancel restores speed only"),A->GetCharacterMovement()->MaxWalkSpeed==Speed &&
		Smith->Abilities->HasStateTag(State_Stunned));
	Smith->Abilities->ApplyTimedStun(.1f);
	Far->Abilities->AddStateTag(State_Stunned);
	Far->Abilities->ApplyTimedStun(.2f);
	TestTrue(TEXT("Expired memory takes forward failure branch"),Run({Step("RecallTarget","smith",0,3),Step("Abort"),
		Step("SayRandom","hello|hi"),Step("End")}) && (A->Dialogue=="hello" || A->Dialogue=="hi"));
	for (const auto& Emote : ATownNPCCharacter::Emotes())
	{
		TestTrue(Emote.Key,Run({Step("PlayEmote",Emote.Key)}) && A->bPlayingAttackOnce);
		A->Abilities->CancelCurrentAbility();
		TestFalse(TEXT("Interrupt clears clip"),A->bPlayingAttackOnce);
	}
	FNPCAbilityContext Use;
	Use.TargetObject=Seat;
	Seat->MaxSlots=1;
	TestTrue(TEXT("Occupy seat"),Seat->TryClaimSlot(Smith));
	TestTrue(TEXT("Wait does not take the seat"),Run({Step("UseTarget"),Step("WaitForVacancy","",2),
		Step("IsVacant"),Step("Say","vacant"),Step("End")},Use) && Seat->IsOccupiedBy(Smith) && A->Abilities->IsAbilityExecuting(Ability_Patrol));
	Seat->ReleaseSlot(Smith);
	bDeferred=true;
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this,World,A,Smith,Far,Frame=GFrameCounter,Phase=0]() mutable {
		if (Frame==GFrameCounter) return false;
		Frame=GFrameCounter;
		if (Phase++==0)
		{
			World->GetTimerManager().Tick(.3f);
			TestTrue(TEXT("Vacancy resumes the sequence"),A->Dialogue=="vacant" && !A->Abilities->IsAbilityExecuting(TownTags::Ability_Patrol));
			TestTrue(TEXT("Shorter stun does not truncate"),Smith->Abilities->HasStateTag(TownTags::State_Stunned));
			return false;
		}
		World->GetTimerManager().Tick(1.f);
		TestFalse(TEXT("Timed stun expires on target"),Smith->Abilities->HasStateTag(TownTags::State_Stunned));
		TestTrue(TEXT("Manual stun survives expiry"),Far->Abilities->HasStateTag(TownTags::State_Stunned));
		Far->Abilities->RemoveStateTag(TownTags::State_Stunned);
		TestFalse(TEXT("Manual stun remains removable"),Far->Abilities->HasStateTag(TownTags::State_Stunned));
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
		return true;
	}));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownOnceScheduleTest, "EcoForge.Town.OnceSchedule",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTownOnceScheduleTest::RunTest(const FString&)
{
	using namespace TownTags;
	auto* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!World) return false;
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	bool bDeferred = false;
	ON_SCOPE_EXIT { if (!bDeferred) { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); } };
	auto* Town = World->GetSubsystem<UTownWorldSubsystem>();
	if (!Town || !Town->ReloadTownDatabase()) return false;
	auto& DB = Town->Database;
	const FName Hua("100004"), Smith("100001"), Noon("300991"), Morning("300992"), Evening("300993");
	// Reuse a registered program tag only in this transient world. No asset is modified.
	auto& Def = DB.Abilities.FindChecked(Ability_Patrol);
	SetUpAttackPerformance(Def);
	FString Problem;
	if (!TestTrue(TEXT("Valid attack performance"),FTownProgram::Validate(Def.Steps,Problem))) return false;
	auto Invalid = Def.Steps;
	Invalid[3].Arg=TEXT("damage");
	TestFalse(TEXT("Attack has no damage parameter"),FTownProgram::Validate(Invalid,Problem));
	FNPCScheduleRow Slot;
	TestFalse(TEXT("Existing schedules stay continuous"),Slot.bOncePerSlot);
	Slot.NPCId=Hua;
	Slot.StartMinute=720; Slot.EndMinute=780;
	Slot.RequiredAbilityTag=Ability_Patrol;
	Slot.ActivityLabel=TEXT("找铁匠");
	Slot.bOncePerSlot=true;
	DB.ScheduleIds.Add(Hua,{Morning,Noon,Evening});
	DB.Schedules.Add(Noon,Slot);
	Slot.StartMinute=780; Slot.EndMinute=1440;
	Slot.Alternatives.Add(static_cast<const FNPCScheduleActivity&>(Slot));
	DB.Schedules.Add(Evening,Slot);
	Slot.StartMinute=0; Slot.EndMinute=720; Slot.bContinuesPreviousDay=true;
	DB.Schedules.Add(Morning,Slot);
	auto& Raid=DB.Reactions.FindChecked("400002");
	Raid.RequiredAbilityTag=Ability_Wait; Raid.TargetObjectTag=FGameplayTag(); Raid.TargetBinding=NAME_None;
	auto& Reactions=DB.Masters.FindChecked(Hua).Reactions;
	Reactions.Reset();
	Reactions.AddDefaulted_GetRef().ReactionId="400002";
	Town->SetMinuteOfDay(720);
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride=ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	auto Spawn=[&](FName Id,double X){
		auto* NPC=World->SpawnActor<ATownNPCCharacter>(FVector(X,0,0),FRotator::ZeroRotator,Params);
		auto Identity=*DB.FindIdentity(Id);
		if (!Identity.GrantedAbilities.ContainsByPredicate([](const auto& G){return G.AbilityTag==Ability_Patrol;}))
			Identity.GrantedAbilities.Add({Ability_Patrol,{}});
		if (!NPC || !NPC->InitializeNPC(Id,Identity)) return static_cast<ATownNPCCharacter*>(nullptr);
		Town->NPCs.Add(NPC);
		return NPC;
	};
	auto* A=Spawn(Hua,0);
	auto* B=Spawn(Hua,20);
	auto* Target=Spawn(Smith,120);
	if (!A || !B || !Target) return false;
	World->GetTimerManager().Tick(0.f);
	A->Scheduler->Start();
	auto IsSwinging=[](ATownNPCCharacter* NPC){
		auto* Player=NPC->GetMesh()->GetSingleNodeInstance();
		return NPC->bPlayingAttackOnce && Player && !Player->IsLooping() && Player->GetCurrentAsset()==NPC->AnimAction;
	};
	A->UpdateCharacterAnimation();
	TestTrue(TEXT("Attack clip plays once and dialogue waits"),IsSwinging(A) && A->Dialogue.IsEmpty());
	TestTrue(TEXT("No combat or hostility"),!A->Abilities->HasStateTag(State_InCombat) && !A->IsHostileTo(*Target));
	Town->StartBanditRaid();
	A->Scheduler->EvaluateNow(TEXT("抢占"));
	TestTrue(TEXT("Interrupt cancels the clip before its line and allows the reaction to speak"),
		!IsSwinging(A) && A->Scheduler->GetSnapshot().Current.WinningSource==ENPCSource::Reaction && A->Dialogue==Raid.DialogueText);
	Town->StopBanditRaid();
	A->Scheduler->EvaluateNow(TEXT("恢复"));
	TestTrue(TEXT("Interrupted slot can retry"),IsSwinging(A));
	AddExpectedMessage(TEXT("1 FindNPC · 失败"),ELogVerbosity::Warning,EAutomationExpectedMessageFlags::Contains,1,false);
	bDeferred=true;
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this,World,Town,A,B,Target,IsSwinging,Noon,Evening,Frame=GFrameCounter,bNight=false]() mutable {
		if (GFrameCounter == Frame) return false;
		Frame=GFrameCounter;
		World->GetTimerManager().Tick(3.f);
		auto Evaluate=[](ATownNPCCharacter* NPC) -> const FNPCRuntimeSnapshot& {
			NPC->Scheduler->EvaluateNow(TEXT("测试复查")); return NPC->Scheduler->GetSnapshot();
		};
		if (bNight)
		{
			Town->NextDay(); Town->SetMinuteOfDay(1);
			TestTrue(TEXT("Both halves share one completion"),Evaluate(A).ScheduleStatus==TEXT("本时段已完成"));
			Town->SetMinuteOfDay(720);
			TestTrue(TEXT("Next day runs again"),Evaluate(A).Current.WinningRowId==Noon && IsSwinging(A));
			Town->NPCs.Remove(Target);
			Evaluate(B);
			TestTrue(TEXT("Missing requested NPC fails without consuming slot or targeting another actor"),
				!IsSwinging(B) && Evaluate(B).ScheduleStatus.Contains(TEXT("等待重试")));
			A->Scheduler->Stop(); B->Scheduler->Stop();
			World->DestroyWorld(false); GEngine->DestroyWorldContext(World);
			return true;
		}
		const auto& State=Evaluate(A);
		TestTrue(TEXT("Successful completion restores idle and speaks"),!IsSwinging(A) && A->CurrentAnim==A->AnimIdle &&
			A->Dialogue==TEXT("你这个负心汉！") && !Target->Abilities->HasStateTag(State_InCombat));
		TestTrue(TEXT("No fallback or restart after success"),State.ScheduleStatus==TEXT("本时段已完成") &&
			Evaluate(A).Current.WinningSource==ENPCSource::None);
		B->Scheduler->Start();
		TestTrue(TEXT("Other instance has its own noon slot"),Evaluate(B).Current.WinningRowId==Noon && IsSwinging(B));
		Town->StartBanditRaid();
		TestTrue(TEXT("Reactions still work"),Evaluate(A).Current.WinningSource==ENPCSource::Reaction);
		Town->StopBanditRaid();
		TestTrue(TEXT("Reaction does not reset completion"),Evaluate(A).Current.WinningSource==ENPCSource::None);
		Town->SetMinuteOfDay(1439);
		TestTrue(TEXT("Another slot can run same ability"),Evaluate(A).Current.WinningRowId==Evening && IsSwinging(A));
		Evaluate(B);
		bNight=true;
		return false;
	}));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownSuccessContinuationTest, "EcoForge.Town.SuccessContinuation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTownSuccessContinuationTest::RunTest(const FString&)
{
	using namespace TownTags;
	auto* World=UWorld::CreateWorld(EWorldType::Game,false);
	if (!World) return false;
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
	auto* Town=World->GetSubsystem<UTownWorldSubsystem>();
	if (!Town || !Town->ReloadTownDatabase()) return false;
	auto& DB=Town->Database;
	const FName OwnerId("100001"), First("300981"), Ordinary("300982"), Last("300983");
	auto& Ids=DB.ScheduleIds.FindChecked(OwnerId);
	Ids={First,Ordinary,Last};
	FNPCScheduleRow Night;
	Night.NPCId=OwnerId; Night.StartMinute=1380; Night.EndMinute=1440;
	Night.RequiredAbilityTag=Ability_Wait; Night.ActivityLabel=TEXT("单次测试");
	TestFalse(TEXT("Legacy rows do not pre-start another block"),Night.bStartNextOnSuccess);
	Night.bOncePerSlot=true; Night.bStartNextOnSuccess=true;
	DB.Schedules.Add(Last,Night);
	Night.StartMinute=0; Night.EndMinute=60; Night.bContinuesPreviousDay=true;
	DB.Schedules.Add(First,Night);
	FNPCScheduleRow Day;
	Day.NPCId=OwnerId; Day.StartMinute=60; Day.EndMinute=1380;
	Day.RequiredAbilityTag=Ability_Wait; Day.ActivityLabel=TEXT("普通日程");
	Day.Alternatives.Add(static_cast<const FNPCScheduleActivity&>(Day));
	Day.Alternatives[0].ActivityLabel=TEXT("另一项");
	DB.Schedules.Add(Ordinary,Day);
	TestTrue(TEXT("Both sides of midnight resolve to the same next slot"),
		DB.NextContinuousSlot(Ids,0)==Ordinary && DB.NextContinuousSlot(Ids,2)==Ordinary);
	DB.Schedules.FindChecked(Ordinary).bOncePerSlot=true;
	TestTrue(TEXT("No pre-start of a second one-shot"),DB.NextContinuousSlot(Ids,2).IsNone());
	DB.Schedules.FindChecked(Ordinary).bOncePerSlot=false;
	DB.Schedules.FindChecked(First).bContinuesPreviousDay=false;
	DB.Schedules.FindChecked(First).bOncePerSlot=false;
	TestTrue(TEXT("A last slot can lead to the first slot of tomorrow"),DB.NextContinuousSlot(Ids,2)==First);
	DB.Schedules.FindChecked(First)=Night;

	auto& Raid=DB.Reactions.FindChecked("400002");
	Raid.RequiredAbilityTag=Ability_Wait; Raid.TargetObjectTag=FGameplayTag(); Raid.TargetBinding=NAME_None;
	auto& Reactions=DB.Masters.FindChecked(OwnerId).Reactions;
	Reactions.Reset(); Reactions.AddDefaulted_GetRef().ReactionId="400002";
	Town->SetMinuteOfDay(1439);
	auto* NPC=World->SpawnActor<ATownNPCCharacter>();
	if (!NPC || !NPC->InitializeNPC(OwnerId,*DB.FindIdentity(OwnerId))) return false;
	NPC->InstanceId=FGuid(1,2,3,4);
	auto* Scheduler=NPC->Scheduler.Get();
	Scheduler->Start();
	ON_SCOPE_EXIT { Scheduler->Stop(); };
	const auto& State=Scheduler->GetSnapshot();
	auto Evaluate=[Scheduler]{ Scheduler->EvaluateNow(TEXT("接续测试")); };
	if (!TestTrue(TEXT("Before completion only the timed task runs"),
		State.Current.WinningRowId==Last && State.Current.Context.OnceSlot==Last)) return false;
	const auto Context=State.Current.Context;
	// At 00:15 there is a valid later block starting at 01:00. It still must not be
	// selected merely because an uncompleted task cannot find its binding.
	Town->SetMinuteOfDay(15);
	auto& Block=DB.Schedules.FindChecked(First);
	Block.TargetBinding="NotPlaced"; Block.TargetObjectTag=Interact_Bed;
	Evaluate();
	TestTrue(TEXT("No fallback through a success gate"),State.Current.WinningSource==ENPCSource::None &&
		State.ScheduleStatus.Contains(TEXT("等待重试")));
	Block.TargetBinding=NAME_None; Block.TargetObjectTag=FGameplayTag();
	Town->SetMinuteOfDay(1439);
	Evaluate();
	TestTrue(TEXT("Retry the original task"),State.Current.WinningRowId==Last);
	Scheduler->ReportCompletion(Context);
	Evaluate();
	const int32 Choice=State.Current.ChoiceIndex;
	TestTrue(TEXT("Immediately start next without duty, fallback or another completion marker"),
		State.Current.bEarlyStart && !State.Current.bBorrowed && State.Current.WinningRowId==Ordinary &&
		State.Current.Context.Duty.Row.IsNone() && State.Current.Context.OnceSlot.IsNone() &&
		State.ScheduleId==Last && State.StateHistory.Last().Describe().Contains(TEXT("提前执行")));
	// Make the next action itself unavailable without touching completion.
	auto& Following=DB.Schedules.FindChecked(Ordinary);
	Following.TargetObjectTag=Interact_Bed; Following.TargetBinding="NotPlaced";
	Following.Alternatives[0].TargetObjectTag=Interact_Bed; Following.Alternatives[0].TargetBinding="NotPlaced";
	Evaluate();
	TestTrue(TEXT("If the next activity is blocked, do not replay the one-shot"),
		State.Current.WinningSource==ENPCSource::None && State.ScheduleStatus.Contains(TEXT("等待接续")));
	Following=Day;
	Evaluate();
	TestTrue(TEXT("Only the next activity resumes"),State.Current.bEarlyStart && State.Current.ChoiceIndex==Choice);
	Town->StartBanditRaid(); Evaluate();
	TestTrue(TEXT("Reaction has priority after success"),State.Current.WinningSource==ENPCSource::Reaction);
	Town->StopBanditRaid(); Evaluate();
	TestTrue(TEXT("Resume continuation, not one-shot"),State.Current.bEarlyStart && State.Current.ChoiceIndex==Choice);
	Town->NextDay(); Town->SetMinuteOfDay(1); Evaluate();
	TestTrue(TEXT("Same continuation across midnight"),State.ScheduleId==First && State.Current.bEarlyStart &&
		State.Current.WinningRowId==Ordinary && State.Current.ChoiceIndex==Choice);
	Town->SetMinuteOfDay(60); Evaluate();
	TestTrue(TEXT("Natural boundary keeps the same weighted pick"),State.ScheduleId==Ordinary && !State.Current.bEarlyStart &&
		State.Current.ChoiceIndex==Choice);
	Town->SetMinuteOfDay(1380); Evaluate();
	TestTrue(TEXT("New evening starts a fresh occurrence"),State.Current.WinningRowId==Last &&
		State.Current.Context.OnceDay!=Context.OnceDay);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownWeightedScheduleTest, "EcoForge.Town.WeightedSchedule",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTownWeightedScheduleTest::RunTest(const FString&)
{
	using namespace TownTags;
	auto* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!World) return false;
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
	auto* Town = World->GetSubsystem<UTownWorldSubsystem>();
	if (!Town || !Town->ReloadTownDatabase()) return false;
	auto& DB = Town->Database;
	const FName Id(TEXT("100001"));
	const auto Ids = DB.ScheduleIds.FindChecked(Id);
	if (!TestTrue(TEXT("Split day fixture"), Ids.Num() >= 3)) return false;
	const FName EveningId = Ids.Last();
	auto& Evening = DB.Schedules.FindChecked(EveningId);
	Evening.RequiredAbilityTag = Ability_Wait;
	Evening.TargetObjectTag = FGameplayTag();
	Evening.TargetBinding = NAME_None;
	Evening.bUseOwnerFilter = false;
	Evening.ActivityLabel = TEXT("晚间休息");
	Evening.Weight = 7;
	Evening.Alternatives.Reset();
	auto& Second = Evening.Alternatives.AddDefaulted_GetRef();
	Second.RequiredAbilityTag = Ability_Wait;
	Second.ActivityLabel = TEXT("夜间看星星");
	Second.Weight = 3;
	auto& Morning = DB.Schedules.FindChecked(Ids[0]);
	const int32 MorningEnd = Morning.EndMinute;
	Morning = Evening;
	Morning.StartMinute = 0;
	Morning.EndMinute = MorningEnd;
	Morning.bContinuesPreviousDay = true;
	auto& Raid = DB.Reactions.FindChecked(TEXT("400002"));
	Raid.TargetObjectTag = FGameplayTag();
	Raid.RequiredAbilityTag = Ability_Wait;
	Raid.TargetBinding = NAME_None;
	Town->SetMinuteOfDay(1439);
	auto Spawn = [&](uint32 Key)
	{
		auto* NPC = World->SpawnActor<ATownNPCCharacter>();
		if (!NPC || !NPC->InitializeNPC(Id, *DB.FindIdentity(Id))) return static_cast<ATownNPCCharacter*>(nullptr);
		NPC->InstanceId = FGuid(17, 23, 42, Key);
		NPC->Scheduler->Start();
		return NPC;
	};
	auto* A = Spawn(1);
	auto* B = Spawn(2);
	if (!A || !B) return false;
	ON_SCOPE_EXIT { A->Scheduler->Stop(); B->Scheduler->Stop(); };
	auto Evaluate = [](ATownNPCCharacter* Who) -> const FNPCRuntimeSnapshot&
	{
		Who->Scheduler->EvaluateNow(TEXT("概率日程测试"));
		return Who->Scheduler->GetSnapshot();
	};
	const auto& State = Evaluate(A);
	const int32 First = State.ScheduleChoice;
	if (!TestTrue(TEXT("First roll selects exactly one candidate"), First >= 0 && First < 2 &&
		State.Current.ActivityLabel == Evening.Activity(First).ActivityLabel)) return false;
	for (int32 I=0; I<20; ++I) Evaluate(A);
	TestEqual(TEXT("Repeated decisions keep the pick"), State.ScheduleChoice, First);
	Town->StartBanditRaid();
	TestTrue(TEXT("Raid preempts the schedule"), Evaluate(A).Current.WinningSource == ENPCSource::Reaction);
	const auto& RaidEntry = State.StateHistory.Last();
	TestTrue(TEXT("The actual winning reaction explains the interruption independently of the wake-up"),
		RaidEntry.Transition == ENPCTransition::Interrupted && RaidEntry.PreviousActivity == Evening.Activity(First).ActivityLabel &&
		RaidEntry.Detail.Source.Contains(TEXT("400002")) && RaidEntry.Detail.Reason.Contains(TEXT("小镇遭受袭击")) &&
		!RaidEntry.Describe().Contains(TEXT("概率日程测试")));
	Town->StopBanditRaid();
	TestTrue(TEXT("Same choice after reaction"), Evaluate(A).Current.WinningSource == ENPCSource::Schedule &&
		State.Current.ChoiceIndex == First);
	const int32 History = State.StateHistory.Num();
	Town->SetTimeScale(2.f);
	Town->Tick(1.f);
	TestTrue(TEXT("Natural midnight keeps the activity without restarting"), Town->GetEnvironment().DayIndex == 1 &&
		Evaluate(A).ScheduleId == Ids[0] && State.Current.WinningRowId == EveningId &&
		State.Current.ChoiceIndex == First && State.StateHistory.Num() == History);

	// Invalidate only the selected branch. Restoring it must not steal the slot back.
	auto Missing = [&](int32 Index, bool bMissing)
	{
		auto& Activity = Index == 0 ? static_cast<FNPCScheduleActivity&>(Morning) : Morning.Alternatives[0];
		Activity.TargetObjectTag = bMissing ? FGameplayTag(Interact_Bed) : FGameplayTag();
		Activity.TargetBinding = bMissing ? FName(TEXT("MissingBed")) : NAME_None;
	};
	Missing(First, true);
	TestTrue(TEXT("Unavailable binding causes a single fallback"), Evaluate(A).ScheduleChoice == 1-First &&
		State.Current.ChoiceIndex == 1-First && !State.FallbackReason.IsEmpty());
	TestTrue(TEXT("Same-period fallback records why the original action stopped"),
		State.StateHistory.Last().Transition == ENPCTransition::Interrupted &&
		State.StateHistory.Last().Detail.Reason.Contains(TEXT("MissingBed")) &&
		State.StateHistory.Last().Describe().Contains(TEXT("改选")));
	Missing(First, false);
	TestEqual(TEXT("Recovered primary does not cause a flip"), Evaluate(A).ScheduleChoice, 1-First);
	Town->SetMinuteOfDay(800);
	Evaluate(A);
	Town->SetMinuteOfDay(1);
	TestEqual(TEXT("GM jump back preserves fallback"), Evaluate(A).ScheduleChoice, 1-First);
	Missing(0, true);
	Missing(1, true);
	TestTrue(TEXT("No available option stops execution"), Evaluate(A).Current.WinningSource == ENPCSource::None);
	TestTrue(TEXT("A blocked day without an alternative explains the wait"),
		State.StateHistory.Last().Describe().Contains(TEXT("等待重试")) &&
		State.StateHistory.Last().Detail.Reason.Contains(TEXT("MissingBed")));
	Town->StartBanditRaid();
	TestTrue(TEXT("Reaction is still available while the schedule is blocked"), Evaluate(A).Current.WinningSource == ENPCSource::Reaction);
	Town->StopBanditRaid();
	TestTrue(TEXT("Unmet schedule on reaction exit is a blocked start, not the cause of ending the reaction"),
		Evaluate(A).Current.WinningSource == ENPCSource::None && State.StateHistory.Last().Transition == ENPCTransition::Blocked &&
		State.StateHistory.Last().PreviousActivity == Morning.Activity(1-First).ActivityLabel);
	Missing(0, false);
	Missing(1, false);
	TestTrue(TEXT("Reevaluation recovers"), Evaluate(A).Current.WinningSource == ENPCSource::Schedule);
	A->Abilities->AddStateTag(State_Stunned);
	TestTrue(TEXT("A state interruption names both the state and affected ability"),
		Evaluate(A).Current.WinningSource == ENPCSource::None &&
		State.StateHistory.Last().Transition == ENPCTransition::Interrupted &&
		State.StateHistory.Last().Detail.Source == TEXT("状态系统") &&
		State.StateHistory.Last().Detail.Reason.Contains(TEXT("State.Stunned")) &&
		State.StateHistory.Last().Detail.Reason.Contains(TEXT("Ability.Wait")));
	A->Abilities->RemoveStateTag(State_Stunned);
	TestTrue(TEXT("The normal activity resumes once the state clears"),
		Evaluate(A).Current.WinningSource == ENPCSource::Schedule && State.StateHistory.Last().Transition == ENPCTransition::Resumed);

	Town->SetMinuteOfDay(1439);
	int32 Primary = 0, Different = 0;
	for (int32 Day=1; Day<=1000; ++Day)
	{
		if (Day > 1) Town->NextDay();
		const int32 Pick = Evaluate(A).ScheduleChoice;
		Primary += Pick == 0;
		Different += Pick != Evaluate(B).ScheduleChoice;
	}
	AddInfo(FString::Printf(TEXT("Weighted 7/3 · primary %d/1000 · independent instances differ %d/1000"), Primary, Different));
	TestTrue(TEXT("7:3 distribution over distinct days"), Primary > 630 && Primary < 770);
	TestTrue(TEXT("Instances with the same definition roll independently"), Different > 320 && Different < 520);
	const int32 Last = State.ScheduleChoice;
	A->Scheduler->Stop();
	A->Scheduler->Start();
	TestEqual(TEXT("Seed is reproducible after scheduler restart"), Evaluate(A).ScheduleChoice, Last);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownLogicalTargetsTest,"EcoForge.Town.LogicalTargets",
	EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FTownLogicalTargetsTest::RunTest(const FString&)
{
	using namespace TownTags;
	auto* World=UWorld::CreateWorld(EWorldType::Game,false);
	if (!World) return false;
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
	auto* Town=World->GetSubsystem<UTownWorldSubsystem>();
	if (!Town || !Town->ReloadTownDatabase()) return false;
	FTownObjectRecord Distant;
	Distant.Id=FGuid::NewGuid();
	Distant.Tag=Interact_Bed;
	Distant.Owner=Owner_Blacksmith;
	Distant.Location=Distant.Stand=FVector(200000.,0.,0.);
	Distant.Address=TEXT("Remote.Home");
	Town->DeclareObject(Distant);
	FTownObjectRecord Other=Distant;
	Other.Owner=Owner_Apprentice;
	Other.Address=NAME_None;
	for (int32 I=0;I<10000;++I)
	{
		Other.Id=FGuid(1,2,3,I);
		Other.Location=Other.Stand=FVector(I,0.,0.);
		Town->ObjectIndex.Put(Other);
	}
	const auto* Candidates=Town->GetObjectIndex().Candidates(Interact_Bed,Owner_Blacksmith);
	if (!TestTrue(TEXT("One owner candidate among 10001 same-type records"), Candidates && Candidates->Num()==1 &&
		Candidates->Contains(Distant.Id))) return false;
	AddInfo(TEXT("Logical targets: 10001 beds, 1 matching owner, 2 km destination"));
	Town->SetMinuteOfDay(30);
	auto& DB=Town->Database;
	auto& Def=DB.Abilities.FindChecked(Ability_Patrol);
	auto& Schedule=DB.Schedules.FindChecked(DB.ScheduleIds.FindChecked(TEXT("100001"))[0]);
	Def.Steps.Reset();
	auto Add=[&](FName Op,FString Arg=TEXT(""),float Seconds=0){
		auto& S=Def.Steps.AddDefaulted_GetRef(); S.Op=Op; S.Arg=Arg; S.Seconds=Seconds;
	};
	Add("GetBinding","Bed"); Add("MoveTo"); Add("Interact"); Add("Wait","",5); Add("ReleaseObject");
	Def.ActivationFunctions.Reset();
	Schedule.RequiredAbilityTag=Ability_Patrol;
	Schedule.bUseOwnerFilter=true;
	Schedule.TargetBinding=NAME_None;
	auto Identity=*DB.FindIdentity("100001");
	if (!Identity.GrantedAbilities.ContainsByPredicate([](const auto& G){ return G.AbilityTag == Ability_Patrol; }))
		Identity.GrantedAbilities.Add({Ability_Patrol, {}});
	auto* NPC=World->SpawnActor<ATownNPCCharacter>();
	if (!NPC || !NPC->InitializeNPC("100001",Identity)) return false;
	NPC->Scheduler->Start();
	ON_SCOPE_EXIT { NPC->Scheduler->Stop(); };
	auto Current=[&](){return NPC->Scheduler->GetSnapshot().Current.Context;};
	TestTrue(TEXT("Explicit group mode selects the distant matching bed"),
		Current().IsRemote() && Current().TargetId==Distant.Id && Current().TargetLocation.GetValue()==Distant.Stand);
	NPC->Abilities->AddStateTag(State_Stunned);
	NPC->Scheduler->EvaluateNow(TEXT("interrupted"));
	TestFalse(TEXT("No stale travel under interruption"),NPC->Abilities->IsAbilityExecuting(Ability_Patrol));
	NPC->Abilities->RemoveStateTag(State_Stunned);
	auto* Near=World->SpawnActor<ATownWorldObject>();
	Near->ObjectTag=Interact_Bed;
	Near->OwnerTag=Owner_Blacksmith;
	Town->RegisterObject(Near);
	NPC->Scheduler->EvaluateNow(TEXT("automatic"));
	TestTrue(TEXT("Self-owned nearest bed supplies live interaction"),Near->IsOccupiedBy(NPC) &&
		Town->GetObjectIndex().Find(Near->InstanceId)->OccupiedSlots==1);
	Schedule.bUseOwnerFilter=false;
	Schedule.TargetBinding=TEXT("HomeBed");
	NPC->Identity.OwnerTag={};
	NPC->BindingIds.Add(TEXT("HomeBed"),Distant.Id);
	NPC->Scheduler->EvaluateNow(TEXT("override"));
	TestTrue(TEXT("Per-spawner override wins over a closer available bed"),Current().IsRemote() &&
		Current().TargetId==Distant.Id && Near->IsVacant() && Town->GetObjectIndex().Find(Near->InstanceId)->OccupiedSlots==0);
	Town->ForgetObject(Distant.Id);
	NPC->Scheduler->EvaluateNow(TEXT("deleted"));
	TestTrue(TEXT("Explicit missing target never falls back"),!Current().TargetId.IsValid() && Near->IsVacant());
	NPC->BindingIds.Reset();
	NPC->Scheduler->EvaluateNow(TEXT("missing"));
	TestTrue(TEXT("Required slot cannot fall back to available bed"),!Current().TargetId.IsValid() &&
		NPC->Scheduler->GetSnapshot().ScheduleStatus.Contains(TEXT("未绑定")));
	Schedule.TargetBinding=NAME_None;
	NPC->Scheduler->EvaluateNow(TEXT("clear"));
	TestTrue(TEXT("Automatic lookup prefers live target over equally distant unloaded record"),
		Near->IsOccupiedBy(NPC) && Current().TargetId==Near->InstanceId);
	// Both slots reference beds. Changing activity must not redirect an automatic or another bound activity.
	Schedule.TargetBinding="NapBed";
	NPC->BindingIds.Add("NapBed",Other.Id);
	NPC->BindingIds.Add("HomeBed",Near->InstanceId);
	NPC->Scheduler->EvaluateNow(TEXT("nap"));
	TestTrue(TEXT("Separate bed slot ignores nearer home bed"),Current().TargetId==Other.Id && Near->IsVacant());
	Schedule.TargetBinding="HomeBed";
	NPC->Scheduler->EvaluateNow(TEXT("home"));
	TestTrue(TEXT("Home slot returns to original bed"),Current().TargetId==Near->InstanceId && Near->IsOccupiedBy(NPC));
	Schedule.TargetBinding=NAME_None;
	Town->UnregisterObject(Near,true);
	NPC->Scheduler->EvaluateNow(TEXT("unloaded"));
	TestTrue(TEXT("Stream out retains logical record but not actor or slot"),Near->IsVacant() &&
		Town->GetObjectIndex().Find(Near->InstanceId) && Town->GetObjectIndex().Find(Near->InstanceId)->OccupiedSlots==0 &&
		Town->FindInstance(Near->InstanceId)==nullptr);
	NPC->Scheduler->Stop();
	Town->RegisterObject(Near);
	Def.Steps[0].Op="FindObject";
	Def.Steps[0].Arg="Interact.Bed,SelfOwner";
	FString Problem;
	TestTrue(TEXT("SelfOwner lookup is a valid atomic operation"),FTownProgram::Validate(Def.Steps,Problem));
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride=ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	auto* Second=World->SpawnActor<ATownNPCCharacter>(Params);
	if (!Second || !Second->InitializeNPC("100001",Identity)) return false;
	Second->Scheduler->Start();
	TestTrue(TEXT("SelfOwner query claims loaded bed"),Near->IsOccupiedBy(Second));
	Second->Scheduler->Stop();
	FTownObjectQuery Query;
	TestTrue(TEXT("Typed lookup has no implicit group"),Query.Bind(*NPC,"Interact.Bed",Problem) &&
		!Query.Owner.IsValid() && Query.Tag==Interact_Bed);
	Query.Owner=Owner_Blacksmith;
	FTownTarget Match;
	Query.Exact=Other.Id;
	TestFalse(TEXT("Explicit ID cannot bypass owner filter"),Town->SelectTarget(*NPC,Query,{},Match,Problem,
		[](const FTownTarget&){return true;}));
	FTownObjectQuery Unowned;
	Second->Identity.OwnerTag={};
	TestTrue(TEXT("Typed lookup works without group"),Unowned.Bind(*Second,"Bed",Problem) && !Unowned.Owner.IsValid());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownVisualPlaybackTest, "EcoForge.Town.VisualPlayback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTownVisualPlaybackTest::RunTest(const FString& Parameters)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Visual test world"),World)) return false;
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
	auto* Town = World->GetSubsystem<UTownWorldSubsystem>();
	if (!Town || !TestTrue(TEXT("Load visual catalog"),Town->ReloadTownDatabase())) return false;
	const auto& DB = Town->GetDatabase();
	const auto* Template = DB.FindIdentity(TEXT("100001"));
	if (!TestNotNull(TEXT("Identity template"), Template)) return false;
	FActorSpawnParameters Spawn;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	int32 Evaluated = 0;
	for (const auto& Pair : DB.Visuals)
	{
		const auto& Spec = Pair.Value;
		const FString Label = Pair.Key.ToString();
		FNPCIdentityRow Identity = *Template;
		Identity.VisualPreset = Pair.Key;
		auto* NPC = World->SpawnActor<ATownNPCCharacter>(Spawn);
		if (!TestTrue(Label + TEXT(" initialize"), NPC && NPC->InitializeNPC(TEXT("100001"),Identity))) return false;
		auto* Component = NPC->GetMesh();
		TestTrue(Label + TEXT(" preset mesh and scale"),Component->GetSkeletalMeshAsset()==Spec.Mesh.Get() &&
			FMath::IsNearlyEqual(Component->GetRelativeScale3D().Z,double(Spec.Scale),.001));
		if (!Spec.AnimBlueprint.IsNull())
		{
			TestTrue(Label + TEXT(" uses its AnimBP"),Component->GetAnimClass()==Spec.AnimBlueprint.Get());
			NPC->Destroy();
			continue;
		}
		FTownVisualClips Clips;
		FString Error;
		if (!Clips.Load(Spec.Mesh.Get(), DB.AnimationSets.Find(Spec.AnimationSet), Error))
		{
			AddError(Label+TEXT(" ")+Error);
			return false;
		}
		auto Sample = [Component](float Time)
		{
			Component->SetPosition(Time,false);
			Component->TickAnimation(0.f,false);
			Component->RefreshBoneTransforms();
			return Component->GetComponentSpaceTransforms();
		};
		auto Different = [](const TArray<FTransform>& A,const TArray<FTransform>& B)
		{
			if (A.IsEmpty() || A.Num()!=B.Num()) return false;
			for (int32 I=0; I<A.Num(); ++I)
				if (!A[I].Equals(B[I],.001)) return true;
			return false;
		};
		auto Check = [&](UAnimSequence* Expected, ETownInteractionPose Pose, float Speed=0.f)
		{
			NPC->GetCharacterMovement()->Velocity=FVector(Speed,0,0);
			NPC->SetInteractionPose(Pose);
			NPC->UpdateCharacterAnimation();
			auto* Instance=Component->GetSingleNodeInstance();
			const FString Key=Label+TEXT(" / ")+Expected->GetName();
			TestTrue(Key+TEXT(" plays"), Instance && Instance->GetCurrentAsset()==Expected);
			const auto Start=Sample(Expected->GetPlayLength()*.1f);
			const auto Mid=Sample(Expected->GetPlayLength()*.42f);
			TestTrue(Key+TEXT(" valid bones"),Mid.Num()>1 &&
				!Mid.ContainsByPredicate([](const FTransform& T){return T.ContainsNaN() || T.GetLocation().Size()>1000.;}));
			if (Speed>0.f) TestTrue(Key+TEXT(" moves"),Different(Start,Mid));
			++Evaluated;
			return Mid;
		};
		using Pose=ETownInteractionPose;
		const auto Idle=Check(Clips.Idle,Pose::Idle);
		Check(Clips.Walk,Pose::Idle,180.f);
		Check(Clips.Run,Pose::Idle,350.f);
		TestTrue(Label+TEXT(" separate sit"),Different(Idle,Check(Clips.Sit,Pose::Sit)));
		TestTrue(Label+TEXT(" separate sleep"),Different(Idle,Check(Clips.Sleep,Pose::Sleep)));
		TestTrue(Label+TEXT(" separate interaction"),Different(Idle,Check(Clips.Interact,Pose::Interact)));
		TestTrue(Label+TEXT(" separate work"),Different(Idle,Check(Clips.Work,Pose::Work)));
		NPC->Abilities->AddStateTag(TownTags::State_InCombat);
		TestTrue(Label+TEXT(" separate action"),Different(Idle,Check(Clips.Action,Pose::Idle)));
		NPC->Destroy();
	}
	AddInfo(FString::Printf(TEXT("Visual playback: %d presets, %d clip evaluations"),DB.Visuals.Num(),Evaluated));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownSpawnerRosterTest, "EcoForge.Town.SpawnerRoster",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTownSpawnerRosterTest::RunTest(const FString& Parameters)
{
	using namespace TownTags;
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Transient game world"), World)) return false;
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
	auto* Town = World->GetSubsystem<UTownWorldSubsystem>();
	if (!TestNotNull(TEXT("Town"), Town)) return false;
	TArray<TObjectPtr<UDataTable>> Tables;
	FString Error;
	auto* Master = FTownDatabase::ImportGolden(Tables, Error);
	if (!Master)
	{
		AddError(Error);
		return false;
	}
	// The transient world has no GameMode. Scope the fallback CDO override to this synchronous test.
	TGuardValue<TSoftObjectPtr<UDataTable>> OverrideMaster(
		GetMutableDefault<AEcoForgeGameMode>()->ActiveTownMasterTable, TSoftObjectPtr<UDataTable>(Master));
	auto* Patrol = World->SpawnActor<ATownWorldObject>();
	if (!TestNotNull(TEXT("Patrol target"), Patrol)) return false;
	Patrol->ObjectTag = World_PatrolPoint_Town;
	Patrol->BindingKey=TEXT("Barracks.Post");
	Town->RegisterObject(Patrol);

	if (!TestTrue(TEXT("No markers means no NPCs"), Town->ReloadTownDatabase() && Town->GetNPCs().IsEmpty())) return false;
	auto* Blank = World->SpawnActor<ATownNPCSpawner>();
	if (!TestNotNull(TEXT("Blank spawner"), Blank)) return false;
	const FName GuardId(TEXT("100005"));
	TArray<ATownNPCSpawner*> Markers;
	for (FName Id : {FName(TEXT("100003")), FName(TEXT("100004")), GuardId})
	{
		auto* Marker = World->SpawnActor<ATownNPCSpawner>();
		if (!TestNotNull(TEXT("Placed spawner"), Marker)) return false;
		Marker->NPCId = Id;
		Marker->SetActorLocationAndRotation(FVector(50 * (Markers.Num() - 1), 0, 4), FRotator(0, 45 * Markers.Num(), 0));
		Marker->BindingKeys.Add(TEXT("Post"),TEXT("Barracks.Post"));
		Markers.Add(Marker);
	}
	for (auto* Marker : Markers) Marker->NPCId = GuardId;
	if (!TestTrue(TEXT("Initial database"), Town->ReloadTownDatabase())) return false;
	const auto& NPCs = Town->GetNPCs();
	if (!TestEqual(TEXT("Only the three assigned instances"), NPCs.Num(), 3)) return false;
	for (const auto& NPC : NPCs)
	{
		if (!TestTrue(TEXT("Guard only, no replaced residents"), NPC.IsValid() && NPC->NPCId == GuardId)) return false;
		const FVector Feet = NPC->GetActorLocation() - FVector(0, 0, NPC->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
		const int32 Index = Markers.IndexOfByPredicate([&](const ATownNPCSpawner* Marker)
		{
			return Feet.Equals(Marker->GetActorLocation(), .01) && NPC->GetActorQuat().Equals(Marker->GetActorQuat(), .001);
		});
		if (!TestTrue(TEXT("Unique authored position and facing even for overlapping capsules"), Index != INDEX_NONE)) return false;
		TestTrue(TEXT("Persistent placement and per-instance binding"),NPC->InstanceId.IsValid() &&
			NPC->InstanceId==Markers[Index]->InstanceId && NPC->ResolveBinding(TEXT("Post"))==Patrol &&
			NPC->ResolveBinding(FName(*Patrol->InstanceId.ToString()))==Patrol && NPC->ResolveBinding(TEXT("Missing"))==nullptr);
		Markers.RemoveAt(Index);
		TestTrue(TEXT("Each guard runs the patrol schedule"), NPC->Scheduler->GetSnapshot().ScheduleId == TEXT("300016") &&
			NPC->Abilities->IsAbilityExecuting(Ability_Patrol));
	}
	NPCs[1]->Abilities->AddStateTag(State_Stunned);
	NPCs[1]->Scheduler->EvaluateNow(TEXT("test"));
	TestTrue(TEXT("Instance-local arbitration"), NPCs[0]->Abilities->IsAbilityExecuting(Ability_Patrol) &&
		!NPCs[1]->Abilities->IsAbilityExecuting(Ability_Patrol) && NPCs[2]->Abilities->IsAbilityExecuting(Ability_Patrol));

	// Mutate the same table objects, so comparing live table pointers or querying old rows again fails.
	const auto& DB = Town->GetDatabase();
	FNPCMasterRow Extra = DB.Masters.FindChecked(GuardId);
	FNPCIdentityRow Identity = *DB.FindIdentity(GuardId);
	FNPCScheduleRow Schedule = DB.Schedules.FindChecked(TEXT("300016"));
	const FName NewId(TEXT("100009"));
	Extra.IdentityRowId = TEXT("200009");
	Extra.ScheduleRowIds = {FName(TEXT("300022"))};
	Schedule.NPCId = NewId;
	Extra.IdentityTable->AddRow(Extra.IdentityRowId, Identity);
	Extra.BaseScheduleTable->AddRow(Extra.ScheduleRowIds[0], Schedule);
	Master->AddRow(NewId, Extra);
	for (int32 Pass = 0; Pass < 2; ++Pass)
	{
		if (!TestTrue(TEXT("Reload validated batch"), Town->ReloadTownDatabase())) return false;
		int32 Guards = 0, Extras = 0;
		for (const auto& NPC : NPCs)
		{
			if (NPC.IsValid() && NPC->NPCId == GuardId) ++Guards;
			if (NPC.IsValid() && NPC->NPCId == NewId) ++Extras;
		}
		TestTrue(TEXT("New data never creates placements"), NPCs.Num() == 3 && Guards == 3 && Extras == 0);
	}
	Blank->NPCId = NewId;
	TestTrue(TEXT("Explicit placement creates a new instance"), Town->ReloadTownDatabase() &&
		NPCs.Num() == 4 && NPCs.ContainsByPredicate([&](const auto& N){ return N.IsValid() && N->NPCId == NewId; }));
	Blank->NPCId = NAME_None;
	TestTrue(TEXT("Clearing the assignment retires only its instance"), Town->ReloadTownDatabase() && NPCs.Num() == 3);
	Master->RemoveRow(NewId);
	Extra.BaseScheduleTable->RemoveRow(Extra.ScheduleRowIds[0]);
	Extra.IdentityTable->RemoveRow(Extra.IdentityRowId);
	TestTrue(TEXT("Removing unplaced data leaves actors alone"), Town->ReloadTownDatabase() && NPCs.Num() == 3);
	int32 Remaining = 0;
	for (TActorIterator<ATownNPCSpawner> It(World); It; ++It) ++Remaining;
	TestEqual(TEXT("Only authored markers remain"), Remaining, 4);
	for (const auto& NPC : NPCs)
		if (NPC.IsValid()) NPC->Scheduler->Stop();
	return true;
}

// Exercise the saved Recast data, real controllers, collision and timers. Do not teleport the NPCs.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownTavernPIETest, "EcoForge.Town.Showcase.TavernPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

namespace
{
	// ReadPixels flushes the queued Slate draw. Never refresh here: the first check
	// must catch a missing registration draw even with no selection or viewport tick.
	TOptional<uint32> CheckMarkerImage(FAutomationTestBase& Test, const ATownNPCSpawner& Spawner)
	{
		const FString Prefix = Spawner.NPCId.ToString() + TEXT(" marker ");
		const auto* Label = Spawner.FindComponentByClass<UTownSpawnerLabelComponent>();
		if (!Test.TestNotNull(Prefix + TEXT("component"), Label)) return {};
		Test.TestTrue(Prefix + TEXT("editor only, hidden in game"), Label->IsEditorOnly() && Label->bHiddenInGame);
		Test.TestTrue(Prefix + TEXT("no gameplay interaction"),
			Label->GetCollisionEnabled() == ECollisionEnabled::NoCollision && !Label->GetGenerateOverlapEvents() &&
			!Label->CanEverAffectNavigation());
		Test.TestTrue(Prefix + TEXT("fixed two-sided world plate"), Label->GetWidgetSpace() == EWidgetSpace::World &&
			Label->GetTwoSided() && !Label->GetDrawAtDesiredSize() && Label->GetDrawSize() == FVector2D(360, 112));
		Test.TestTrue(Prefix + TEXT("anchored above pin"), Label->GetRelativeLocation().Equals(FVector(0, 0, 185)) &&
			Label->GetRenderMatrix().GetOrigin().Equals(Label->GetComponentLocation()));
		if (IsRunningCommandlet() || !FApp::CanEverRender() || GUsingNullRHI || !FSlateApplication::IsInitialized())
		{
			Test.TestTrue(Prefix + TEXT("no headless widget"), !Label->GetWidget() &&
				!Label->GetSlateWidget().IsValid() && !Label->GetRenderTarget());
			return {};
		}

		Test.TestTrue(Prefix + TEXT("visible editor primitive"), Label->IsVisibleInEditor() && Label->ShouldRender() &&
			Label->IsRenderStateCreated() && Label->GetSceneProxy());
		Test.TestTrue(Prefix + TEXT("registered Slate content"), Label->IsRegistered() &&
			Label->GetSlateWidget().IsValid() && Label->GetSlateWindow().IsValid());
		auto* Target = Label->GetRenderTarget();
		auto* Material = Label->GetMaterialInstance();
		if (!Test.TestNotNull(Prefix + TEXT("render target"), Target) ||
			!Test.TestNotNull(Prefix + TEXT("dynamic material"), Material)) return {};
		Test.TestTrue(Prefix + TEXT("SlateUI bound to this target"),
			Material->K2_GetTextureParameterValue(TEXT("SlateUI")) == Target);
		const int32 Width = Target->SizeX;
		const int32 Height = Target->SizeY;
		if (!Test.TestTrue(Prefix + TEXT("nonzero current draw and texture size"), Width > 0 && Height > 0 &&
			Label->GetCurrentDrawSize() == Label->GetDrawSize() && Label->GetCurrentDrawSize() == FVector2D(Width, Height))) return {};
		auto* Resource = Target->GameThread_GetRenderTargetResource();
		TArray<FColor> Pixels;
		if (!Test.TestNotNull(Prefix + TEXT("texture resource"), Resource) ||
			!Test.TestTrue(Prefix + TEXT("GPU readback"), Resource->ReadPixels(Pixels) && Pixels.Num() == Width * Height)) return {};

		// Exclude the cyan border. A solid plate or a single painted line must fail.
		int32 Gold = 0;
		int32 White = 0;
		for (int32 Y = 8; Y < Height - 8; ++Y)
		{
			for (int32 X = 12; X < Width - 12; ++X)
			{
				const FColor& Pixel = Pixels[Y * Width + X];
				if (Pixel.A < 160) continue;
				if (Y < Height / 2 && Pixel.R > 190 && Pixel.G > 100 && Pixel.B < 120) ++Gold;
				if (Y >= Height / 2 && Pixel.R > 190 && Pixel.G > 190 && Pixel.B > 190) ++White;
			}
		}
		Test.TestTrue(Prefix + TEXT("gold NPCSpawner glyphs"), Gold > 100);
		Test.TestTrue(Prefix + TEXT("white DisplayName glyphs"), White > 100);
		const int32 Start = (Height / 2) * Width;
		return FCrc::MemCrc32(Pixels.GetData() + Start, (Pixels.Num() - Start) * sizeof(FColor));
	}

	void CheckShowcaseVisuals(FAutomationTestBase& Test, UWorld* World)
	{
		using namespace TownTags;
		TMap<FGameplayTag, int32> Expected = {
			{Interact_Forge, 1}, {Interact_BlacksmithStand, 1}, {Interact_TavernCounter, 1},
			{Interact_TavernSeat, 4}, {Interact_Bed, 6}, {World_Camp_Bandit, 1}
		};
		TSet<int32> Seats;
		TSet<FGameplayTag> BedOwners;
		for (TActorIterator<ATownWorldObject> It(World); It; ++It)
		{
			auto* Object = *It;
			int32* Count = Expected.Find(Object->ObjectTag);
			if (!Count) continue;
			--*Count;
			const FString Prefix = Object->DisplayName + TEXT(" / ");
			const bool bChair = Object->ObjectTag == Interact_TavernSeat;
			const bool bBed = Object->ObjectTag == Interact_Bed;
			if (bChair) Seats.Add(Object->SequenceIndex);
			if (bBed) BedOwners.Add(Object->OwnerTag);
			Test.TestTrue(Prefix + TEXT("visual inventory"), Object->VisualParts.Num() >= (bChair ? 6 : bBed ? 4 : 1));
			TInlineComponentArray<UStaticMeshComponent*> Components(Object);
			Components.Remove(Object->VisualMesh.Get());
			Test.TestEqual(Prefix + TEXT("one component per part"), Components.Num(), Object->VisualParts.Num());
			bool bHasSolid = false;
			for (const FTownObjectVisualPart& Part : Object->VisualParts)
			{
				const FTransform Local(Part.RelativeRotation, Part.RelativeLocation, Part.RelativeScale);
				const int32 Index = Components.IndexOfByPredicate([&](const UStaticMeshComponent* Component)
				{
					return Component->GetStaticMesh() && Component->GetStaticMesh() == Part.Mesh.Get() &&
						Component->GetRelativeTransform().Equals(Local, .001);
				});
				if (!Test.TestTrue(Prefix + TEXT("matching mesh and transform"), Index != INDEX_NONE)) continue;
				const auto* Mesh = Components[Index];
				Components.RemoveAt(Index);
				Test.TestTrue(Prefix + TEXT("registered under root"), Mesh->IsRegistered() && Mesh->GetOwner() == Object &&
					Mesh->GetAttachParent() == Object->GetRootComponent());
				Test.TestTrue(Prefix + TEXT("material and shadow"), Part.Material.IsValid() &&
					Mesh->GetMaterial(0) == Part.Material.Get() && Mesh->CastShadow == Part.bCastShadow);
				bHasSolid |= Part.bSolidCollision;
				if (Part.bSolidCollision)
					Test.TestTrue(Prefix + TEXT("navigable blocker"), !bChair && Mesh->CanEverAffectNavigation() &&
						Mesh->GetCollisionProfileName() == TEXT("BlockAll") &&
						Mesh->GetCollisionResponseToChannel(ECC_Pawn) == ECR_Block &&
						Mesh->GetCollisionEnabled() == ECollisionEnabled::QueryAndPhysics);
				else
					Test.TestTrue(Prefix + TEXT("no collision, overlap or navigation"), !Mesh->CanEverAffectNavigation() &&
						!Mesh->GetGenerateOverlapEvents() && Mesh->GetCollisionEnabled() == ECollisionEnabled::NoCollision);
			}
			if (!bChair && Object->ObjectTag != World_Camp_Bandit) Test.TestTrue(Prefix + TEXT("solid body"), bHasSolid);
		}
		for (const auto& Pair : Expected) Test.TestEqual(Pair.Key.ToString() + TEXT(" remaining"), Pair.Value, 0);
		for (int32 I = 0; I < 4; ++I) Test.TestTrue(TEXT("Seat index"), Seats.Contains(I));
		Test.TestEqual(TEXT("Distinct bed owners"), BedOwners.Num(), 6);
	}

	void CheckShowcaseMarkers(FAutomationTestBase& Test)
	{
		UWorld* World = GEditor->GetEditorWorldContext().World();
		if (!Test.TestTrue(TEXT("Showcase editor world before PIE"), World && World->WorldType == EWorldType::Editor)) return;
		CheckShowcaseVisuals(Test, World);
		const auto* Settings = World->GetWorldSettings();
		const auto* Mode = Cast<AEcoForgeGameMode>(Settings->DefaultGameMode.GetDefaultObject());
		if (!Test.TestNotNull(TEXT("Showcase GameMode CDO"), Mode)) return;
		FTownDatabase Database;
		TArray<TObjectPtr<UDataTable>> Tables;
		FString Error;
		if (!Database.Load(Mode->ActiveTownMasterTable.LoadSynchronous(), Tables, Error))
		{
			Test.AddError(Error);
			return;
		}
		TSet<FName> Seen;
		for (TActorIterator<ATownNPCSpawner> It(World); It; ++It)
		{
			// Read the loaded cache before any manual refresh or PIE initialization.
			const FName Id = It->NPCId;
			Test.TestFalse(Id.ToString() + TEXT(" duplicate marker"), Seen.Contains(Id));
			Seen.Add(Id);
			const auto* Identity = Database.FindIdentity(Id);
			Test.TestEqual(Id.ToString() + TEXT(" marker title"), It->GetEditorMarkerTitle().ToString(), FString(TEXT("NPCSpawner")));
			Test.TestTrue(Id.ToString() + TEXT(" marker identity"),
				Identity && It->GetEditorMarkerSubtitle().ToString() == Identity->DisplayName);
			CheckMarkerImage(Test, **It);
		}
		// Additional designer placements are valid. All eight showcase anchors must still exist.
		for (int32 Index = 1; Index <= 8; ++Index)
			Test.TestTrue(TEXT("Required showcase marker"), Seen.Contains(FName(*FString::FromInt(100000 + Index))));

		FActorSpawnParameters Params;
		Params.ObjectFlags = RF_Transient;
		auto* Probe = World->SpawnActor<ATownNPCSpawner>(Params);
		if (!Test.TestNotNull(TEXT("Editor marker probe"), Probe)) return;
		ON_SCOPE_EXIT { World->DestroyActor(Probe, false, false); };
		Test.TestTrue(TEXT("Empty ID hint"), Probe->GetEditorMarkerSubtitle().ToString().Contains(TEXT("空ID")));
		Probe->RefreshEditorMarker();
		Test.TestEqual(TEXT("Blank label"), Probe->GetActorLabel(), FString(TEXT("NPCSpawner_未配置")));
		Probe->NPCId = TEXT("missing");
		Probe->RefreshEditorMarker();
		Test.TestEqual(TEXT("Unknown ID hint"), Probe->GetEditorMarkerSubtitle().ToString(), FString(TEXT("未找到ID: missing")));

		Test.TestEqual(TEXT("Missing label"), Probe->GetActorLabel(), FString(TEXT("NPCSpawner_missing_未找到")));
		FProperty* Property = FindFProperty<FProperty>(ATownNPCSpawner::StaticClass(),
			GET_MEMBER_NAME_CHECKED(ATownNPCSpawner, NPCId));
		if (!Test.TestNotNull(TEXT("NPCId property"), Property)) return;
		auto ChangeId = [&](FName Id)
		{
			Probe->PreEditChange(Property);
			Probe->NPCId = Id;
			FPropertyChangedEvent Change(Property, EPropertyChangeType::ValueSet);
			Probe->PostEditChangeProperty(Change);
			const auto* Row = Database.FindIdentity(Id);
			Test.TestTrue(TEXT("Details edit resolves identity"), Row && Probe->GetEditorMarkerSubtitle().ToString() == Row->DisplayName);
			return CheckMarkerImage(Test, *Probe);
		};
		ChangeId(TEXT("100005"));
		Test.TestEqual(TEXT("Details synchronizes an existing duplicate label"), Probe->GetActorLabel(),
			FString(TEXT("NPCSpawner_100005_镇卫士兵_铁柱")));
		const auto SmithPixels = ChangeId(TEXT("100001"));
		const auto KeeperPixels = ChangeId(TEXT("100006"));
		if (SmithPixels && KeeperPixels)
			Test.TestTrue(TEXT("Changing NPCId repaints the name immediately"), SmithPixels.GetValue() != KeeperPixels.GetValue());
	}

	class FTavernVisitCommand final : public IAutomationLatentCommand
	{
	public:
		explicit FTavernVisitCommand(FAutomationTestBase* InTest) : Test(InTest) {}

		virtual bool Update() override
		{
			using namespace TownTags;
			UWorld* World = AutomationCommon::GetAnyGameWorld();
			auto* Town = World ? World->GetSubsystem<UTownWorldSubsystem>() : nullptr;
			if (FPlatformTime::Seconds() - Started > 75.)
			{
				Test->AddError(FString::Printf(TEXT("Tavern timed out at phase %d. Keeper=%s"), Phase,
					Keeper.IsValid() ? *Keeper->GetActorLocation().ToString() : TEXT("missing")));
				return true;
			}
			if (!Town || !World->GetMapName().EndsWith(TEXT("L_EcoForge_Showcase")) || Town->GetNPCs().IsEmpty()) return false;
			const auto Doors = Town->FindObjects(Interact_TavernDoor);
			const auto Seats = Town->FindObjects(Interact_TavernSeat);
			if (!Test->TestTrue(TEXT("Showcase tavern"), Doors.Num() == 1 && Seats.Num() == 4)) return true;
			auto* Door = Doors[0];
			const FVector Frame = Door->GetActorLocation();
			const FVector Inside = Door->GetStandLocation(nullptr);
			const auto Blocked = [&]()
			{
				FCollisionQueryParams Params;
				for (const auto& NPC : Town->GetNPCs())
					if (NPC.IsValid()) Params.AddIgnoredActor(NPC.Get());
				return World->SweepTestByChannel(Frame + FVector(-120, 0, 95), Frame + FVector(120, 0, 95),
					FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(40.f, 93.f), Params);
			};
			const auto Seated = [&](ATownNPCCharacter* NPC)
			{
				if (!NPC || !NPC->Abilities->HasStateTag(State_Seated)) return false;
				for (auto* Seat : Seats)
					if (Seat->IsOccupiedBy(NPC) && FVector::Dist2D(NPC->GetActorLocation(), Seat->GetStandLocation(NPC)) <= 60.)
						return true;
				return false;
			};
			const float Yaw = Door->DoorPivot->GetRelativeRotation().Yaw;
			switch (Phase)
			{
			case 0:
				CheckShowcaseVisuals(*Test, World);
				Town->SetClockPaused(true);
				for (const auto& NPC : Town->GetNPCs())
				{
					if (!NPC.IsValid()) continue;
					Test->TestTrue(TEXT("Numeric PIE NPC with linked identity"),
						TownRowId::IsValid(NPC->NPCId, '1') && Town->GetDatabase().FindIdentity(NPC->NPCId));
					if (NPC->NPCId == TEXT("100006")) Keeper = NPC;
					if (NPC->NPCId == TEXT("100001")) Smith = NPC;
					if (NPC->NPCId == TEXT("100003")) Chen = NPC;
					if (NPC->NPCId == TEXT("100004")) Hua = NPC;
				}
				if (!Test->TestTrue(TEXT("Tavern roster"), Keeper.IsValid() && Smith.IsValid() && Chen.IsValid() && Hua.IsValid()))
					return true;
				Test->TestTrue(TEXT("Starts at counter, closed and solid"), !Door->bIsDoorOpen && Blocked() &&
					FVector::Dist2D(Keeper->GetActorLocation(), FVector(1680, -150, 0)) < 100.);
				Test->TestTrue(TEXT("Indoor goal"), Inside.Equals(FVector(1030, 0, 3), 1.));
				Test->TestTrue(TEXT("Opening reaction"), Keeper->Abilities->IsAbilityExecuting(Ability_DoorControl));
				break;
			case 1:
				if (!Door->bIsDoorOpen) return false;
				Test->TestTrue(TEXT("Keeper walked inside to operate door"), Keeper.IsValid() &&
					FVector::Dist2D(Keeper->GetActorLocation(), Inside) <= 160. && Keeper->GetActorLocation().X > Frame.X);
				break;
			case 2:
				if (!FMath::IsNearlyEqual(Yaw, 95.f, .01f)) return false;
				Test->TestTrue(TEXT("Open doorway clears pawn capsule"), !Blocked() &&
					Door->VisualMesh->GetCollisionEnabled() == ECollisionEnabled::NoCollision);
				for (auto* Seat : Seats)
				{
					const FVector Goal = Seat->GetStandLocation(nullptr);
					auto* Path = UNavigationSystemV1::FindPathToLocationSynchronously(World, Frame - FVector(200, 0, 0), Goal, Smith.Get());
					Test->TestTrue(Seat->DisplayName, Path && Path->IsValid() && !Path->IsPartial() &&
						!Path->PathPoints.IsEmpty() && FVector::Dist2D(Path->PathPoints.Last(), Goal) <= 25.);
				}
				break;
			case 3:
				if (!Seated(Chen.Get()) || !Seated(Hua.Get())) return false;
				Test->TestTrue(TEXT("Residents occupy different seats"),
					Chen->Scheduler->GetSnapshot().Current.Context.TargetObject != Hua->Scheduler->GetSnapshot().Current.Context.TargetObject);
				Town->SetMinuteOfDay(1050);
				break;
			case 4:
				if (!Seated(Smith.Get())) return false;
				Town->SetMinuteOfDay(1290);
				break;
			case 5:
				if (!Smith.IsValid() || Smith->GetActorLocation().X > Frame.X - 100.) return false;
				Town->SetMinuteOfDay(1320);
				break;
			case 6:
				if (Door->bIsDoorOpen) return false;
				Test->TestTrue(TEXT("Keeper returned to close from inside"), Keeper.IsValid() &&
					FVector::Dist2D(Keeper->GetActorLocation(), Inside) <= 160. && Keeper->GetActorLocation().X > Frame.X);
				break;
			case 7:
				if (!FMath::IsNearlyZero(Yaw, .01f)) return false;
				Test->TestTrue(TEXT("Closed door blocks pawns again"), Blocked() && !Town->GetEnvironment().bTavernDoorOpen);
				for (auto* Seat : Seats) Test->TestTrue(Seat->DisplayName, Seat->IsVacant() && !Seat->bNeedsService);
				return true;
			}
			++Phase;
			return false;
		}
	private:
		FAutomationTestBase* Test;
		double Started = FPlatformTime::Seconds();
		int32 Phase = 0;
		TWeakObjectPtr<ATownNPCCharacter> Keeper, Smith, Chen, Hua;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownEditorMarkersTest, "EcoForge.Town.Showcase.EditorMarkers",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTownEditorMarkersTest::RunTest(const FString& Parameters)
{
	if (!TestNull(TEXT("Run marker checks outside PIE"), AutomationCommon::GetAnyGameWorld())) return false;
	ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/EcoForge/Maps/L_EcoForge_Showcase")));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this]() { CheckShowcaseMarkers(*this); return true; }));
	return true;
}

bool FTownTavernPIETest::RunTest(const FString& Parameters)
{
	if (AutomationCommon::GetAnyGameWorld())
	{
		AddError(TEXT("Start this test outside an existing play session."));
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/EcoForge/Maps/L_EcoForge_Showcase")));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this]() { CheckShowcaseMarkers(*this); return true; }));
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FTavernVisitCommand(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	return true;
}

// Remove the real bed from the PIE copy. Only its persisted catalog row exists until
// the NPC has walked the path. No teleport, forced level load or test-only goal.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownRemotePIETest,"EcoForge.Town.Showcase.RemoteBedPIE",
	EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
namespace
{
	class FRemoteBedVisit final : public IAutomationLatentCommand
	{
		FAutomationTestBase* Test;
		TWeakObjectPtr<ATownNPCCharacter> Smith;
		TWeakObjectPtr<ATownWorldObject> Bed;
		FTownObjectRecord Record;
		double Started=FPlatformTime::Seconds();
		double WaitSince=0.;
		int32 Stage=0;
		FVector Start=FVector::ZeroVector;
	public:
		explicit FRemoteBedVisit(FAutomationTestBase* InTest) : Test(InTest) {}
		virtual bool Update() override
		{
			using namespace TownTags;
			auto* World=AutomationCommon::GetAnyGameWorld();
			auto* Town=World ? World->GetSubsystem<UTownWorldSubsystem>() : nullptr;
			if (FPlatformTime::Seconds()-Started>35.)
			{
				Test->AddError(FString::Printf(TEXT("Remote bed timeout at %d: %s"),Stage,Smith.IsValid() ?
					*Smith->Scheduler->GetSnapshot().ScheduleStatus : TEXT("no smith")));
				return true;
			}
			if (!Town || Town->GetNPCs().IsEmpty()) return false;
			if (Stage==0)
			{
				Town->SetClockPaused(true);
				for (const auto& Ref : Town->GetNPCs())
					if (Ref.IsValid() && Ref->NPCId=="100001") Smith=Ref;
				const auto* Catalog=UTownObjectCatalog::LoadFor(*World);
				if (!Test->TestNotNull(TEXT("Saved map catalog"),Catalog) || !Test->TestTrue(TEXT("Smith"),Smith.IsValid())) return true;
				const FGuid BedId=Smith->BindingIds.FindRef("HomeBed");
				const auto* Row=Catalog->Records.FindByPredicate([BedId](const auto& R){return R.Id==BedId && R.Tag==Interact_Bed;});
				if (!Test->TestNotNull(TEXT("Authored bed record"),Row)) return true;
				Record=*Row;
				auto* Original=Town->FindInstance(Record.Id);
				if (!Test->TestNotNull(TEXT("Stable catalog ID in PIE"),Original)) return true;
				Start=Smith->GetActorLocation();
				Original->Destroy();
				Town->DeclareObject(Record);
				Town->SetMinuteOfDay(30);
				Smith->Scheduler->EvaluateNow(TEXT("远端目标"));
				const auto& Context=Smith->Scheduler->GetSnapshot().Current.Context;
				if (!Test->TestTrue(TEXT("Slot lookup dispatches native interaction with only a stand"),
					Context.IsRemote() && Context.TargetId==Record.Id && !Town->FindInstance(Record.Id) &&
					Smith->Abilities->IsAbilityExecuting(Ability_Interact))) return true;
				Stage=1;
				return false;
			}
			if (!Smith.IsValid()) { Test->AddError(TEXT("Smith despawned")); return true; }
			if (Stage==1)
			{
				if (WaitSince==0.)
				{
					if (FVector::Dist2D(Smith->GetActorLocation(),Record.Stand)>150.) return false;
					WaitSince=World->GetTimeSeconds();
					Test->TestTrue(TEXT("Walked to recorded stand without touching unloaded bed"),
						FVector::Dist2D(Start,Smith->GetActorLocation())>200. &&
						Smith->GetInteractionPose()!=ETownInteractionPose::Sleep && !Town->FindInstance(Record.Id));
				}
				// Keep the bed absent past the waiting budget. Verify registration interrupts cooldown.
				// CheckRemote samples arrival and expiry every 0.5 s. Observe the transition, not
				// a single frame that can precede the second poll or the subsequent scheduler tick.
				const auto& Snapshot=Smith->Scheduler->GetSnapshot();
				const double Waited=World->GetTimeSeconds()-WaitSince;
				if (!Snapshot.Current.bBorrowed && Waited < 7.) return false;
				Test->AddInfo(FString::Printf(TEXT("Remote fallback observed after %.3f s: %s"),Waited,*Snapshot.ScheduleStatus));
				if (!Test->TestTrue(TEXT("Remote wait expires and borrows the next viable schedule"),
					Waited>=4.95 && Waited<7. && Snapshot.Current.bBorrowed &&
					Snapshot.FallbackReason.Contains(TEXT("超时")) && !Snapshot.StateHistory.IsEmpty())) return true;
				const auto& Failure = Smith->Scheduler->GetSnapshot().StateHistory.Last();
				Test->TestTrue(TEXT("The interruption records the execution failure, not a later retry check"),
					Failure.Transition == ENPCTransition::Interrupted && Failure.Detail.Source.Contains(TEXT("Ability.Interact")) &&
					Failure.Detail.Reason.Contains(TEXT("加载超时")) && !Failure.Detail.Reason.Contains(TEXT("重试冷却")));
				const FTransform Transform(Record.Location);
				auto* Replacement=World->SpawnActorDeferred<ATownWorldObject>(ATownWorldObject::StaticClass(),Transform,
					nullptr,nullptr,ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
				if (!Test->TestNotNull(TEXT("Delayed bed spawn"),Replacement)) return true;
				Replacement->InstanceId=Record.Id;
				Replacement->ObjectTag=Record.Tag;
				Replacement->OwnerTag=Record.Owner;
				Replacement->FinishSpawning(Transform);
				Bed=Replacement;
				Stage=2;
				return false;
			}
			if (!Bed.IsValid() || !Bed->IsOccupiedBy(Smith.Get())) return false;
			Test->TestTrue(TEXT("Same ID, live interaction and correct pose after arrival"),
				Smith->GetInteractionPose()==ETownInteractionPose::Sleep &&
				Smith->Scheduler->GetSnapshot().Current.Context.TargetObject.Get()==Bed.Get());
			Test->AddInfo(FString::Printf(TEXT("Index-only approach: %.0f cm walked, no bed for %.2fs after approach, sleep verified"),
				FVector::Dist2D(Start,Smith->GetActorLocation()),World->GetTimeSeconds()-WaitSince));
			return true;
		}
	};
}

bool FTownRemotePIETest::RunTest(const FString&)
{
	if (AutomationCommon::GetAnyGameWorld()) return false;
	ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/EcoForge/Maps/L_EcoForge_Showcase")));
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FRemoteBedVisit(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	return true;
}
#endif
