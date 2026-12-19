#include "TownWorldSubsystem.h"

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS
#include "NPCAbilityComponent.h"
#include "NPCAbility.h"
#include "NPCBehaviorScheduler.h"
#include "TownAIController.h"
#include "TownNPCCharacter.h"
#include "TownTags.h"
#include "TownWorldObject.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownGrantTest, "EcoForge.Town.GrantParameters",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTownGrantTest::RunTest(const FString&)
{
	using T = ENPCParameterType;
	FNPCAbilityDefinitionRow Def;
	Def.AbilityTag = TownTags::Ability_Patrol;
	Def.AbilityClass = UNPCAbility_Patrol::StaticClass();
	Def.GrantParameters = {
		{TEXT("Loop"), TEXT("循环"), T::Boolean, {}},
		{TEXT("Visits"), TEXT("次数"), T::Integer, {}},
		{TEXT("Delay"), TEXT("停留"), T::Float, {}},
		{TEXT("Mode"), TEXT("方式"), T::Enum, {TEXT("A"),TEXT("B")}},
		{TEXT("Point"), TEXT("目标"), T::GameplayTag, {TEXT("World.Camp.Bandit")}}
	};
	FNPCAbilityGrant Grant{Def.AbilityTag, {
		{TEXT("Mode"),TEXT("B")}, {TEXT("Point"),TEXT("World.Camp.Bandit")}, {TEXT("Loop"),TEXT("true")},
		{TEXT("Visits"),TEXT("3")}, {TEXT("Delay"),TEXT("1.25")}}};
	FTownGrant A,B;
	FString Why;
	auto Read = [&](FTownGrant& Out){return Out.Parse(Def,Grant,ENPCFaction::Town,Why);};
	if (!TestTrue(TEXT("Well formed schema"),FTownGrant::CheckDefinition(Def,Why)) ||
		!TestTrue(TEXT("Resolve parameters by key"),Read(A))) return false;
	Grant.Parameters[3].Value = TEXT("9");
	TestTrue(TEXT("Two grants of the same ability have independent typed values"),Read(B) &&
		A.Find<int32>("Visits") && *A.Find<int32>("Visits")==3 && B.Find<int32>("Visits") && *B.Find<int32>("Visits")==9 &&
		A.Find<bool>("Loop") && *A.Find<bool>("Loop") && A.Find<float>("Delay") && *A.Find<float>("Delay")==1.25f &&
		A.Find<FString>("Mode") && *A.Find<FString>("Mode")=="B" && A.Find<FGameplayTag>("Point") &&
		*A.Find<FGameplayTag>("Point")==TownTags::World_Camp_Bandit && !A.Find<bool>("Point"));
	const TCHAR* Bad[] = {TEXT("C"),TEXT("Interact.Forge"),TEXT("yes"),TEXT("2147483648"),TEXT("1.2abc")};
	for (int32 I=0; I<Grant.Parameters.Num(); ++I)
	{
		TGuardValue<FString> BadValue(Grant.Parameters[I].Value,FString(Bad[I]));
		TestFalse(*Grant.Parameters[I].Key,Read(B));
	}
	Grant.Parameters[0].Key = TEXT("Loop");
	TestFalse(TEXT("Duplicate keys"),Read(B));
	Grant.Parameters.Pop();
	TestFalse(TEXT("Missing value"),Read(B));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownSparrowPIETest, "EcoForge.Town.Showcase.SparrowPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

namespace
{
	class FSparrowRaid final : public IAutomationLatentCommand
	{
		FAutomationTestBase* Test;
		double Started = FPlatformTime::Seconds();
		int32 Stage = 0;
		double Distance = 0.;
	public:
		explicit FSparrowRaid(FAutomationTestBase* InTest) : Test(InTest) {}

		virtual bool Update() override
		{
			using namespace TownTags;
			auto* World = AutomationCommon::GetAnyGameWorld();
			auto* Town = World ? World->GetSubsystem<UTownWorldSubsystem>() : nullptr;
			if (FPlatformTime::Seconds() - Started > 60.)
			{
				Test->AddError(FString::Printf(TEXT("Sparrow timed out at stage %d"), Stage));
				return true;
			}
			if (!Town || Town->GetNPCs().IsEmpty()) return false;
			auto Find = [Town](FName Id) -> ATownNPCCharacter*
			{
				for (const auto& Ref : Town->GetNPCs())
					if (Ref.IsValid() && Ref->NPCId == Id) return Ref.Get();
				return nullptr;
			};
			auto* Spy = Find("100009");
			auto* Guard = Find("100005");
			auto* Leader = Find("100007");
			auto* Raider = Find("100008");
			if (!Spy || !Leader || !Raider || !Guard) return false;
			const auto Camps = Town->FindObjects(World_Camp_Bandit);
			if (!Test->TestEqual(TEXT("One camp"), Camps.Num(), 1)) return true;
			auto* Camp = Camps[0];
			const auto& State = Spy->Scheduler->GetSnapshot();
			const auto& D = State.Current;
			const auto InTown = [Spy, Town]() {
				return Town->IsInsideArea(Spy->GetActorLocation(), FGameplayTag::RequestGameplayTag("Area.Town"));
			};
			const auto Friendly = [Spy](ATownNPCCharacter* Observer) {
				auto* AI = Cast<ATownAIController>(Observer->GetController());
				return AI && AI->GetTeamAttitudeTowards(*Spy) == ETeamAttitude::Friendly &&
					Observer->NearestEnemy(false) != Spy && Observer->NearestEnemy(true) != Spy;
			};
			const auto Patrol = [&D]() {
				return D.WinningSource == ENPCSource::Schedule && D.WinningRowId == "300023" &&
					D.AbilityTag == TownTags::Ability_Patrol;
			};
			const auto Returning = [&D, Camp]() {
				return D.WinningSource == ENPCSource::Reaction && D.WinningRowId == "400012" &&
					D.AbilityTag == TownTags::Ability_Move && D.Context.TargetObject.Get() == Camp &&
					D.Context.TargetScope == ETownTargetScope::HomeTown;
			};
			if (Stage == 0)
			{
				Town->SetClockPaused(true);
				Town->SetMinuteOfDay(540);
				Test->TestTrue(TEXT("Real bandit with permanent town cover"),
					Spy->Identity.Faction == ENPCFaction::Bandit && Spy->Abilities->HasAbility(Ability_Disguise) && !Spy->Abilities->CanExecuteAbility(Ability_Disguise,{}));
				Test->TestTrue(TEXT("Cover does not make regular raiders friendly"),
					Guard->IsHostileTo(*Leader) && Leader->IsHostileTo(*Guard));
				Test->TestTrue(TEXT("Outlying scout listens to the town"),
					Town->GMBox() && Spy->Scheduler->GetEventBox() == Town->GMBox());
				Spy->SetActorLocation(Guard->GetActorLocation() + FVector(100,0,0));
				Spy->Scheduler->EvaluateNow(TEXT("Patrol before raid"));
				Test->TestTrue(TEXT("09:00 inside before raid"), InTown().Get(false) && Patrol());
				Test->TestTrue(TEXT("Town guard ignores nearby spy"), Friendly(Guard));
				Test->TestTrue(TEXT("Passive cannot replace patrol"),
					!Spy->Abilities->ExecuteAbility(Ability_Disguise,{}) && Spy->Abilities->IsAbilityExecuting(Ability_Patrol));
				Town->StartBanditRaid();
				++Stage;
				return false;
			}
			if (Stage == 1)
			{
				if (State.Trace.IsEmpty() || !Town->PublicEventsFor(Spy->Scheduler->GetEventBox()).bBanditRaidActive)
					return false;
				Spy->Scheduler->EvaluateNow(TEXT("Raid inside"));
				Test->TestTrue(TEXT("09:00 inside during raid keeps patrol"), InTown().Get(false) && Patrol() && Friendly(Guard));
				Spy->SetActorLocation(FVector(0, 2700, Spy->GetActorLocation().Z));
				Test->TestTrue(TEXT("Known outside on the same clock"), !InTown().Get(true));
				Distance = FVector::Dist2D(Spy->GetActorLocation(), Camp->GetStandLocation(Spy));
				++Stage;
				return false;
			}
			// No new event or explicit evaluation: the periodic position check must change the action.
			if (Stage == 2)
			{
				if (!Returning()) return false;
				++Stage;
			}
			if (Stage == 3)
			{
				if (FVector::Dist2D(Spy->GetActorLocation(), Camp->GetStandLocation(Spy)) > 150.) return false;
				Test->TestTrue(TEXT("Walked back to camp on the live raid"), Distance > 500. && Returning());
				Test->AddInfo(FString::Printf(TEXT("09:00 patrol inside, outside returned to camp from %.0f cm"), Distance));
				Town->StopBanditRaid();
				++Stage;
				return false;
			}
			if (Stage == 4)
			{
				if (!Patrol()) return false;
				// Reproduce starting a new raid while standing next to both raiders.
				const FVector Anchor = Spy->GetActorLocation();
				Leader->SetActorLocation(Anchor + FVector(120,0,0));
				Raider->SetActorLocation(Anchor - FVector(120,0,0));
				Town->StartBanditRaid();
				++Stage;
				return false;
			}
			if (Stage == 5)
			{
				if (!Returning() || !Leader->Abilities->IsAbilityExecuting(Ability_Combat) ||
					!Raider->Abilities->IsAbilityExecuting(Ability_Combat)) return false;
				Test->TestTrue(TEXT("Neither bandit targets the spy when raid starts in camp"), Friendly(Leader) && Friendly(Raider));
				Test->TestTrue(TEXT("Real opponents remain available"), Leader->NearestEnemy(false) && Raider->NearestEnemy(false));
				Town->StopBanditRaid();
				++Stage;
				return false;
			}
			if (!Patrol() || !InTown().Get(false)) return false;
			Test->TestTrue(TEXT("Walked back into town without changing event source"),
				Spy->Scheduler->GetEventBox() == Town->GMBox() && Friendly(Guard));
			Test->AddInfo(TEXT("Both raiders fought, ignored the scout, and the scout walked back into town after the raid."));
			return true;
		}
	};
}

bool FTownSparrowPIETest::RunTest(const FString&)
{
	if (AutomationCommon::GetAnyGameWorld()) return false;
	ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/EcoForge/Maps/L_EcoForge_Showcase")));
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FSparrowRaid(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	return true;
}
#endif
