#include "TownObjectPicker.h"
#include "TownPlaceDetails.h"
#include "PropertyCustomizationHelpers.h"
#include "Town/TownNPCSpawner.h"
#include "Town/TownObjectCatalog.h"
#include "Town/TownWorldObject.h"
#include "Town/TownTypes.h"
#include "Town/TownTags.h"
#include "TownScopeOptions.h"
#include "EcoForgeGameMode.h"
#include "PropertyEditorModule.h"
#include "IDetailCustomization.h"
#include "DetailLayoutBuilder.h"
#include "DetailCategoryBuilder.h"
#include "DetailWidgetRow.h"
#include "IPropertyUtilities.h"
#include "ScopedTransaction.h"
#include "EditorUndoClient.h"
#include "Editor.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Tests/AutomationEditorCommon.h"
#include "Tests/AutomationCommon.h"
#include "ImageUtils.h"
#endif

namespace TownObjectPicker
{
namespace
{
FText Text(const FString& S) { return FText::FromString(S); }

struct FUse
{
	FName Slot;
	FFilter Filter;
	TArray<FString> Activities;
	TArray<FString> Sources;
};

struct FPlan
{
	TArray<FUse> Uses;
	bool bNeedsPlace=false, bNeedsTown=false;
	TArray<UDataTable*> Tables;
	FString Problem;

	const FUse* Find(FName Key) const
	{
		return Uses.FindByPredicate([Key](const FUse& Use){return Use.Slot==Key;});
	}

	void Add(FName Key,FGameplayTag Tag,const FString& Activity,const FString& Source)
	{
		if (Key.IsNone()) return;
		auto* Use=Uses.FindByPredicate([Key](const auto& U){return U.Slot==Key;});
		if (!Use)
		{
			Use=&Uses.AddDefaulted_GetRef();
			Use->Slot=Key;
			Use->Filter.Type=Tag.GetTagName();
			Use->Filter.bInteraction=true;
		}
		if (Use->Filter.Type!=Tag.GetTagName())
		{
			Problem=TEXT("绑定类型冲突，请检查 NPC Studio · ")+Key.ToString();
			Use->Filter.Type=NAME_None;
			return;
		}
		Use->Activities.AddUnique(Activity);
		Use->Sources.AddUnique(Source);
	}

	void Read(const ATownNPCSpawner& Marker)
	{
		auto* Master=Marker.GetEditorMaster();
		if (Master) Tables.Add(Master);
		const auto* Row=Master && !Marker.NPCId.IsNone()?Master->FindRow<FNPCMasterRow>(Marker.NPCId,TEXT("Spawner"),false):nullptr;
		if (!Row) { Problem=TEXT("请先选择已发布的 NPC 编号。"); return; }
		auto* Schedules=Row->BaseScheduleTable.LoadSynchronous();
		auto* Reactions=Row->ReactionLibraryTable.LoadSynchronous();
		if (!Schedules || !Reactions) { Problem=TEXT("无法读取已发布的日程或反应。"); return; }
		Tables.Append({Schedules,Reactions});
		auto* Definitions = TownDefinitions::Load(TEXT("DT_AbilityDefinitions"));
		if (Definitions) Tables.Add(Definitions);
		auto CheckScope = [&](const auto& Action)
		{
			if (!Action.TargetBinding.IsNone()) return;
			const auto* Def = TownScopeOptions::Find(Definitions, Action.RequiredAbilityTag);
			if (!Def) return;
			const auto Mode = Def->ScopeFor(Action.TargetObjectTag,Action.TargetScope,true);
			bNeedsPlace |= Mode==ETownTargetScope::HomePlace;
			bNeedsTown |= Mode==ETownTargetScope::HomeTown;
		};
		for (FName Id : Row->ScheduleRowIds)
		{
			const auto* S=Schedules->FindRow<FNPCScheduleRow>(Id,TEXT("Spawner"),false);
			if (!S || S->NPCId!=Marker.NPCId) continue;
			for (int32 I=0; I<S->NumActivities(); ++I)
			{
				const auto& A=S->Activity(I);
				const FString Source=FString::Printf(TEXT("%02d:%02d–%02d:%02d  %s"),S->StartMinute/60,S->StartMinute%60,
					S->EndMinute/60,S->EndMinute%60,*A.ActivityLabel);
				CheckScope(A);
				Add(A.TargetBinding,A.TargetObjectTag,A.ActivityLabel,Source);
			}
		}
		if (Reactions)
			for (const auto& Slot : Row->Reactions)
			{
				if (!Slot.bEnabled) continue;
				if (const auto* R=Reactions->FindRow<FNPCReactionRow>(Slot.ReactionId,TEXT("Spawner"),false))
				{
					CheckScope(*R);
					Add(R->TargetBinding,R->TargetObjectTag,R->DisplayName,TEXT("反应  ")+R->DisplayName);
				}
			}
	}
};

const FLinearColor Muted(.62f,.66f,.7f);
const FLinearColor Accent(.45f,.87f,.92f);
const FLinearColor Warn(1.f,.66f,.26f);

class SInstanceTargets final : public SCompoundWidget, public FSelfRegisteringEditorUndoClient
{
	TWeakObjectPtr<ATownNPCSpawner> Marker;
	TWeakPtr<IPropertyUtilities> Utilities;
	TArray<TWeakObjectPtr<UDataTable>> Watched;
	bool bPending=false;
	bool bEditing=false;

