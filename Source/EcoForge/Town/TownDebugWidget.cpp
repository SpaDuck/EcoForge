#include "TownDebugWidget.h"
#include "TownEventBox.h"
#include "TownStreamingZone.h"
#include "EngineUtils.h"
#include "NPCAbilityComponent.h"
#include "NPCAbility.h"
#include "NPCBehaviorScheduler.h"
#include "TownNPCCharacter.h"
#include "TownTags.h"
#include "TownWorldSubsystem.h"
#include "TownWorldObject.h"
#include "Ecology/EcoUiStyle.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "TimerManager.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

FString FNPCStateHistoryEntry::Describe() const
{
	FString From = Cause;
	if (Transition == ENPCTransition::Interrupted) From = PreviousActivity + TEXT("中断");
	else if (Transition == ENPCTransition::Blocked) From = PreviousActivity + TEXT("受阻");
	else if (Transition == ENPCTransition::Resumed) From = PreviousActivity.IsEmpty() ? TEXT("等待重试") : PreviousActivity;

	FString To = Decision.ActivityLabel;
	if (Decision.WinningSource == ENPCSource::None)
		To = Detail.Source.IsEmpty() ? TEXT("待命") : TEXT("等待重试");
	else if (Decision.bEarlyStart)
		To = TEXT("提前执行 ") + TownTime::Format(BorrowStartMinute) + TEXT(" ") + To;
	else if (Decision.bBorrowed)
		To = TEXT("借用 ") + TownTime::Format(BorrowStartMinute) + TEXT(" ") + To;
	else if (Transition == ENPCTransition::Resumed)
		To = TEXT("恢复") + To;
	else if (Decision.WinningSource == ENPCSource::Schedule &&
		(Transition == ENPCTransition::Interrupted || Transition == ENPCTransition::Blocked))
		To = (PreviousActivity == To ? TEXT("重试") : TEXT("改选")) + To;

	FString Result = TownTime::Format(Minute) + TEXT("   ") + From + TEXT(" → ") + To;
	if (!Detail.Source.IsEmpty())
		Result += TEXT("\n    来源 · ") + Detail.Source + TEXT("\n    原因 · ") + Detail.Reason;
	return Result;
}

namespace TownHUD
{
	const FLinearColor Mint(.32f, .96f, .78f);
	const FLinearColor Gold(1.f, .73f, .31f);
	const FLinearColor Pale(.76f, .86f, .94f);
	const FLinearColor Blue(.075f, .17f, .25f);
	const FLinearColor Teal(.035f, .35f, .31f);
	const FLinearColor Red(.64f, .09f, .055f);

	TSharedRef<STextBlock> Label(const FString& Text, int32 Size = 11, FLinearColor Ink = Pale)
	{
		return SNew(STextBlock).Text(FText::FromString(Text)).Font(FEcoUiStyle::MakeFont(Size, Size >= 13))
			.ColorAndOpacity(Ink).AutoWrapText(true).WrappingPolicy(ETextWrappingPolicy::AllowPerCharacterWrapping);
	}

	TSharedRef<SButton> LiveButton(TFunction<FString()> Caption, TFunction<void()> Action, TFunction<FLinearColor()> Color)
	{
		return SNew(SButton).ButtonColorAndOpacity_Lambda([Color]() { return FSlateColor(Color()); })
			.ContentPadding(FMargin(6, 5)).HAlign(HAlign_Center).IsFocusable(false)
			.OnClicked_Lambda([Action]() { Action(); return FReply::Handled(); })
			[ SNew(STextBlock).Font(FEcoUiStyle::MakeFont(11, true))
				.Text_Lambda([Caption]() { return FText::FromString(Caption()); })
				.AutoWrapText(true).WrappingPolicy(ETextWrappingPolicy::AllowPerCharacterWrapping)
				.ColorAndOpacity(FLinearColor::White) ];
	}

	TSharedRef<SButton> Button(const FString& Caption, TFunction<void()> Action, FLinearColor Color = Blue)
	{
		return LiveButton([Caption]() { return Caption; }, MoveTemp(Action), [Color]() { return Color; });
	}

	TSharedRef<SBorder> Panel(const TSharedRef<SWidget>& Body)
	{
		static const FSlateRoundedBoxBrush Surface(FLinearColor(.018f, .04f, .067f, .98f), 10.f);
		return SNew(SBorder).BorderImage(&Surface).Padding(13)[Body];
	}
}

