#include "TownWorldSubsystem.h"

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS
#include "NPCBehaviorScheduler.h"
#include "NPCAbilityComponent.h"
#include "TownNPCCharacter.h"
#include "TownWorldObject.h"
#include "TownDebugWidget.h"
#include "TownTestWidgets.h"
#include "Widgets/Input/SButton.h"
#include "UObject/UObjectIterator.h"
#include "TownTags.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Misc/AutomationTest.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownBorrowTest, "EcoForge.Town.Showcase.BorrowPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

namespace
{
	TSharedPtr<SButton> FindTownButton(const TSharedRef<SWidget>& Node, const FString& Caption)
	{
		if (Node->GetTypeAsString() == TEXT("SButton") && HasTownText(Node, Caption))
			return StaticCastSharedRef<SButton>(Node);
		FChildren* Children = Node->GetChildren();
		for (int32 I = 0; I < Children->Num(); ++I)
			if (auto Button = FindTownButton(Children->GetChildAt(I), Caption)) return Button;
		return nullptr;
	}

	class FTownBorrowVisit final : public IAutomationLatentCommand
	{
		FAutomationTestBase* Test;
		TWeakObjectPtr<ATownNPCCharacter> Smith;
		TWeakObjectPtr<ATownWorldObject> Forge;
		TWeakObjectPtr<UTownDebugWidget> Debugger;
		double Started = FPlatformTime::Seconds();
		double BorrowTime = 0.;
		int32 Stage = 0;
		FName Original;
		FString Interrupted;
		int32 BeforeClaim = 0;
		FNPCBehaviorDecision Borrowed;
	public:
		explicit FTownBorrowVisit(FAutomationTestBase* InTest) : Test(InTest) {}