	void Queue()
	{
		if (bPending || bEditing) return;
		bPending=true;
		RegisterActiveTimer(0.f,FWidgetActiveTimerDelegate::CreateSP(this,&SInstanceTargets::TickRefresh));
	}
	EActiveTimerReturnType TickRefresh(double,float)
	{
		bPending=false;
		Rebuild();
		return EActiveTimerReturnType::Stop;
	}
	void Moved(AActor* Actor)
	{
		if (Actor && (Actor==Marker.Get() || Actor->IsA<ATownArea>())) Queue();
	}
	void Changed(UObject* Object,FPropertyChangedEvent& Event)
	{
		if (Object && (Object==Marker.Get() || Object->IsA<AEcoForgeGameMode>() || Object->IsA<ATownWorldObject>() ||
			Object->IsA<ATownArea>() || Object->GetTypedOuter<ATownArea>())) Queue();
	}
	void Unwatch()
	{
		for (auto Table : Watched)
			if (Table.IsValid()) Table->OnDataTableChanged().RemoveAll(this);
		Watched.Reset();
	}
	virtual void PostUndo(bool) override { Queue(); }
	virtual void PostRedo(bool) override { Queue(); }

	TSharedRef<SWidget> Open(FName Type)
	{
		if (!Marker.IsValid()) return SNullWidget::NullWidget;
		FPlan Plan;
		Plan.Read(*Marker);
		if (const auto* Use=Plan.Find(Type); Use && Use->Filter.Type!=NAME_None)
		{
			FFilter Filter=Use->Filter;
			Filter.Origin=Marker->GetActorLocation();
			Filter.Current=Marker->BindingIds.FindRef(Type);
			return Menu(*Marker->GetWorld(),Filter,[Weak=SharedThis(this).ToWeakPtr(),Type](FGuid Id){
				if (auto Self=Weak.Pin()) Self->Assign(Type,Id);
			});
		}
		Queue();
		return SNew(STextBlock).Text(Text(TEXT("配置已更新，请重新选择。")));
	}

public:
	SLATE_BEGIN_ARGS(SInstanceTargets) {}
	SLATE_END_ARGS()
	void Construct(const FArguments&,ATownNPCSpawner* InMarker,TWeakPtr<IPropertyUtilities> InUtilities)
	{
		Marker=InMarker;
		Utilities=InUtilities;
		FCoreUObjectDelegates::OnObjectPropertyChanged.AddSP(this,&SInstanceTargets::Changed);
		GEngine->OnActorMoved().AddSP(this,&SInstanceTargets::Moved);
		GEngine->OnLevelActorListChanged().AddSP(this,&SInstanceTargets::Queue);
		Rebuild();
	}
	virtual ~SInstanceTargets()
	{
		FCoreUObjectDelegates::OnObjectPropertyChanged.RemoveAll(this);
		if (GEngine)
		{
			GEngine->OnActorMoved().RemoveAll(this);
			GEngine->OnLevelActorListChanged().RemoveAll(this);
		}
		Unwatch();
	}