TSharedRef<SWidget> UTownDebugWidget::BuildGMPanel()
{
	using namespace TownHUD;
	const auto Self = TWeakObjectPtr<UTownDebugWidget>(this);
	const auto Body = SNew(SVerticalBox);
	auto Section = [&Body](const TCHAR* Title)
	{
		Body->AddSlot().AutoHeight().Padding(3, 12, 0, 4)[Label(Title, 13, Gold)];
	};
	auto Line = [&Body](TSharedPtr<STextBlock>& Target)
	{
		Target = Label(TEXT(""));
		Body->AddSlot().AutoHeight().Padding(3, 2)[Target.ToSharedRef()];
	};
	TSharedPtr<SHorizontalBox> Row;
	auto NewRow = [&Body, &Row]()
	{
		Row = SNew(SHorizontalBox);
		Body->AddSlot().AutoHeight()[Row.ToSharedRef()];
	};
	auto Env = [Self]() -> FTownWorldEnvState
	{
		static const FTownWorldEnvState Empty{};
		return Self.IsValid() && Self->Town.IsValid() ? Self->Town->EnvironmentFor(Self->Town->GMBox()) : Empty;
	};
	using FCommand = TFunction<void(UTownWorldSubsystem&)>;
	auto Add = [Self, &Row](TFunction<FString()> Text, FCommand Run, TFunction<FLinearColor()> Color)
	{
		if (!Row) return;
		Row->AddSlot().FillWidth(1.f).Padding(2)[LiveButton(MoveTemp(Text), [Self, Run]()
		{
			if (!Self.IsValid() || !Self->Town.IsValid()) return;
			Run(*Self->Town.Get());
			Self->Refresh();
		}, MoveTemp(Color))];
	};
	auto Fixed = [&Add](FString Text, FCommand Run, TFunction<bool()> Active = {})
	{
		Add([Text]() { return Text; }, MoveTemp(Run), [Active]() { return Active && Active() ? Teal : Blue; });
	};
	auto Jump = [&Fixed, Env](int32 Minute, const TCHAR* Name)
	{
		Fixed(TownTime::Format(Minute) + TEXT(" ") + Name, [Minute](auto& W) { W.SetMinuteOfDay(Minute); },
			[Env, Minute]() { return FMath::FloorToInt(Env().MinuteOfDay) == Minute; });
	};

	Body->AddSlot().AutoHeight()[Label(TEXT("GM 控制台"), 16, Mint)];
	if (GetWorld() && GetWorld()->IsGameWorld())
	{
		for (TActorIterator<ATownStreamingZone> It(GetWorld()); It; ++It)
		{
			StreamingZone=*It;
			Line(StreamingLine);
			NewRow();
			Fixed(TEXT("前往")+It->TownName, [Self](auto&){
				if (Self.IsValid() && Self->StreamingZone.IsValid()) Self->StreamingZone->Travel(Self->GetOwningPlayer(),true);
			});
			Fixed(TEXT("返回出生点"),[Self](auto&){
				if (Self.IsValid() && Self->StreamingZone.IsValid()) Self->StreamingZone->Travel(Self->GetOwningPlayer(),false);
			});
			break;
		}
	}
	Section(TEXT("时间控制"));
	Line(ClockLine);
	NewRow();
	Fixed(TEXT("-1小时"), [](auto& W) { W.SetMinuteOfDay(W.GetEnvironment().MinuteOfDay - 60.f); });
	Fixed(TEXT("+1小时"), [](auto& W) { W.SetMinuteOfDay(W.GetEnvironment().MinuteOfDay + 60.f); });
	NewRow();
	Jump(420, TEXT("开门"));
	Jump(600, TEXT("白日"));
	Jump(1050, TEXT("黄昏"));
	NewRow();
	Jump(1290, TEXT("回屋"));
	Jump(1350, TEXT("锁门"));
	Fixed(TEXT("次日同刻"), [](auto& W) { W.NextDay(); });
	NewRow();
	Add([Env]() { return FString(Env().bClockPaused ? TEXT("继续") : TEXT("暂停")); },
		[](auto& W) { W.SetClockPaused(!W.GetEnvironment().bClockPaused); },
		[Env]() { return Env().bClockPaused ? Teal : Blue; });
	for (int32 Rate : {1, 3, 8})
	{
		Fixed(FString::Printf(TEXT("%dx"), Rate), [Rate](auto& W) { W.SetTimeScale(2.f * Rate); },
			[Env, Rate]() { return FMath::IsNearlyEqual(Env().TimeScaleMinutesPerSec, 2.f * Rate); });
	}

	Section(TEXT("城镇事件 / 攻打城镇"));
	Line(RaidLine);
	NewRow();
	Fixed(TEXT("切换事件箱"), [](auto& W){ W.CycleEventBox(); });
	Fixed(TEXT("本箱切换天气"), [](auto& W){
		if (auto* Box = W.GMBox()) Box->SetLocalWeather(static_cast<ETownWeatherType>((static_cast<int32>(Box->Weather)+1)%3));
		else W.CycleWeather();
	});
	NewRow();
	Add([Env]() { return FString(Env().bBanditRaidActive ? TEXT("[R] 结束强盗攻城") : TEXT("[R] 发动强盗攻城")); },
		[](auto& W) { W.ToggleBanditRaid(); }, [Env]() { return Env().bBanditRaidActive ? Teal : Red; });
	NewRow();
	Add([Env]() { return FString(Env().bTavernDoorOpen ? TEXT("当前镇酒馆: 关门") : TEXT("当前镇酒馆: 开门")); },
		[](auto& W) { W.ToggleTavernDoor(); }, [Env]() { return Env().bManualDoor ? Teal : Blue; });
	Fixed(TEXT("自动管门"), [](auto& W) { W.ResumeDoorSchedule(); }, [Env]() { return !Env().bManualDoor; });

	Section(TEXT("全图天气"));
	NewRow();
	for (ETownWeatherType Weather : {ETownWeatherType::Sunny, ETownWeatherType::Rainy, ETownWeatherType::Stormy})
	{
		Fixed(FEcoUiStyle::WeatherToChinese(Weather), [Weather](auto& W) { W.SetWeather(Weather); },
			[Self, Weather]() { return Self.IsValid() && Self->Town.IsValid() && Self->Town->GetEnvironment().Weather == Weather; });
	}
	Section(TEXT("数据热重载"));
	Line(DataLine);
	NewRow();
	Fixed(TEXT("重载四表 (A/B 槽位)"), [](auto& W) { W.ReloadTownDatabase(); });
	return Panel(SNew(SScrollBox) + SScrollBox::Slot()[Body]);
}