		virtual bool Update() override
		{
			auto* World = AutomationCommon::GetAnyGameWorld();
			auto* Town = World ? World->GetSubsystem<UTownWorldSubsystem>() : nullptr;
			if (FPlatformTime::Seconds() - Started > 40.)
			{
				Test->AddError(FString::Printf(TEXT("Borrow test timed out in stage %d · %s"), Stage,
					Smith.IsValid() ? *Smith->Scheduler->GetSnapshot().ScheduleStatus : TEXT("not spawned")));
				return true;
			}
			if (!Town || !World->GetFirstPlayerController() || Town->GetNPCs().IsEmpty()) return false;
			auto* Player = World->GetFirstPlayerController()->GetPawn();
			if (!Player) return false;
			if (Stage == 0)
			{
				for (TObjectIterator<UTownDebugWidget> It; It; ++It)
					if (It->GetWorld() == World && It->IsInViewport()) Debugger = *It;
				if (!Debugger.IsValid()) return false;
				Town->SetClockPaused(true);
				Town->SetMinuteOfDay(600);
				for (const auto& Ref : Town->GetNPCs())
					if (Ref.IsValid() && Ref->NPCId == TEXT("100001")) Smith = Ref;
				if (!Test->TestTrue(TEXT("Smith is spawned"), Smith.IsValid())) return true;
				Forge = Town->FindInstance(Smith->BindingIds.FindRef(TEXT("WorkForge")));
				if (!Test->TestTrue(TEXT("A real bound forge"), Forge.IsValid())) return true;
				Stage = 1;
				return false;
			}
			if (!Debugger.IsValid() || !Smith.IsValid() || !Forge.IsValid()) { Test->AddError(TEXT("Test actor unloaded")); return true; }
			const auto& State = Smith->Scheduler->GetSnapshot();
			if (Stage == 1)
			{
				if (!Forge->IsOccupiedBy(Smith.Get())) return false;
				Original = State.ScheduleId;
				BeforeClaim = State.StateHistory.Num();
				Forge->bAllowPreemption = false;
				Test->TestFalse(TEXT("Protected work cannot be preempted"), Forge->TryClaimSlot(Player));
				Forge->bAllowPreemption = true;
				Test->TestTrue(TEXT("Debugger makes the actual player take the current slot"), Debugger->TogglePlayerClaim(Smith.Get()));
				Test->TestFalse(TEXT("Former occupant was released"), Forge->IsOccupiedBy(Smith.Get()));
				Forge->ReleaseSlot(Smith.Get());
				Test->TestTrue(TEXT("Late release cannot remove player"), Forge->IsOccupiedBy(Player));
				Stage = 2;
				return false;
			}
			if (Stage == 2)
			{
				if (!State.Current.bBorrowed) return false;
				Borrowed = State.Current;
				const auto& Later = Town->GetDatabase().Schedules.FindChecked(Borrowed.WinningRowId);
				Test->TestTrue(TEXT("10:00 borrows 17:00 without changing clock, source or official draw"),
					Later.StartMinute == 1020 && State.ScheduleId == Original && State.InitialChoice == INDEX_NONE &&
					Town->GetEnvironment().MinuteOfDay == 600.f && Borrowed.Context.Duty.Row.IsNone());
				if (!Test->TestEqual(TEXT("One history entry for one takeover"), State.StateHistory.Num(), BeforeClaim + 1)) return true;
				const auto& Entry = State.StateHistory.Last();
				Interrupted = Entry.Describe();
				Test->TestTrue(TEXT("Names the interrupted work, player, forge, priority and borrowed time"),
					Entry.Transition == ENPCTransition::Interrupted && Entry.Detail.Source == TEXT("玩家") &&
					Interrupted.Contains(TEXT("打铁中断 → 借用 17:00 ") + Borrowed.ActivityLabel) &&
					Interrupted.Contains(TEXT("来源 · 玩家")) && Interrupted.Contains(TEXT("原因 · 抢占")) &&
					Interrupted.Contains(Forge->DisplayName) && Interrupted.Contains(TEXT("玩家优先")) &&
					!Interrupted.Contains(TEXT("工位交接")) && !Interrupted.Contains(Forge->InstanceId.ToString()));
				Debugger->ToggleInspector();
				const auto Root = Debugger->GetCachedWidget();
				Test->TestTrue(TEXT("The actual inspector text includes the full incident"), Root && HasTownText(Root.ToSharedRef(), Interrupted));
				Test->AddInfo(Interrupted);
				for (int32 I=0; I<12; ++I) Smith->Scheduler->EvaluateNow(TEXT("持续占用复查"));
				Test->TestEqual(TEXT("No duplicate incidents during reevaluation"), State.StateHistory.Num(), BeforeClaim + 1);
				Test->TestTrue(TEXT("No reroll during repeated evaluation"), State.Current.SameAction(Borrowed));
				BorrowTime = World->GetTimeSeconds();
				Stage = 3;
				return false;
			}
			if (Stage == 3)
			{
				if (World->GetTimeSeconds() - BorrowTime < 2.) return false;
				Test->TestTrue(TEXT("Borrowed choice stays stable across pulses and opening time"),
					Forge->IsOccupiedBy(Player) && State.Current.SameAction(Borrowed));
				Test->TestEqual(TEXT("No duplicate incidents during periodic checks"), State.StateHistory.Num(), BeforeClaim + 1);
				Town->SetMinuteOfDay(605);
				Test->TestTrue(TEXT("Debugger releases original slot even when selection changes"), Debugger->TogglePlayerClaim(nullptr));
				Stage = 4;
				return false;
			}
			if (!Forge->IsOccupiedBy(Smith.Get())) return false;
			Test->TestTrue(TEXT("10:05 resumed real work"), !State.Current.bBorrowed &&
				State.Current.WinningRowId == Original && Smith->GetInteractionPose() == ETownInteractionPose::Work);
			Test->TestTrue(TEXT("Return adds a recovery and preserves the original cause"),
				State.StateHistory.Last().Transition == ENPCTransition::Resumed &&
				State.StateHistory.Last().Describe().Contains(TEXT("恢复打铁")) &&
				State.StateHistory.IsValidIndex(BeforeClaim) && State.StateHistory[BeforeClaim].Describe() == Interrupted);
			Test->AddInfo(State.StateHistory.Last().Describe());
			Test->TestTrue(TEXT("Second takeover"), Forge->TryClaimSlot(Player));
			Smith->Scheduler->EvaluateNow(TEXT("再次抢占"));
			Test->TestTrue(TEXT("Borrowed again"), State.Current.bBorrowed);
			Test->TestTrue(TEXT("An explicit evaluation cannot hide a second takeover"),
				State.StateHistory.Last().Detail.Source == TEXT("玩家") && State.StateHistory.Last().Minute == 605);
			Town->SetMinuteOfDay(1020);
			Smith->Scheduler->EvaluateNow(TEXT("自然换班"));
			Test->TestTrue(TEXT("Real evening begins with its own selection"), !State.Current.bBorrowed &&
				State.ScheduleId == Borrowed.WinningRowId && State.InitialChoice != INDEX_NONE);
			Test->TestTrue(TEXT("Natural handoff is not a preemption or recovery"),
				State.StateHistory.Last().Transition == ENPCTransition::Normal &&
				State.StateHistory.Last().Describe().Contains(TEXT("时段切换")) && State.StateHistory.Last().Detail.Source.IsEmpty());
			Forge->ReleaseSlot(Player);
			Smith->Scheduler->EvaluateNow(TEXT("已过工作时间"));
			Test->TestTrue(TEXT("Released too late to reclaim"), State.Current.WinningRowId != Original &&
				!Forge->IsOccupiedBy(Smith.Get()));
			Test->AddInfo(TEXT("10:00 player takeover, 10:05 return, 17:00 normal handoff verified"));
			return true;
		}
	};
}

