#include "TownWorldSubsystem.h"

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS
#include "TownEventBox.h"
#include "TownStreamingZone.h"
#include "TownDebugWidget.h"
#include "TownTestWidgets.h"
#include "TownAIController.h"
#include "GameFramework/PlayerController.h"
#include "Engine/LevelStreaming.h"
#include "Kismet/GameplayStatics.h"
#include "TownNPCCharacter.h"
#include "TownNPCSpawner.h"
#include "TownWorldObject.h"
#include "NPCBehaviorScheduler.h"
#include "NPCAbilityComponent.h"
#include "TownTags.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "EngineUtils.h"
#include "Editor.h"
#include "Engine/BookMark.h"
#include "GameFramework/WorldSettings.h"
#include "ImageUtils.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "NavigationPath.h"
#include "NavigationSystem.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"
#include "TextureResource.h"

namespace
{
	constexpr int32 AmberCount = 13; // Includes the town crier and Pipi.
	constexpr int32 ResidentCount = AmberCount + 8; // Jade stays loaded with Amber.
	constexpr int32 BaseObjects = 66;
	constexpr int32 TotalObjects = BaseObjects + 28; // Frost stays indexed while unloaded.
	// Opt-in only. Render from the cameras authored into the map, without debug labels.
	bool TwinfordPhoto(ACameraActor& Camera, const FString& Filename)
	{
		auto* Target = NewObject<UTextureRenderTarget2D>();
		Target->InitCustomFormat(1600,900,PF_B8G8R8A8,false);
		Target->UpdateResourceImmediate(true);
		auto* Capture = NewObject<USceneCaptureComponent2D>(&Camera);
		Capture->SetWorldTransform(Camera.GetActorTransform());
		Capture->TextureTarget = Target;
		Capture->FOVAngle = Camera.GetCameraComponent()->FieldOfView;
		Capture->bCaptureEveryFrame = false;
		Capture->bCaptureOnMovement = false;
		Capture->bAlwaysPersistRenderingState = true;
		Capture->CaptureSource = ESceneCaptureSource::SCS_FinalColorLDR;
		Capture->ShowFlags.SetWidgetComponents(false);
		Capture->RegisterComponent();
		Capture->CaptureScene();
		TArray<FColor> Pixels;
		const bool bRead = Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels);
		Capture->DestroyComponent();
		if (!bRead || Pixels.Num()!=1600*900) return false;
		for (auto& Pixel : Pixels) Pixel.A = 255;
		TArray64<uint8> Bytes;
		FImageUtils::PNGCompressImageArray(1600,900,Pixels,Bytes);
		return FFileHelper::SaveArrayToFile(Bytes,*(FPaths::ProjectLogDir()/Filename));
	}

	class FTwinfordVisit : public IAutomationLatentCommand
	{
		FAutomationTestBase* Test;
		double Started = FPlatformTime::Seconds();
		bool bChecked = false;
		int32 LastVisitors = 0;
		double RaidTime = 0.;
		TWeakObjectPtr<UTownEventBoxComponent> Amber, Jade;
	public:
		explicit FTwinfordVisit(FAutomationTestBase* InTest) : Test(InTest) {}

		bool Update() override
		{
			using namespace TownTags;
			UWorld* World = AutomationCommon::GetAnyGameWorld();
			auto* Town = World ? World->GetSubsystem<UTownWorldSubsystem>() : nullptr;
			const double Elapsed = FPlatformTime::Seconds()-Started;
			if (Elapsed > 62.)
			{
				Test->AddError(FString::Printf(TEXT("Twinford timed out. Last seated count %d"),LastVisitors));
				return true;
			}
			if (!Town || !World->GetMapName().EndsWith(TEXT("L_EcoForge_Twinford"))) return false;
			Town->SetClockPaused(true);
			if (Town->GetNPCs().Num()!=ResidentCount && Elapsed<6.) return false;
			const auto Doors = Town->FindObjects(Interact_TavernDoor);
			const auto Seats = Town->FindObjects(Interact_TavernSeat);
			if (!bChecked)
			{
				bChecked = true;
				Test->TestEqual(TEXT("Roster"),Town->GetNPCs().Num(),ResidentCount);
				Test->TestEqual(TEXT("Target records"),Town->GetObjectIndex().Num(),TotalObjects);
				Test->TestEqual(TEXT("Doors"),Doors.Num(),3);
				const auto Indoor = FGameplayTag::RequestGameplayTag("Area.Indoor");
				for (const auto* Seat : Seats)
					Test->TestTrue(TEXT("Indoor seating"),Town->IsInsideArea(Seat->GetActorLocation(),Indoor).Get(false));
				Test->TestFalse(TEXT("Outdoor plaza"),Town->IsInsideArea(FVector(0,-3800,95),Indoor).Get(true));
				Test->TestEqual(TEXT("Seats"),Seats.Num(),12);
				int32 Enabled = 0;
				for (TActorIterator<ATownArea> It(World); It; ++It)
				{
					if (!It->HasEvents()) continue;
					++Enabled;
					if (!It->IsTown()) continue;
					if (It->GetActorLocation().Y < 0) Amber = It->Events.Get();
					else Jade = It->Events.Get();
				}
				Test->TestEqual(TEXT("Two towns, three taverns and two smithies"),Enabled,7);
				if (!Test->TestTrue(TEXT("Separate town roots"),Amber.IsValid() && Jade.IsValid() &&
					Amber!=Jade)) return true;
				Test->TestFalse(TEXT("No leftover physical event boxes"),bool(TActorIterator<ATownEventBox>(World)));
				int32 West = 0, Announcers = 0, Pranksters = 0;
				TSet<FGuid> PrivateObjects, LocalSeats;
				for (const auto& Ref : Town->GetNPCs())
				{
					auto* NPC = Ref.Get();
					if (!NPC) continue;
					const bool bWest = NPC->HomeOrigin.Y < 0;
					West += bWest;
					const auto* Box = NPC->Scheduler->GetEventBox();
					Test->TestTrue(TEXT("Birth place resolves across levels"),Box && Box->RootBox()==(bWest ? Amber.Get() : Jade.Get())
						&& Box->GetOwner()->GetLevel()!=NPC->BirthLevel.Get());
					if (NPC->NPCId == TEXT("100011"))
					{
						++Pranksters;
						const auto* Bed = Town->FindInstance(NPC->BindingIds.FindRef(TEXT("HomeBed")));
						const auto* Door = Town->FindInstance(NPC->BindingIds.FindRef(TEXT("偷偷关上酒馆大门")));
						Test->TestTrue(TEXT("Pipi has a bed and a specific tavern door across levels in Amber"),
							bWest && Town->BoxFor(*NPC)==Amber.Get() && Bed && Bed->ObjectTag==Interact_Bed &&
							Door && Door->ObjectTag==Interact_TavernDoor && Door->GetActorLocation().Y<0 &&
							Bed->GetLevel()!=NPC->BirthLevel.Get() && Door->GetLevel()!=NPC->BirthLevel.Get());
					}
					for (const auto& Binding : NPC->BindingIds)
					{
						auto* Object = Town->FindInstance(Binding.Value);
						if (Binding.Key==TEXT("NoonPlaza"))
						{
							++Announcers;
							Test->TestTrue(TEXT("The crier uses the public Amber plaza across levels"),
								bWest && NPC->NPCId=="100010" && Object && Object->ObjectTag==World_RaidTarget_Town &&
								Town->BoxFor(*NPC)==Amber.Get() && Object->GetActorLocation().Y<0 &&
								Object->GetLevel()!=NPC->BirthLevel.Get());
							continue;
						}
						// The tavern door is public even though Pipi targets it by instance.
						if (NPC->NPCId==TEXT("100011") && Binding.Key==TEXT("偷偷关上酒馆大门")) continue;
						Test->TestTrue(TEXT("Unique personal target on correct bank"),Object &&
							(Object->GetActorLocation().Y < 0)==bWest && !PrivateObjects.Contains(Binding.Value));
						PrivateObjects.Add(Binding.Value);
					}
					if (NPC->NPCId != TEXT("100006")) continue;
					auto Mine = Town->FindObjects(Interact_TavernSeat,{},NPC,ETownTargetScope::HomePlace);
					Test->TestEqual(TEXT("Seats served by this innkeeper"),Mine.Num(),4);
					Test->TestEqual(TEXT("Seats available in town"),Town->FindObjects(Interact_TavernSeat,{},NPC,
						ETownTargetScope::HomeTown).Num(),bWest?8:4);
					for (auto* Seat : Mine)
					{
						LocalSeats.Add(Seat->InstanceId);
						const auto* Row = Town->GetObjectIndex().Find(Seat->InstanceId);
						Test->TestTrue(TEXT("The venue and its seats share LD, the manager lives in NPC"),Box && Box->RootBox()!=Box &&
							Row && Town->BoxFor(*Row)==Box && Seat->GetLevel()==Box->GetOwner()->GetLevel() &&
							Seat->GetLevel()!=NPC->BirthLevel.Get());
					}
				}
				Test->TestEqual(TEXT("Amber residents and camp"),West,AmberCount);
				Test->TestEqual(TEXT("One crier in Amber"),Announcers,1);
				Test->TestEqual(TEXT("One Pipi in Amber"),Pranksters,1);
				Test->TestEqual(TEXT("14 beds and two forges"),PrivateObjects.Num(),16);
				Test->TestEqual(TEXT("No overlapping service areas"),LocalSeats.Num(),12);
				auto* Route = UNavigationSystemV1::FindPathToLocationSynchronously(World,FVector(0,-3800,6),FVector(0,3800,6));
				Test->TestTrue(TEXT("Bridge survives reload"),Route && Route->IsValid() && !Route->IsPartial());
			}
			if (RaidTime == 0.)
			{
				for (auto* Door : Doors) if (!Door->bIsDoorOpen) return false;
				int32 Visitors = 0;
				for (const auto& NPC : Town->GetNPCs())
					if (NPC.IsValid() && NPC->Abilities->HasStateTag(State_Seated))
						for (auto* Seat : Seats)
							if (Seat->IsOccupiedBy(NPC.Get()))
							{
								Test->TestTrue(TEXT("Patron stays in home town"),Seat->GetActorLocation().Y * NPC->HomeOrigin.Y>0);
								++Visitors;
							}
				LastVisitors = Visitors;
				if (Visitors<6) return false;
				if (FParse::Param(FCommandLine::Get(),TEXT("TwinfordScreenshots")))
				{
					for (TActorIterator<ACameraActor> It(World); It; ++It)
					{
						const FString Name = It->GetActorLabel();
						if (Name.Mid(2,1)==TEXT("_") && !Name.StartsWith(TEXT("09_")))
							Test->TestTrue(Name,TwinfordPhoto(**It, FString::Printf(TEXT("Twinford-%s.png"),*Name.Left(2))));
					}
				}
				if (Town->GMBox()!=Amber.Get()) Town->CycleEventBox();
				Town->StartBanditRaid();
				RaidTime = World->GetTimeSeconds();
				return false;
			}
			if (World->GetTimeSeconds()<RaidTime+3.) return false;
			Test->TestTrue(TEXT("Only Amber hears the raid"),Town->PublicEventsFor(Amber.Get()).bBanditRaidActive &&
				!Town->PublicEventsFor(Jade.Get()).bBanditRaidActive);
			int32 Advancing = 0, Waiting = 0;
			for (const auto& Ref : Town->GetNPCs())
			{
				const auto* NPC = Ref.Get();
				if (!NPC || (NPC->NPCId!=TEXT("100007") && NPC->NPCId!=TEXT("100008"))) continue;
				const double Travel = NPC->GetActorLocation().Y - NPC->HomeOrigin.Y;
				const bool bCombat = NPC->Abilities->HasStateTag(State_InCombat);
				if (NPC->HomeOrigin.Y < 0 && bCombat && Travel > 250.) ++Advancing;
				if (NPC->HomeOrigin.Y > 0 && !bCombat && FMath::Abs(Travel) < 250.) ++Waiting;
			}
			Test->TestEqual(TEXT("Both Amber raiders move towards Amber"),Advancing,2);
			Test->TestEqual(TEXT("Both Jade raiders stay put"),Waiting,2);
			for (TActorIterator<ATownWorldObject> It(World); It; ++It)
				Test->TestTrue(TEXT("LD members see only their own town raid"),It->PublicState.bHasLocalEvents &&
					It->PublicState.bBanditRaidActive == (It->GetActorLocation().Y<0));
			// Both roots now have real attackers. Bring the wrong town's attacker right up to a guard.
			Jade->SetUnderAttack(true);
			ATownNPCCharacter* Guard = nullptr;
			for (const auto& Ref : Town->GetNPCs())
			{
				auto* NPC = Ref.Get();
				if (!NPC) continue;
				NPC->Scheduler->EvaluateNow(TEXT("双镇攻城"));
				if (NPC->NPCId == TEXT("100005") && NPC->HomeOrigin.Y < 0) Guard = NPC;
			}
			if (!Test->TestTrue(TEXT("Disjoint raid rosters and guard"), Guard &&
				Amber->RaiderCount() == 2 && Jade->RaiderCount() == 2)) return true;
			TArray<TWeakObjectPtr<ATownNPCCharacter>> Local, Foreign;
			Amber->GetRaiders().GenerateValueArray(Local);
			Jade->GetRaiders().GenerateValueArray(Foreign);
			const auto GuardContext = Guard->Scheduler->GetSnapshot().Current.Context;
			const auto AttackContext = Local[0]->Scheduler->GetSnapshot().Current.Context;
			Test->TestTrue(TEXT("Both teams use the same raid round"), GuardContext.RaidRound != 0 &&
				GuardContext.RaidRound == Amber->GetRaidRound() && AttackContext.bRaider);
			Foreign[0]->SetActorLocation(Guard->GetActorLocation() + FVector(100,0,0));
			auto* Enemy = Guard->NearestEnemy(false, &GuardContext);
			Test->TestTrue(TEXT("An adjacent raider from the wrong raid cannot steal aggro"), Enemy && Amber->IsRaider(*Enemy));
			Local[0]->SetActorLocation(Foreign[1]->GetActorLocation() + FVector(100,0,0));
			auto* Victim = Local[0]->NearestEnemy(false, &AttackContext);
			Test->TestTrue(TEXT("Raider in the other town still targets only its assigned town"),
				Victim && Town->BoxFor(*Victim) && Town->BoxFor(*Victim)->RootBox() == Amber.Get());
			Amber->SetRaider(*Local[1], GuardContext.RaidRound, false);
			Test->TestTrue(TEXT("Out-of-bounds attacker stays eligible"), Guard->NearestEnemy(false, &GuardContext) == Local[0].Get());
			Amber->SetRaider(*Local[0], GuardContext.RaidRound, false);
			Test->TestNull(TEXT("No world fallback after last attacker leaves"), Guard->NearestEnemy(false, &GuardContext));
			Town->StopBanditRaid();
			Town->StartBanditRaid();
			Amber->SetRaider(*Local[0], GuardContext.RaidRound, true);
			Test->TestTrue(TEXT("Late joins from previous round are ignored"), Amber->RaiderCount() == 0 &&
				!Guard->NearestEnemy(false, &GuardContext) && Jade->RaiderCount() == 2);
			Jade->SetUnderAttack(false);
			Town->StopBanditRaid();
			Jade->SetLocalWeather(ETownWeatherType::Rainy);
			Test->TestTrue(TEXT("Independent weather feeds"),Town->PublicEventsFor(Amber.Get()).Weather==ETownWeatherType::Sunny &&
				Town->PublicEventsFor(Jade.Get()).Weather==ETownWeatherType::Rainy);
			for (const auto* Seat : Seats)
				Test->TestTrue(TEXT("LD seat receives the correct town weather"),Seat->PublicState.bHasLocalEvents &&
					(Seat->PublicState.Weather==ETownWeatherType::Rainy)==(Seat->GetActorLocation().Y>0));
			for (auto* Door : Doors) Door->SetDoorOpen(true);
			Town->ToggleTavernDoor();
			for (const auto* Door : Doors)
				Test->TestTrue(TEXT("GM only closes selected town"),Door->bIsDoorOpen==(Door->GetActorLocation().Y>0));
			Test->TestTrue(TEXT("Independent town business summaries"),!Town->EnvironmentFor(Amber.Get()).bTavernDoorOpen &&
				Town->EnvironmentFor(Jade.Get()).bTavernDoorOpen);
			return true;
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownTwinfordTest, "EcoForge.Town.Twinford.Visit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTownTwinfordTest::RunTest(const FString& Parameters)
{
	if (!TestNull(TEXT("Run outside PIE"),AutomationCommon::GetAnyGameWorld())) return false;
	ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/EcoForge/Maps/L_EcoForge_Twinford")));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this]()
	{
		const auto* World = GEditor->GetEditorWorldContext().World();
		if (!World) return true;
		const auto& Marks = World->GetWorldSettings()->GetBookmarks();
		for (int32 I=1; I<=8; ++I)
			TestTrue(TEXT("Saved viewpoint"),Marks.IsValidIndex(I) && IsValid(Cast<UBookMark>(Marks[I])));
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FTwinfordVisit(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	return true;
}

namespace
{
	bool HasTravelControls(UWorld* World)
	{
		for (TObjectIterator<UTownDebugWidget> It; It; ++It)
		{
			if (It->GetWorld()!=World || !It->IsInViewport()) continue;
			const auto Root=It->GetCachedWidget();
			if (Root && HasTownText(Root.ToSharedRef(),TEXT("前往霜岚镇")) &&
				HasTownText(Root.ToSharedRef(),TEXT("返回出生点")) && HasTownText(Root.ToSharedRef(),TEXT("已卸载"))) return true;
		}
		return false;
	}

	class FTwinfordStreamVisit : public IAutomationLatentCommand
	{
		FAutomationTestBase* Test;
		enum class EPhase { Start, WaitingNear, Inside, BufferLoaded, WaitingFar, BufferEmpty, Reverse, Cancelled };
		EPhase Phase=EPhase::Start;
		double Started=FPlatformTime::Seconds(), Changed=Started;
		int32 Cycles=0, TargetCycles=3;
		TSet<FGuid> IDs;
		TMap<FGuid,FTownMembership> Memberships;
		TArray<TWeakObjectPtr<ATownNPCCharacter>> Departed;
		TWeakObjectPtr<UTownEventBoxComponent> OriginalRoot;
		void Next(EPhase Step)
		{
			Phase=Step;
			Changed=FPlatformTime::Seconds();
		}

	public:
		explicit FTwinfordStreamVisit(FAutomationTestBase* Owner):Test(Owner)
		{
			FParse::Value(FCommandLine::Get(),TEXT("TownStreamCycles="),TargetCycles);
			TargetCycles=FMath::Clamp(TargetCycles,3,100);
		}

		bool Update() override
		{
			const double Now=FPlatformTime::Seconds();
			const double Elapsed=Now-Changed;
			auto* World=AutomationCommon::GetAnyGameWorld();
			auto* PC=World ? World->GetFirstPlayerController() : nullptr;
			auto* Town=World ? World->GetSubsystem<UTownWorldSubsystem>() : nullptr;
			auto* Zone=World ? Cast<ATownStreamingZone>(UGameplayStatics::GetActorOfClass(World,ATownStreamingZone::StaticClass())) : nullptr;
			if (Elapsed>35. || Now-Started>50.*TargetCycles)
			{
				Test->AddError(FString::Printf(TEXT("Streaming timeout phase %d, cycle %d, NPC %d, %s"),int32(Phase),Cycles,
					Town ? Town->GetNPCs().Num() : -1,Zone ? *Zone->Status() : TEXT("no zone")));
				return true;
			}
			if (!Zone || !Town || !PC || !PC->GetPawn()) return false;
			Town->SetClockPaused(true);
			const auto Away=[&](){return Zone->Travel(PC,false);};
			const auto Near=[&](){return Zone->Travel(PC,true);};
			const auto Buffer=[&](){
				return PC->GetPawn()->TeleportTo(FVector(-12600,0,115),FRotator::ZeroRotator);
			};
			if (Phase==EPhase::Start)
			{
				if (Elapsed<1. || Town->GetNPCs().Num()!=ResidentCount || !Zone->IsUnloaded()) return false;
				Test->TestTrue(TEXT("Remote town uses only LD and NPC"),Zone->LogicLevel.IsNone() && Zone->Status().EndsWith(TEXT("0/2")));
				Test->TestEqual(TEXT("Full offline index"),Town->GetObjectIndex().Num(),TotalObjects);
				Test->TestTrue(TEXT("GM travel buttons and initial unloaded status"),HasTravelControls(World));
				OriginalRoot=Town->GMBox();
				if (!Test->TestTrue(TEXT("Travel to real landing"),Near())) return true;
				Next(EPhase::WaitingNear);
				return false;
			}
			if (Phase==EPhase::WaitingNear)
			{
				if (!Zone->IsReady()) return false;
				Next(EPhase::Inside);
				return false;
			}
			if (Phase==EPhase::Inside)
			{
				UTownEventBoxComponent* Root=nullptr;
				int32 Roots=0, Guests=0, Keepers=0, Controllers=0, LiveNPCs=0;
				for (TActorIterator<ATownArea> It(World); It; ++It)
					if (It->IsTown() && It->HasEvents())
					{
						++Roots;
						if (It->GetActorLocation().X<-15000) Root=It->Events.Get();
					}
				if (!Root || !Root->IsOpen()) return false;
				for (const auto& N : Town->GetNPCs())
					if (N.IsValid() && N->HomeOrigin.X<-15000 && N->Abilities->HasStateTag(TownTags::State_Seated)) ++Guests;
				if (!Guests && Elapsed < 16.) return false;
				Test->TestTrue(TEXT("Customers return to the streamed tavern"),Guests>0);
				Test->TestEqual(TEXT("Three towns"),Roots,3);
				Test->TestFalse(TEXT("No phantom attack after reload"),Root->bUnderAttack);
				Test->TestTrue(TEXT("Player stands on persistent dock"),PC->GetPawn()->GetActorLocation().Z>40.);
				auto* Path=UNavigationSystemV1::FindPathToLocationSynchronously(World,Zone->Landing,Zone->GetActorLocation()+FVector(0,0,6));
				Test->TestTrue(TEXT("Dock has navigation to streamed plaza"),Path && Path->IsValid() && !Path->IsPartial());
				TSet<FGuid> Current;
				int32 Live=0,Seats=0;
				for (TActorIterator<ATownWorldObject> It(World); It; ++It)
				{
					++Live;
					if (It->GetActorLocation().X>=-15000) continue;
					Current.Add(It->InstanceId);
					const auto* Row=Town->GetObjectIndex().Find(It->InstanceId);
					if (!Cycles && Row) Memberships.Add(Row->Id,Row->Membership);
					const auto* Box=Row ? Town->BoxFor(*Row) : nullptr;
					Test->TestTrue(TEXT("Live object exactly once in remote registry"),Town->FindInstance(It->InstanceId)==*It &&
						Box && Box->RootBox()==Root && It->PublicState.bHasLocalEvents);
					if (It->ObjectTag==TownTags::Interact_TavernSeat) ++Seats;
				}
				Test->TestEqual(TEXT("Three-town live objects"),Live,TotalObjects);
				Test->TestEqual(TEXT("Remote objects"),Current.Num(),28);
				Test->TestEqual(TEXT("Remote seats"),Seats,4);
				if (!Cycles) IDs=Current;
				Test->TestTrue(TEXT("Stable IDs on reload"),IDs.Difference(Current).IsEmpty());
				// Verify the authored roster independently of the runtime registry. The level can
				// include additional residents (e.g. a second town's copy of the scout).
				const auto* Roster = UGameplayStatics::GetStreamingLevel(Zone, Zone->RosterLevel);
				if (!Test->TestTrue(TEXT("Remote roster level loaded"), Roster && Roster->GetLoadedLevel())) return true;
				TMap<FGuid, FName> Expected;
				for (TActorIterator<ATownNPCSpawner> It(World); It; ++It)
				{
					if (It->GetLevel() != Roster->GetLoadedLevel() || It->NPCId.IsNone()) continue;
					Test->TestTrue(TEXT("Unique remote spawner ID"), It->InstanceId.IsValid() && !Expected.Contains(It->InstanceId));
					Expected.Add(It->InstanceId, It->NPCId);
				}
				Test->TestTrue(TEXT("Remote town includes the base roster"), Expected.Num() >= 8);
				const int32 ExpectedRemote = Expected.Num();
				const int32 ExpectedTotal = ResidentCount + ExpectedRemote;
				Test->TestEqual(TEXT("Registered residents match the loaded roster"), Town->GetNPCs().Num(), ExpectedTotal);
				Departed.Reset();
				for (TActorIterator<ATownAIController> It(World); It; ++It) ++Controllers;
				for (TActorIterator<ATownNPCCharacter> It(World); It; ++It) ++LiveNPCs;
				Test->TestEqual(TEXT("No extra live NPCs"),LiveNPCs,ExpectedTotal);
				Test->TestEqual(TEXT("No extra AI controllers"),Controllers,ExpectedTotal);
				for (const auto& N : Town->GetNPCs())
				{
					if (!N.IsValid() || N->HomeOrigin.X>=-15000) continue;
					Departed.Add(N);
					FName ExpectedId;
					Test->TestTrue(TEXT("Exactly one pawn per remote spawner with the selected NPC ID"),
						Expected.RemoveAndCopyValue(N->InstanceId, ExpectedId) && ExpectedId == N->NPCId);
					auto* Box=N->Scheduler->GetEventBox();
					Test->TestTrue(TEXT("Subscribed to correct town"), Box && Box->RootBox()==Root &&
						Box->OnChanged.IsBoundToObject(N->Scheduler.Get()));
					for (const auto& Pair : N->BindingIds)
						Test->TestTrue(TEXT("Private target resolved on same island"),Current.Contains(Pair.Value));
					if (N->NPCId=="100006")
					{
						++Keepers;
						Test->TestEqual(TEXT("Local seat search"),Town->FindObjects(TownTags::Interact_TavernSeat,{},N.Get(),
							ETownTargetScope::HomePlace).Num(),4);
					}
				}
				Test->TestEqual(TEXT("Remote roster"),Departed.Num(),ExpectedRemote);
				Test->TestTrue(TEXT("All remote spawners accounted for"),Expected.IsEmpty());
				Test->TestEqual(TEXT("One remote manager"),Keepers,1);
				UE_LOG(LogTemp,Display,TEXT("[Frost] arrival %d: %s, live %d, NPC %d, guests %d"),Cycles+1,*Zone->Status(),Live,LiveNPCs,Guests);
				if (Cycles==0 && FParse::Param(FCommandLine::Get(),TEXT("TwinfordScreenshots")))
				{
					bool bCaptured = false;
					for (TActorIterator<ACameraActor> It(World); It; ++It)
						if (It->GetActorLabel().StartsWith(TEXT("09_")))
						{
							bCaptured = TwinfordPhoto(**It,TEXT("Twinford-09.png"));
							break;
						}
					Test->TestTrue(TEXT("Remote view captured while loaded"),bCaptured);
				}
				for (int32 I=0;I<3 && Town->GMBox()!=Root;++I) Town->CycleEventBox();
				Town->StartBanditRaid();
				Test->TestTrue(TEXT("Only distant town attacked"),Root->bUnderAttack && OriginalRoot.IsValid() && !OriginalRoot->bUnderAttack);
				if (!Test->TestTrue(TEXT("Reach buffer while loaded"),Buffer())) return true;
				Next(EPhase::BufferLoaded);
				return false;
			}
			if (Phase==EPhase::BufferLoaded)
			{
				if (Elapsed<.85) return false;
				Test->TestTrue(TEXT("Stay loaded in hysteresis band"),Zone->WantsTown() && Zone->IsReady());
				if (!Test->TestTrue(TEXT("Return to origin"),Away())) return true;
				Next(EPhase::WaitingFar);
				return false;
			}
			if (Phase==EPhase::WaitingFar || Phase==EPhase::Cancelled)
			{
				if (!Zone->IsUnloaded() || Zone->WantsTown() || Elapsed<1.) return false;
				int32 Live=0, Roots=0, Controllers=0;
				for (TActorIterator<ATownWorldObject> It(World); It; ++It) ++Live;
				for (TActorIterator<ATownArea> It(World); It; ++It) if (It->IsTown()) ++Roots;
				for (TActorIterator<ATownAIController> It(World); It; ++It) ++Controllers;
				Test->TestEqual(TEXT("No stale spawners"),Town->GetNPCs().Num(),ResidentCount);
				Test->TestEqual(TEXT("No stale controllers"),Controllers,ResidentCount);
				Test->TestEqual(TEXT("Only base objects remain"),Live,BaseObjects);
				Test->TestEqual(TEXT("Only base towns remain"),Roots,2);
				Test->TestTrue(TEXT("GM falls back to base town"),OriginalRoot.IsValid() && Town->GMBox()==OriginalRoot.Get());
				for (const auto& NPC : Departed) Test->TestFalse(TEXT("Departed NPC destroyed"),NPC.IsValid());
				for (const auto& Id : IDs)
				{
					const auto* Row=Town->GetObjectIndex().Find(Id);
					const auto* M = Memberships.Find(Id);
					Test->TestTrue(TEXT("Offline record with original venue, no actor or occupancy"),Row && M &&
						Row->Membership.Town==M->Town && Row->Membership.Place==M->Place && !Row->Membership.bConflict &&
						Row->OccupiedSlots==0 && !Town->FindInstance(Id) && !Town->BoxFor(*Row));
				}
				UE_LOG(LogTemp,Display,TEXT("[Frost] departure %d: %s, live %d, NPC %d, controllers %d"),
					Cycles+1,*Zone->Status(),Live,Town->GetNPCs().Num(),Controllers);
				if (Phase==EPhase::Cancelled) return true;
				++Cycles;
				if (!Buffer()) { Test->AddError(TEXT("Buffer travel failed")); return true; }
				Next(EPhase::BufferEmpty);
				return false;
			}
			if (Phase==EPhase::BufferEmpty)
			{
				if (Elapsed<.7) return false;
				Test->TestTrue(TEXT("Stay unloaded in hysteresis band"), !Zone->WantsTown() && Zone->IsUnloaded());
				if (!Near()) { Test->AddError(TEXT("Reentry failed")); return true; }
				Next(Cycles>=TargetCycles ? EPhase::Reverse : EPhase::WaitingNear);
				return false;
			}
			if (!Zone->WantsTown()) return false;
			if (!Away()) { Test->AddError(TEXT("Turnaround failed")); return true; }
			Next(EPhase::Cancelled);
			return false;
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownRaidEndPlayTest, "EcoForge.Town.Twinford.RaidEndPlay",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTownRaidEndPlayTest::RunTest(const FString&)
{
	if (AutomationCommon::GetAnyGameWorld()) return false;
	ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/EcoForge/Maps/L_EcoForge_Twinford")));
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Started = FPlatformTime::Seconds(), bTravelled = false]() mutable
	{
		if (FPlatformTime::Seconds() - Started > 45.)
		{
			AddError(TEXT("Timed out preparing active raids at PIE shutdown"));
			return true;
		}
		auto* World = AutomationCommon::GetAnyGameWorld();
		auto* PC = World ? World->GetFirstPlayerController() : nullptr;
		if (!PC || !PC->GetPawn()) return false;
		auto* Zone = Cast<ATownStreamingZone>(UGameplayStatics::GetActorOfClass(World, ATownStreamingZone::StaticClass()));
		if (!Zone) return false;
		if (!bTravelled)
		{
			bTravelled = Zone->Travel(PC, true);
			return false;
		}
		if (!Zone->IsReady()) return false;
		int32 ReadyTowns = 0;
		for (TActorIterator<ATownArea> It(World); It; ++It)
		{
			if (!It->IsTown() || !It->HasEvents()) continue;
			It->Events->SetUnderAttack(true);
			if (It->Events->RaiderCount() == 2) ++ReadyTowns;
		}
		if (ReadyTowns != 3) return false;
		AddInfo(TEXT("Ending PIE with Frost loaded and six raiders active in three towns"));
		return true;
	}));
	// Do not stop the raids or travel away. EndPlay itself must detach the participants.
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, RequestedAt = 0.]() mutable
	{
		if (!AutomationCommon::GetAnyGameWorld()) return true;
		if (RequestedAt == 0.) RequestedAt = FPlatformTime::Seconds();
		if (FPlatformTime::Seconds() - RequestedAt < 15.) return false;
		AddError(TEXT("PIE world did not close during combat"));
		return true;
	}));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownStreamTest, "EcoForge.Town.Twinford.Streaming",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTownStreamTest::RunTest(const FString&)
{
	if (AutomationCommon::GetAnyGameWorld()) return false;
	ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/EcoForge/Maps/L_EcoForge_Twinford")));
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FTwinfordStreamVisit(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	return true;
}
#endif