TSharedRef<SWidget> UTownDebugWidget::RebuildWidget()
{
	using namespace TownHUD;
	DisplayedRoster.Reset();
	StackKey.Reset();
	const auto Self = TWeakObjectPtr<UTownDebugWidget>(this);
	auto NPCButton = [Self](const FString& Caption, TFunction<void(ATownNPCCharacter&)> Run)
	{
		return Button(Caption, [Self, Run]()
		{
			if (!Self.IsValid() || !Self->Town.IsValid() || !Self->Selected.IsValid() ||
				!IsValid(Self->Selected->Scheduler) || !IsValid(Self->Selected->Abilities)) return;
			Run(*Self->Selected.Get());
			Self->Refresh();
		});
	};

	WorldLine = Label(TEXT("ECOFORGE / TOWN"), 11, Mint);
	WorldLine->SetAutoWrapText(false);
	const auto Bar = SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(4, 0)
		[SNew(SScaleBox).Stretch(EStretch::ScaleToFit).StretchDirection(EStretchDirection::DownOnly)
			.HAlign(HAlign_Left)[WorldLine.ToSharedRef()]]
		+ SHorizontalBox::Slot().AutoWidth().Padding(3, 0)
		[LiveButton([]() { return FString(TEXT("[G] GM 控制台")); },
			[Self]() { if (Self.IsValid()) Self->ToggleGM(); },
			[Self]() { return Self.IsValid() && Self->bGMOpen ? Teal : Blue; })]
		+ SHorizontalBox::Slot().AutoWidth().Padding(3, 0)
		[LiveButton([]() { return FString(TEXT("[I] NPC 调试器")); },
			[Self]() { if (Self.IsValid()) Self->ToggleInspector(); },
			[Self]() { return Self.IsValid() && Self->bInspectorOpen ? Teal : Blue; })];
	AbilityText = Label(TEXT(""), 12);
	ScheduleText = Label(TEXT(""));
	HistoryText = Label(TEXT(""));
	Roster = SNew(SVerticalBox);
	Stack = SNew(SVerticalBox);
	Library = SNew(SVerticalBox);
	const auto ClaimButton = LiveButton([Self]()
	{
		return Self.IsValid() && Self->HasTestClaim() ? FString(TEXT("归还 · ")) + Self->TestClaim->DisplayName :
			FString(TEXT("模拟玩家抢占"));
	}, [Self]()
	{
		if (Self.IsValid()) Self->TogglePlayerClaim(Self->Selected.Get());
	}, [Self]() { return Self.IsValid() && Self->HasTestClaim() ? Teal : Blue; });
	ClaimButton->SetToolTipText(FText::FromString(TEXT("选中正在使用单人工位的 NPC。模拟抢占后，再点一次归还原工位。")));
	ClaimButton->SetEnabled(TAttribute<bool>::CreateLambda([Self]()
	{
		return Self.IsValid() && (Self->HasTestClaim() || Self->TestClaimTarget(Self->Selected.Get()));
	}));
	const auto Left = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[Label(TEXT("NPC 调试器"), 14, Mint)]
		+ SVerticalBox::Slot().Padding(0, 10)[SNew(SScrollBox) + SScrollBox::Slot()[Roster.ToSharedRef()]];
	const auto Middle = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[Label(TEXT("固定能力集   /   运行时状态"), 14, Mint)]
		+ SVerticalBox::Slot().FillHeight(1.25f).Padding(0, 6)[SNew(SScrollBox) + SScrollBox::Slot()[AbilityText.ToSharedRef()]]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().Padding(1)
			[NPCButton(TEXT("切换晕眩"), [](auto& N) { N.Abilities->ToggleStateTag(TownTags::State_Stunned); })]
			+ SHorizontalBox::Slot().AutoWidth().Padding(1)
			[NPCButton(TEXT("切换缴械"), [](auto& N) { N.Abilities->ToggleStateTag(TownTags::State_Disarmed); })]
			+ SHorizontalBox::Slot().FillWidth(1).Padding(1)
			[
				ClaimButton
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 14, 0, 6)[Label(TEXT("进阶反应栈   /   自上而下仲裁"), 14, Mint)]
		+ SVerticalBox::Slot().FillHeight(1.2f)[SNew(SScrollBox) + SScrollBox::Slot()[Stack.ToSharedRef()]]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 8)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().VAlign(VAlign_Center)[Label(TEXT("公共反应库"), 13, Gold)]
			+ SHorizontalBox::Slot().AutoWidth()[NPCButton(TEXT("恢复默认"), [](auto& N) { N.Scheduler->RestoreDefaults(); })]
		]
		+ SVerticalBox::Slot()[SNew(SScrollBox) + SScrollBox::Slot()[Library.ToSharedRef()]];
	const auto Right = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[Label(TEXT("24 小时基础日程"), 14, Mint)]
		+ SVerticalBox::Slot().FillHeight(.8f).Padding(0, 8)[SNew(SScrollBox) + SScrollBox::Slot()[ScheduleText.ToSharedRef()]]
		+ SVerticalBox::Slot().AutoHeight()[Label(TEXT("决策因果   /   最近 10 条"), 14, Gold)]
		+ SVerticalBox::Slot().FillHeight(1.2f).Padding(0, 8)[SNew(SScrollBox) + SScrollBox::Slot()[HistoryText.ToSharedRef()]];
	// The outer scale box fits a bounded canvas. Both panels share one row.
	GMPanel = SNew(SBox).WidthOverride(352.f)[BuildGMPanel()];
	InspectorPanel = SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(.23f).Padding(3, 0)[Panel(Left)]
		+ SHorizontalBox::Slot().FillWidth(.43f).Padding(3, 0)[Panel(Middle)]
		+ SHorizontalBox::Slot().FillWidth(.34f).Padding(3, 0)[Panel(Right)];
	GMPanel->SetVisibility(bGMOpen ? EVisibility::Visible : EVisibility::Collapsed);
	InspectorPanel->SetVisibility(bInspectorOpen ? EVisibility::Visible : EVisibility::Collapsed);
	return SNew(SScaleBox).Stretch(EStretch::ScaleToFit).StretchDirection(EStretchDirection::DownOnly)
		.VAlign(VAlign_Top)
		[
			SNew(SBox).WidthOverride(1260.f).HeightOverride(700.f)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(4, 6)[Panel(Bar)]
				+ SVerticalBox::Slot().FillHeight(1.f).Padding(4, 0, 4, 6)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)[GMPanel.ToSharedRef()]
					+ SHorizontalBox::Slot().FillWidth(1.f)[InspectorPanel.ToSharedRef()]
				]
			]
		];
}