bool FTownBorrowTest::RunTest(const FString&)
{
	if (AutomationCommon::GetAnyGameWorld()) return false;
	AddExpectedMessage(TEXT("被抢占 · 玩家"), ELogVerbosity::Warning,
		EAutomationExpectedMessageFlags::Contains, 2, false);
	ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/EcoForge/Maps/L_EcoForge_Showcase")));
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FTownBorrowVisit(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTwinfordClaimTest, "EcoForge.Town.Twinford.InterruptionPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTwinfordClaimTest::RunTest(const FString&)
{
	if (AutomationCommon::GetAnyGameWorld()) return false;
	AddExpectedMessage(TEXT("被抢占 · 玩家"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1, false);
	ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/EcoForge/Maps/L_EcoForge_Twinford")));
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Started = FPlatformTime::Seconds(), Stage = 0]() mutable
	{
		if (FPlatformTime::Seconds() - Started > 45.)
		{
			AddError(FString::Printf(TEXT("Twinford takeover timed out in stage %d"), Stage));
			return true;
		}
		auto* World = AutomationCommon::GetAnyGameWorld();
		auto* Town = World ? World->GetSubsystem<UTownWorldSubsystem>() : nullptr;
		if (!Town || Town->GetNPCs().Num() != 20) return false;
		UTownDebugWidget* Panel = nullptr;
		for (TObjectIterator<UTownDebugWidget> It; It; ++It)
			if (It->GetWorld() == World && It->IsInViewport()) Panel = *It;
		if (!Panel || !Panel->GetCachedWidget()) return false;
		const auto Root = Panel->GetCachedWidget().ToSharedRef();
		if (Stage == 0)
		{
			Town->SetClockPaused(true);
			Town->SetMinuteOfDay(8 * 60 + 49);
			Panel->ToggleInspector();
			Stage = 1;
			return false;
		}
		ATownNPCCharacter* Amber = nullptr;
		ATownNPCCharacter* Jade = nullptr;
		for (const auto& NPC : Town->GetNPCs())
		{
			if (!NPC.IsValid() || NPC->NPCId != TEXT("100001")) continue;
			if (NPC->HomeOrigin.Y < 0) Amber = NPC.Get();
			else Jade = NPC.Get();
		}
		if (!Amber || !Jade) return false;
		const auto& Local = Amber->Scheduler->GetSnapshot();
		const auto& Other = Jade->Scheduler->GetSnapshot();
		auto* Forge = Town->FindInstance(Amber->BindingIds.FindRef(TEXT("WorkForge")));
		if (!Forge) return false;
		if (Stage == 1)
		{
			if (!Forge->IsOccupiedBy(Amber)) return false;
			// Pick by the displayed town, even if the two copies of 100001 spawned in a different order.
			for (int32 I = 1; I <= 2; ++I)
			{
				auto Pick = FindTownButton(Root, Amber->Identity.DisplayName + FString::Printf(TEXT(" #%d"), I));
				if (!TestTrue(TEXT("Both smiths are selectable"), Pick.IsValid())) return true;
				Pick->SimulateClick();
				if (HasTownText(Root, TEXT("出生事件箱 · 琥珀镇"))) break;
			}
			auto Claim = FindTownButton(Root, TEXT("模拟玩家抢占"));
			if (!TestTrue(TEXT("Takeover button enabled"), Claim && Claim->IsEnabled())) return true;
			Claim->SimulateClick();
			if (!TestTrue(TEXT("Only the chosen forge changed hands"), Forge->IsOccupiedBy(World->GetFirstPlayerController()->GetPawn()))) return true;
			Stage = 2;
			return false;
		}
		if (!Local.Current.bBorrowed || !HasTownText(Root, TEXT("来源 · 玩家"))) return false;
		const FString Incident = Local.StateHistory.Last().Describe();
		TestTrue(TEXT("Amber inspector names the exact local event"),
			Incident.StartsWith(TEXT("08:49")) && Incident.Contains(TEXT("打铁中断")) && Incident.Contains(Forge->DisplayName) &&
			Incident.Contains(TEXT("借用 17:00")) && HasTownText(Root, Incident));
		TestTrue(TEXT("The other 100001 in Jade has no player interruption"),
			!Other.Current.bBorrowed && !Other.StateHistory.ContainsByPredicate([](const FNPCStateHistoryEntry& Entry)
			{ return Entry.Detail.Source == TEXT("玩家"); }));
		AddInfo(Incident);
		auto Release = FindTownButton(Root, TEXT("归还 · ") + Forge->DisplayName);
		if (TestTrue(TEXT("Return button matches the local forge"), Release && Release->IsEnabled())) Release->SimulateClick();
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	return true;
}
#endif