	bool Assign(FName Type,FGuid Id)
	{
		if (!Marker.IsValid() || bEditing || Type.IsNone()) return false;
		if (auto Utils=Utilities.Pin();Utils && !Utils->IsPropertyEditingEnabled()) return false;
		if (Id.IsValid())
		{
			// Recheck at commit in case the user imported another batch or edited the object while the menu was open.
			FPlan Plan;
			Plan.Read(*Marker);
			const auto* Use=Plan.Find(Type);
			if (!Use || Use->Filter.Type.IsNone()) { Queue(); return false; }
			auto Rows=UTownObjectCatalog::EditorSnapshot(*Marker->GetWorld());
			const auto* Row=Rows.FindByPredicate([Id](const auto& R){return R.Id==Id;});
			if (!Row || Row->Tag.GetTagName()!=Use->Filter.Type || Row->bDisabled ||
				Rows.FilterByPredicate([Id](const auto& R){return R.Id==Id;}).Num()!=1) { Queue(); return false; }
		}
		TGuardValue<bool> Editing(bEditing,true);
		FScopedTransaction Transaction(Text(TEXT("修改 NPC 交互目标")),!Marker->HasAnyFlags(RF_Transient));
		auto* Field=FindFProperty<FProperty>(ATownNPCSpawner::StaticClass(),Marker->BindingKeys.Contains(Type)?
			GET_MEMBER_NAME_CHECKED(ATownNPCSpawner,BindingKeys):GET_MEMBER_NAME_CHECKED(ATownNPCSpawner,BindingIds));
		Marker->Modify();
		Marker->PreEditChange(Field);
		Marker->BindingKeys.Remove(Type);
		if (Id.IsValid()) Marker->BindingIds.Add(Type,Id);
		else Marker->BindingIds.Remove(Type);
		FPropertyChangedEvent Change(Field,EPropertyChangeType::ValueSet);
		Marker->PostEditChangeProperty(Change);
		// A light details refresh reuses the old custom rows. Update the child immediately,
		// then let UE rebuild the backing property handles on the next tick.
		Rebuild();
		if (auto Utils=Utilities.Pin()) Utils->RequestForceRefresh();
		return true;
	}