void UTownDebugWidget::ToggleGM()
{
	bGMOpen = !bGMOpen;
	UpdatePanels();
}

void UTownDebugWidget::ToggleInspector()
{
	bInspectorOpen = !bInspectorOpen;
	UpdatePanels();
}

void UTownDebugWidget::UpdatePanels()
{
	if (GMPanel) GMPanel->SetVisibility(bGMOpen ? EVisibility::Visible : EVisibility::Collapsed);
	if (InspectorPanel) InspectorPanel->SetVisibility(bInspectorOpen ? EVisibility::Visible : EVisibility::Collapsed);
	if (APlayerController* PC = GetOwningPlayer())
	{
		PC->SetShowMouseCursor(HasOpenPanel());
		if (HasOpenPanel())
			PC->SetInputMode(FInputModeGameAndUI().SetHideCursorDuringCapture(false)
				.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock));
		else
			PC->SetInputMode(FInputModeGameOnly());
	}
	Refresh();
}

void UTownDebugWidget::NativeConstruct()
{
	Super::NativeConstruct();
	if (!GetWorld()) return;
	Town = GetWorld()->GetSubsystem<UTownWorldSubsystem>();
	UpdatePanels();
	GetWorld()->GetTimerManager().SetTimer(RefreshTimer, this, &ThisClass::Refresh, .2f, true);
}

bool UTownDebugWidget::HasTestClaim() const
{
	return TestClaim.IsValid() && TestPlayer.IsValid() && TestClaim->IsOccupiedBy(TestPlayer.Get());
}

ATownWorldObject* UTownDebugWidget::TestClaimTarget(ATownNPCCharacter* Subject) const
{
	if (!IsValid(Subject) || !IsValid(Subject->Scheduler) || !GetOwningPlayerPawn()) return nullptr;
	auto* Object = Subject->Scheduler->GetSnapshot().Current.Context.TargetObject.Get();
	return Object && Object->MaxSlots == 1 && Object->IsOccupiedBy(Subject) &&
		Object->CanClaim(GetOwningPlayerPawn()) ? Object : nullptr;
}

bool UTownDebugWidget::TogglePlayerClaim(ATownNPCCharacter* Subject)
{
	if (HasTestClaim())
	{
		TestClaim->ReleaseSlot(TestPlayer.Get());
		TestClaim.Reset();
		TestPlayer.Reset();
		return true;
	}
	auto* Object = TestClaimTarget(Subject);
	auto* Player = GetOwningPlayerPawn();
	if (!Object || !Object->TryClaimSlot(Player)) return false;
	TestClaim = Object;
	TestPlayer = Player;
	return true;
}

void UTownDebugWidget::NativeDestruct()
{
	if (HasTestClaim() && GetWorld() && !GetWorld()->bIsTearingDown) TogglePlayerClaim(nullptr);
	if (GetWorld()) GetWorld()->GetTimerManager().ClearTimer(RefreshTimer);
	Super::NativeDestruct();
}

void UTownDebugWidget::ReleaseSlateResources(bool bReleaseChildren)
{
	GMPanel.Reset();
	InspectorPanel.Reset();
	ClockLine.Reset();
	StreamingLine.Reset();
	StreamingZone.Reset();
	RaidLine.Reset();
	DataLine.Reset();
	WorldLine.Reset();
	AbilityText.Reset();
	ScheduleText.Reset();
	HistoryText.Reset();
	Roster.Reset();
	Stack.Reset();
	Library.Reset();
	Super::ReleaseSlateResources(bReleaseChildren);
}