	void Rebuild()
	{
		if (!Marker.IsValid()) return;
		Unwatch();
		FPlan Plan;
		Plan.Read(*Marker);
		for (UDataTable* Table : Plan.Tables)
		{
			Table->OnDataTableChanged().AddSP(this,&SInstanceTargets::Queue);
			Watched.Add(Table);
		}
		auto Body=SNew(SVerticalBox);
		ChildSlot[Body];
		auto Note=[&](const FString& Message,FLinearColor Color){
			Body->AddSlot().AutoHeight().Padding(0,2)[SNew(STextBlock).Text(Text(Message)).AutoWrapText(true).ColorAndOpacity(Color)];
		};
		FTownPlaces Places;
		Places.Collect(*Marker->GetWorld());
		if (Places.bHasPlaces)
		{
			const auto Origin = Marker->GetActorLocation();
			const auto M = Places.Resolve(Origin,Marker->EventBinding);
			Note(TEXT("所属 · ")+Places.Describe(M), M.bConflict ? FLinearColor::Yellow : Accent);
			if (!M.Place.IsValid() && Plan.bNeedsPlace)
				Note(TEXT("缺少工作场所，请将生成点放进所属店铺。"), FLinearColor::Yellow);
			else if (!M.Town.IsValid() && Plan.bNeedsTown)
				Note(TEXT("缺少所属城镇，请检查生成点和城镇边界。"), FLinearColor::Yellow);
		}
		const auto& Ids=Marker->BindingIds;
		const auto& Keys=Marker->BindingKeys;
		TArray<FTownObjectRecord> Snapshot;
		TMap<FGuid,const FTownObjectRecord*> ById;
		if (!Ids.IsEmpty())
		{
			Snapshot=UTownObjectCatalog::EditorSnapshot(*Marker->GetWorld());
			for (const auto& Row : Snapshot)
			{
				if (ById.Contains(Row.Id)) ById[Row.Id]=nullptr;
				else ById.Add(Row.Id,&Row);
			}
		}
		auto Resolve=[&](FGuid Id){return ById.FindRef(Id);};
		auto Valid=[&](const FUse& Use){
			const auto* Row=Resolve(Ids.FindRef(Use.Slot));
			return Row && Row->Tag.GetTagName()==Use.Filter.Type && !Row->bDisabled;
		};
		int32 Ready=0;
		for (const auto& Use : Plan.Uses) if (Valid(Use)) ++Ready;
		if (!Plan.Problem.IsEmpty()) Note(Plan.Problem,Warn);
		else if (Plan.Uses.IsEmpty()) Note(TEXT("当前 NPC 无需指定物件。"),Muted);
		else Note(FString::Printf(TEXT("已绑定 %d / %d    ·    仅影响此 Spawner"),Ready,Plan.Uses.Num()),Ready==Plan.Uses.Num()?Accent:Warn);

		for (const auto& Use : Plan.Uses)
		{
			const FName Key=Use.Slot;
			const bool bBound=Ids.Contains(Key);
			const auto* Entry=Resolve(Ids.FindRef(Key));
			const bool bInvalid=!Valid(Use);
			FString Label=bBound?(Entry?Entry->Label:TEXT("目标缺失或 ID 重复")):TEXT("必填 · 选择物件");
			Label.RemoveFromStart(TEXT("Town_"));
			if (bInvalid && bBound) Label=TEXT("需检查 · ")+Label;
			const FString Title=Key.ToString()+TEXT("   ·   ")+FString::Join(Use.Activities,TEXT(" / "))+TEXT("   ·   ")+Use.Filter.Type.ToString();
			const FString Tip=Title+TEXT("\n")+FString::Join(Use.Sources,TEXT("\n"));
			Body->AddSlot().AutoHeight().Padding(0,5,0,2)[SNew(STextBlock).Text(Text(Title)).ToolTipText(Text(Tip))
				.ColorAndOpacity(bInvalid?Warn:Accent).OverflowPolicy(ETextOverflowPolicy::Ellipsis)];
			Note(FString::Join(Use.Sources,TEXT("   /   ")),Muted);
			Body->AddSlot().AutoHeight()[SNew(SHorizontalBox)
				+SHorizontalBox::Slot().FillWidth(1)[SNew(SComboButton)
					.OnGetMenuContent(this,&SInstanceTargets::Open,Key)
					.ButtonContent()[SNew(STextBlock).Text(Text(Label)).ToolTipText(Text(Label+TEXT("\n")+Tip))
						.OverflowPolicy(ETextOverflowPolicy::Ellipsis)]]
				+SHorizontalBox::Slot().AutoWidth().Padding(4,0)[PropertyCustomizationHelpers::MakeInteractiveActorPicker(
					FOnGetAllowedClasses(),FOnShouldFilterActor::CreateLambda([Type=Use.Filter.Type](const AActor* Actor){
						auto* Target=Cast<ATownWorldObject>(Actor);
						return Target && !Type.IsNone() && Target->ObjectTag.GetTagName()==Type &&
							Target->InteractionKind()!=ETownInteractionKind::Disabled;
					}),FOnActorSelected::CreateLambda([Weak=SharedThis(this).ToWeakPtr(),Key](AActor* Actor){
						if (auto Self=Weak.Pin())
							if (auto* Target=Cast<ATownWorldObject>(Actor)) Self->Assign(Key,Target->InstanceId);
					}))]
				+SHorizontalBox::Slot().AutoWidth()[SNew(SButton)
					.Visibility(bBound?EVisibility::Visible:EVisibility::Collapsed)
					.Text(Text(TEXT("清除"))).OnClicked_Lambda([Weak=SharedThis(this).ToWeakPtr(),Key]{
						if (auto Self=Weak.Pin()) Self->Assign(Key,{});
						return FReply::Handled();
					})]];
		}
		TSet<FName> Extras;
		for (const auto& Pair : Ids) if (!Plan.Find(Pair.Key)) Extras.Add(Pair.Key);
		for (const auto& Pair : Keys) if (!Plan.Find(Pair.Key)) Extras.Add(Pair.Key);
		for (FName Key : Extras)
		{
			const auto* Row=Resolve(Ids.FindRef(Key));
			const FString Value=Keys.Contains(Key)?Keys[Key].ToString():Row?Row->Label:TEXT("目标缺失");
			const auto Type=FTownObjectQuery::RoleTag(Key);
			const bool bUnused=Type.IsValid() && Type.GetTagName()==Key && Plan.Problem.IsEmpty();
			Body->AddSlot().AutoHeight().Padding(0,5,0,0)[SNew(SHorizontalBox)
				+SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)[SNew(STextBlock).AutoWrapText(true)
					.ColorAndOpacity(bUnused?Warn:Muted)
					.Text(Text((bUnused?TEXT("当前未使用 · "):TEXT("自定义绑定 · "))+Key.ToString()+TEXT("  /  ")+Value))]
				+SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SButton).Text(Text(TEXT("移除")))
					.OnClicked_Lambda([Weak=SharedThis(this).ToWeakPtr(),Key]{
						if (auto Self=Weak.Pin()) Self->Assign(Key,{});
						return FReply::Handled();
					})]];
		}
	}
};
}

class FSpawnerDetails final : public IDetailCustomization
{
public:
	virtual void CustomizeDetails(IDetailLayoutBuilder& Builder) override
	{
		TArray<TWeakObjectPtr<UObject>> Selection;
		Builder.GetObjectsBeingCustomized(Selection);
		Builder.HideProperty(GET_MEMBER_NAME_CHECKED(ATownNPCSpawner,BindingKeys));
		Builder.HideProperty(GET_MEMBER_NAME_CHECKED(ATownNPCSpawner,BindingIds));
		if (Selection.Num()!=1) return;
		auto* Marker=Cast<ATownNPCSpawner>(Selection[0].Get());
		if (!Marker || !Marker->GetWorld() || Marker->GetWorld()->WorldType!=EWorldType::Editor) return;
		TownPlaceDetails::Customize(Builder,*Marker);
		TWeakPtr<IPropertyUtilities> Utilities=Builder.GetPropertyUtilities();
		auto& Category=Builder.EditCategory(TEXT("TownTargets"),Text(TEXT("交互目标")),ECategoryPriority::Important);
		Category.AddCustomRow(Text(TEXT("交互目标 实例绑定"))).WholeRowContent()[SNew(SInstanceTargets,Marker,Utilities)];
	}
};

void Start()
{
	auto& Editor=FModuleManager::LoadModuleChecked<FPropertyEditorModule>("PropertyEditor");
	TownPlaceDetails::Register(Editor);
	Editor.RegisterCustomClassLayout(ATownNPCSpawner::StaticClass()->GetFName(),
		FOnGetDetailCustomizationInstance::CreateLambda([]{return MakeShared<FSpawnerDetails>();}));
}
void Stop()
{
	if (auto* Editor=FModuleManager::GetModulePtr<FPropertyEditorModule>("PropertyEditor"))
	{
		TownPlaceDetails::Unregister(*Editor);
		Editor->UnregisterCustomClassLayout(ATownNPCSpawner::StaticClass()->GetFName());
	}
}
#if WITH_DEV_AUTOMATION_TESTS
namespace
{
bool ContainsText(const TSharedRef<SWidget>& Widget,const FString& Expected)
{
	if (Widget->GetType()=="STextBlock" && StaticCastSharedRef<STextBlock>(Widget)->GetText().ToString().Contains(Expected)) return true;
	auto* Children=Widget->GetChildren();
	for (int32 I=0;I<Children->Num();++I)
		if (ContainsText(Children->GetChildAt(I),Expected)) return true;
	return false;
}

class FPanelCheck final : public IAutomationLatentCommand
{
	FAutomationTestBase* Test;
	TWeakObjectPtr<ATownNPCSpawner> Probe;
	TSharedPtr<SWindow> Window;
	TSharedPtr<SInstanceTargets> Panel;
	int32 Frames=0;
public:
	explicit FPanelCheck(FAutomationTestBase* InTest) : Test(InTest) {}
	virtual bool Update() override
	{
		auto* World=GEditor->GetEditorWorldContext().World();
		if (!Panel)
		{
			FActorSpawnParameters Params;
			Params.ObjectFlags=RF_Transient;
			Probe=World->SpawnActor<ATownNPCSpawner>(Params);
			if (!Test->TestTrue(TEXT("Temporary spawner in editor"),Probe.IsValid())) return true;
			Probe->NPCId="100001";
			Probe->SetActorLocation(FVector(135,-1540,4));
			TWeakPtr<IPropertyUtilities> NoDetailsRefresh;
			Panel=SNew(SInstanceTargets,Probe.Get(),NoDetailsRefresh);
			Window=SNew(SWindow).Title(Text(TEXT("交互目标"))).ClientSize(FVector2D(476,260))
				[SNew(SBorder).Padding(10)[Panel.ToSharedRef()]];
			FSlateApplication::Get().AddWindow(Window.ToSharedRef());
			const FName Seat="HomeBed",Stand="Interact.BlacksmithStand";
			FPlan Beds;
			Beds.Add("HomeBed222",TownTags::Interact_Bed,TEXT("铁匠铺睡觉"),TEXT("00:00"));
			Beds.Add("HomeBed111",TownTags::Interact_Bed,TEXT("铁匠铺睡觉"),TEXT("21:00"));
			Test->TestTrue(TEXT("Same activity and type with distinct names require two Spawner fields"),
				Beds.Uses.Num()==2 && Beds.Find("HomeBed222") && Beds.Find("HomeBed111"));
			Beds.Add("HomeBed111",TownTags::Interact_Bed,TEXT("午休"),TEXT("12:00"));
			Test->TestTrue(TEXT("Only the matching Spawner key gains a second use"),
				Beds.Uses.Num()==2 && Beds.Find("HomeBed222") && Beds.Find("HomeBed222")->Sources.Num()==1 &&
				Beds.Find("HomeBed111") && Beds.Find("HomeBed111")->Sources.Num()==2);
			FPlan Plan;
			Plan.Read(*Probe);
			Test->TestTrue(TEXT("Two sleep periods need one slot, free seating omitted"),
				Plan.Uses.Num()==2 && Plan.Find(Seat) && Plan.Find(Seat)->Sources.Num()==2 && !Plan.Find("Interact.TavernSeat"));
			Test->TestTrue(TEXT("Spawner shows the studio binding names without hovering"),
				ContainsText(Panel.ToSharedRef(), TEXT("HomeBed")) && ContainsText(Panel.ToSharedRef(), TEXT("WorkForge")));
			const auto Seats=UTownObjectCatalog::EditorSnapshot(*World,"Interact.Bed");
			const auto Stands=UTownObjectCatalog::EditorSnapshot(*World,Stand);
			if (Test->TestTrue(TEXT("Showcase candidates"), Seats.Num()>=2 && !Stands.IsEmpty()))
			{
				Test->TestFalse(TEXT("Reject unrelated use"),Panel->Assign(Stand,Stands[0].Id));
				Test->TestFalse(TEXT("Reject unrelated instance"),Panel->Assign(Seat,Stands[0].Id));
				auto Label=[&](int32 Index){FString S=Seats[Index].Label; S.RemoveFromStart(TEXT("Town_")); return S;};
				Test->TestTrue(TEXT("Assign reflected without reselecting actor"), Panel->Assign(Seat,Seats[0].Id) &&
					ContainsText(Panel.ToSharedRef(),Label(0)));
				Test->TestTrue(TEXT("Replace updates same panel immediately"),Panel->Assign(Seat,Seats[1].Id) &&
					ContainsText(Panel.ToSharedRef(),Label(1)) && !ContainsText(Panel.ToSharedRef(),Label(0)));
				Test->TestTrue(TEXT("Clear updates same panel immediately"),Panel->Assign(Seat,{}) &&
					!ContainsText(Panel.ToSharedRef(),Label(1)) && !Probe->BindingIds.Contains(Seat));
				Probe->BindingIds.Add(Stand,Stands[0].Id);
				Panel->Rebuild();
				Test->TestTrue(TEXT("Legacy unused binding retained for inspection"),Probe->BindingIds.Contains(Stand) &&
					ContainsText(Panel.ToSharedRef(),TEXT("当前未使用")));
				Panel->Assign(Stand,{});
				for (const auto& Bed : Seats) if (Bed.Label.Contains(TEXT("铁匠铺"))) Panel->Assign(Seat,Bed.Id);
				const auto Forges=UTownObjectCatalog::EditorSnapshot(*World,"Interact.Forge");
				if (!Forges.IsEmpty()) Panel->Assign("WorkForge",Forges[0].Id);
				Test->TestTrue(TEXT("All requirements satisfied"),ContainsText(Panel.ToSharedRef(),TEXT("已绑定 2 / 2")));
			}
			return false;
		}
		if (++Frames<9) return false;
		if (Frames==9)
		{
			if (FParse::Param(FCommandLine::Get(),TEXT("StudioScreenshots")))
			{
				TArray<FColor> Pixels;
				FIntVector Size;
				if (FSlateApplication::Get().TakeScreenshot(Panel.ToSharedRef(),Pixels,Size))
				{
					for (auto& Pixel : Pixels) Pixel.A=255;
					TArray64<uint8> Bytes;
					FImageUtils::PNGCompressImageArray(Size.X,Size.Y,Pixels,Bytes);
					FFileHelper::SaveArrayToFile(Bytes,*(FPaths::ProjectLogDir()/TEXT("Town-SpawnerTargets.png")));
				}
			}
			Probe->NPCId="100002";
			FPropertyChangedEvent Change(FindFProperty<FProperty>(ATownNPCSpawner::StaticClass(),TEXT("NPCId")));
			Probe->PostEditChangeProperty(Change);
			return false;
		}
		if (Frames<14) return false;
		Test->TestTrue(TEXT("NPCId changes rebuild eligible uses"),ContainsText(Panel.ToSharedRef(),TEXT("回屋避险")) &&
			!ContainsText(Panel.ToSharedRef(),TEXT("Interact.Forge")));
		Window->RequestDestroyWindow();
		World->DestroyActor(Probe.Get(),false,false);
		return true;
	}
};
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownSpawnerDetailsTest,"EcoForge.Studio.SpawnerTargets",
	EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FTownSpawnerDetailsTest::RunTest(const FString&)
{
	if (AutomationCommon::GetAnyGameWorld()) return false;
	ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/EcoForge/Maps/L_EcoForge_Showcase")));
	ADD_LATENT_AUTOMATION_COMMAND(FPanelCheck(this));
	return true;
}
#endif

}