void UTownDebugWidget::Refresh()
{
	using namespace TownHUD;
	if (!Town.IsValid() || !WorldLine || !ClockLine || !RaidLine || !DataLine) return;
	if (StreamingLine && StreamingZone.IsValid())
		StreamingLine->SetText(FText::FromString(StreamingZone->Status()));
	const auto Env = Town->EnvironmentFor(Town->GMBox());
	const FString Clock = FString::Printf(TEXT("当前时间 %s (%s · %gx)"),
		*TownTime::Format(FMath::FloorToInt(Env.MinuteOfDay)), Env.bClockPaused ? TEXT("暂停") : TEXT("流动"),
		Env.TimeScaleMinutesPerSec / 2.f);
	const TCHAR* Raid = !Env.bHasLocalEvents ? TEXT("事件箱异常") : Env.bBanditRaidActive ? TEXT("强盗攻城中") : TEXT("小镇平静");
	const TCHAR* Weather = !Env.bHasLocalEvents ? TEXT("未知") : Env.Weather == ETownWeatherType::Sunny ? TEXT("晴") :
		(Env.Weather == ETownWeatherType::Rainy ? TEXT("雨") : TEXT("暴"));
	const FString SlotLabel = Env.ActiveBatchSlot.IsEmpty() ? FString(TEXT("待加载")) : Env.ActiveBatchSlot;
	const FString Header = FString::Printf(TEXT("ECOFORGE / TOWN     %s     酒馆: %s     治安: %s     天气: %s     槽位: %s"),
		*Clock, Env.bTavernDoorOpen ? TEXT("营业中") : TEXT("已打烊"), Raid, Weather, *SlotLabel);
	WorldLine->SetText(FText::FromString(Header));
	WorldLine->SetColorAndOpacity(Env.bBanditRaidActive || !Env.DatabaseError.IsEmpty() ? Gold : Mint);
	ClockLine->SetText(FText::FromString(FString::Printf(TEXT("第 %d 天  ·  %s"), Env.DayIndex+1, *Clock)));
	RaidLine->SetText(FText::FromString(Town->EventLabel(Town->GMBox()) + TEXT(" · ") + Raid + TEXT(" · ") + Weather));
	RaidLine->SetColorAndOpacity(Env.bBanditRaidActive ? Gold : Mint);
	auto Sorted = Town->GetNPCs();
	Sorted.RemoveAll([](const auto& Ref) { return !Ref.IsValid(); });
	FString Summary = FString::Printf(TEXT("%s   ·   已加载 %d 位 NPC"), *SlotLabel, Sorted.Num());
	if (!Env.DatabaseError.IsEmpty()) Summary += TEXT("\n") + Env.DatabaseError;
	DataLine->SetText(FText::FromString(Summary));
	if (!bInspectorOpen || !Roster || !Stack || !Library || !AbilityText || !ScheduleText || !HistoryText) return;
	Sorted.StableSort([](const auto& A, const auto& B) { return A->NPCId.LexicalLess(B->NPCId); });
	if (!Sorted.Contains(Selected))
	{
		Selected.Reset();
		if (!Sorted.IsEmpty()) Selected = Sorted[0];
	}

	TArray<FString> Labels;
	int32 SelectedIndex = INDEX_NONE;
	int32 First = 0;
	for (int32 I = 0; I < Sorted.Num(); ++I)
	{
		const auto& Ref = Sorted[I];
		if (Ref == Selected) SelectedIndex = I;
		if (Ref->NPCId != Sorted[First]->NPCId) First = I;
		FString Title = Ref->NPCId.ToString() + TEXT(" · ") + Ref->Identity.DisplayName;
		if (I > First || (Sorted.IsValidIndex(I + 1) && Sorted[I + 1]->NPCId == Ref->NPCId))
			Title += FString::Printf(TEXT(" #%d"), I - First + 1);
		Labels.Add(MoveTemp(Title));
	}
	if (DisplayedRoster != Sorted || Highlighted != Selected || RosterLabels != Labels)
	{
		DisplayedRoster = MoveTemp(Sorted);
		RosterLabels = MoveTemp(Labels);
		Highlighted = Selected;
		StackKey.Reset();
		Roster->ClearChildren();
		const auto Self = TWeakObjectPtr<UTownDebugWidget>(this);
		for (int32 I = 0; I < DisplayedRoster.Num(); ++I)
		{
			const auto Ref = DisplayedRoster[I];
			Roster->AddSlot().AutoHeight().Padding(0, 3)
			[Button(RosterLabels[I], [Self, Ref]()
			{
				if (Self.IsValid() && Ref.IsValid()) { Self->Selected = Ref; Self->Refresh(); }
			}, Ref == Selected ? Teal : Blue)];
		}
	}
	if (!Selected.IsValid() || !IsValid(Selected->Abilities) || !IsValid(Selected->Scheduler))
	{
		AbilityText->SetText(FText::FromString(TEXT("等待 NPC 入场")));
		Stack->ClearChildren();
		Library->ClearChildren();
		ScheduleText->SetText(FText::GetEmpty());
		HistoryText->SetText(FText::GetEmpty());
		return;
	}
	const auto& State = Selected->Scheduler->GetSnapshot();
	FString Info = RosterLabels[SelectedIndex] + TEXT("  ·  ") + Selected->Abilities->GetActiveStateTags().ToStringSimple();
	const auto& Identity = Selected->Identity;
	Info += TEXT("\n真实阵营 · ") + StaticEnum<ENPCFaction>()->GetNameStringByValue(static_cast<int64>(Identity.Faction));
	Info += TEXT("\n出生事件箱 · ") + Town->EventLabel(Selected->Scheduler->GetEventBox());
	if (auto* Box = Selected->Scheduler->GetEventBox(); Box && Box->RootBox() && Box->RootBox()->bUnderAttack)
	{
		const auto* Root = Box->RootBox();
		Info += FString::Printf(TEXT("\n本轮进攻者 · %d 人"), Root->RaiderCount());
		for (const auto& Pair : Root->GetRaiders())
			if (const auto* Attacker = Pair.Value.Get())
				Info += TEXT("\n    ") + Attacker->Identity.DisplayName + TEXT(" · ") + Pair.Key.ToString().Left(8);
	}
	Info += TEXT("\n所属 · ") + Town->GetPlaces().Describe(Selected->HomeMembership(Town->GetPlaces()));
	Info += TEXT("\n当前 · ") + Town->GetPlaces().Describe(Selected->GetActorLocation());
	for (const auto& A : Selected->Abilities->Status())
	{
		Info += TEXT("\n") + A.AbilityTag.ToString();
		const auto* Instance = Selected->Abilities->FindAbility(A.AbilityTag);
		if (Instance && Instance->bPassive) Info += TEXT("    [被动生效]");
		else if (A.bIsExecuting) Info += TEXT("    [执行中]");
		else if (A.bIsAvailable) Info += TEXT("    [可用]");
		else Info += TEXT("    [被阻塞: ") + A.BlockingTag.ToString() + TEXT("]");
		for (const auto& Grant : Identity.GrantedAbilities)
			if (Grant.AbilityTag == A.AbilityTag)
				for (const auto& Param : Grant.Parameters)
					Info += TEXT("    ") + Param.Key + TEXT(" = ") + Param.Value;
	}
	if (!Selected->Abilities->LastActionResult.IsEmpty())
		Info+=TEXT("\n最近步骤  ·  ")+Selected->Abilities->LastActionResult;
	AbilityText->SetText(FText::FromString(Info));
	const auto& DB = Town->GetDatabase();
	FString Schedule;
	if (const auto* Ids = DB.ScheduleIds.Find(Selected->NPCId))
	{
		for (FName Id : *Ids)
		{
			const auto& Row = DB.Schedules[Id];
			const bool bHit = State.ScheduleId == Id;
			const bool bEarly = State.Current.bEarlyStart && State.Current.WinningRowId==Id;
			const FString Status = FString(Row.bStartNextOnSuccess ? TEXT("单次接续 ") : Row.bOncePerSlot ? TEXT("单次 ") : TEXT("")) +
				(bHit ? State.ScheduleStatus : bEarly ? FString(TEXT("提前执行中")) : FString());
			if (!Row.Alternatives.IsEmpty())
			{
				int64 Total = 0;
				for (int32 J = 0; J < Row.NumActivities(); ++J) Total += Row.Activity(J).Weight;
				Schedule += FString::Printf(TEXT("%s  %s – %s  %s  %s\n"), bHit ? TEXT("▶") : TEXT("   "),
					*TownTime::Format(Row.StartMinute), *TownTime::Format(Row.EndMinute), *Id.ToString(),
					*Status);
				for (int32 J = 0; J < Row.NumActivities(); ++J)
				{
					const auto& A = Row.Activity(J);
					Schedule += FString::Printf(TEXT("    %s %.1f%%  %s%s\n"),
						(bEarly || (bHit && !State.Current.bEarlyStart && !State.Current.bBorrowed)) && State.ScheduleChoice == J ? TEXT("●") : TEXT("○"),
						100.0 * A.Weight / Total, *A.ActivityLabel,
						(bEarly || (bHit && !State.Current.bEarlyStart)) && State.InitialChoice == J ? TEXT("  · 初选") : TEXT(""));
				}
				if ((bEarly || (bHit && !State.Current.bEarlyStart)) && !State.FallbackReason.IsEmpty()) Schedule += TEXT("    改选原因  ") + State.FallbackReason + TEXT("\n");
				continue;
			}
			Schedule += FString::Printf(TEXT("%s  %s – %s    %s   %s\n"), bHit ? TEXT("▶") : TEXT("   "),
				*TownTime::Format(Row.StartMinute), *TownTime::Format(Row.EndMinute), *(Id.ToString() + TEXT(" · ") + Row.ActivityLabel),
				*Status);
		}
	}
	ScheduleText->SetText(FText::FromString(Schedule));
	FString Log;
	const auto& History = State.StateHistory;
	for (int32 I = History.Num() - 1; I >= FMath::Max(0, History.Num() - 10); --I)
	{
		if (!Log.IsEmpty()) Log += TEXT("\n\n");
		Log += History[I].Describe();
	}
	HistoryText->SetText(FText::FromString(Log));
	FString NewKey = Selected->GetName();
	for (const auto& Trace : State.Trace) NewKey += Trace.ReactionId.ToString() + TEXT("|") + Trace.Reason;
	if (NewKey != StackKey)
	{
		StackKey = NewKey;
		RebuildInspector();
	}
}

void UTownDebugWidget::RebuildInspector()
{
	if (!Town.IsValid() || !Selected.IsValid() || !IsValid(Selected->Scheduler) || !Stack || !Library) return;
	using namespace TownHUD;
	Stack->ClearChildren();
	Library->ClearChildren();
	const auto& DB = Town->GetDatabase();
	const auto& Trace = Selected->Scheduler->GetSnapshot().Trace;
	const auto Self = TWeakObjectPtr<UTownDebugWidget>(this);
	auto Control = [Self](const FString& Text, TFunction<void(UNPCBehaviorSchedulerComponent&)> Run, FLinearColor Color = Blue)
	{
		return Button(Text, [Self, Run]()
		{
			if (!Self.IsValid() || !Self->Town.IsValid() || !Self->Selected.IsValid() ||
				!IsValid(Self->Selected->Scheduler) || !IsValid(Self->Selected->Abilities)) return;
			Run(*Self->Selected->Scheduler);
			Self->Refresh();
		}, Color);
	};
	TArray<FName> Remaining;
	DB.Reactions.GetKeys(Remaining);
	Remaining.Sort(FNameLexicalLess());
	for (int32 I = 0; I < Trace.Num(); ++I)
	{
		const auto& Entry = Trace[I];
		Remaining.Remove(Entry.ReactionId);
		const auto* Row = DB.Reactions.Find(Entry.ReactionId);
		const FString Title = Entry.ReactionId.ToString() + TEXT(" · ") +
			(Row ? Row->DisplayName : FString(TEXT("未找到"))) + TEXT("\n") + Entry.Reason;
		Stack->AddSlot().AutoHeight().Padding(0, 2)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().VAlign(VAlign_Center)[Label(Title, 11, Entry.bHit ? Mint : Pale)]
			+ SHorizontalBox::Slot().AutoWidth()[Control(TEXT("↑"), [I](auto& S) { S.MoveReaction(I, -1); })]
			+ SHorizontalBox::Slot().AutoWidth()[Control(TEXT("↓"), [I](auto& S) { S.MoveReaction(I, 1); })]
			+ SHorizontalBox::Slot().AutoWidth()[Control(TEXT("启停"), [I](auto& S) { S.ToggleReaction(I); })]
			+ SHorizontalBox::Slot().AutoWidth()[Control(TEXT("移除"), [I](auto& S) { S.RemoveReaction(I); }, Red)]
		];
	}
	for (FName Id : Remaining)
	{
		const auto& Row = DB.Reactions[Id];
		Library->AddSlot().AutoHeight().Padding(0, 2)
		[Control(Id.ToString() + TEXT(" · ") + Row.DisplayName + TEXT("   ＋ 挂载"),
			[Id](auto& S) { S.AddReaction(Id); }, Teal)];
	}
}
