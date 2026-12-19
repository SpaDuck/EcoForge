#include "TownObjectPicker.h"
#include "Town/TownObjectCatalog.h"
#include "Misc/PackageName.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Input/SSearchBox.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Views/SListView.h"
#include "Widgets/Input/SButton.h"
#include "Framework/Application/SlateApplication.h"
#include "Editor.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Tests/AutomationEditorCommon.h"
#include "Tests/AutomationCommon.h"
#include "ImageUtils.h"
#endif

namespace TownObjectPicker
{
struct FChoice
{
	FGuid Id;
	FString Label,Owner,Place,Search;
	double DistanceSq=0;
	bool bLoaded=false,bOwn=false,bCurrent=false;
};
using FItem=TSharedPtr<FChoice>;

class SChoices : public SCompoundWidget
{
	TArray<FItem> All,Filtered;
	TSharedPtr<SListView<FItem>> List;
	FString Input;
	bool bOnlyMine=false,bOnlyLive=false;
	TFunction<void(FGuid)> Choose;

	void ApplyFilter()
	{
		TArray<FString> Tokens;
		Input.ParseIntoArrayWS(Tokens);
		Filtered.Reset();
		for (const auto& Item : All)
		{
			if ((bOnlyMine && !Item->bOwn) || (bOnlyLive && !Item->bLoaded)) continue;
			if (!Tokens.ContainsByPredicate([&](const FString& Word){return !Item->Search.Contains(Word);}))
				Filtered.Add(Item);
		}
		if (List)
		{
			List->RequestListRefresh();
			List->ScrollToTop();
		}
	}

	TSharedRef<ITableRow> MakeRow(FItem Item,const TSharedRef<STableViewBase>& Parent)
	{
		const auto Accent=FLinearColor(.48f,.88f,.9f);
		const auto Quiet=FLinearColor(.54f,.58f,.63f);
		return SNew(STableRow<FItem>,Parent)[SNew(SButton)
			.ToolTipText(FText::FromString(Item->Search))
			.ContentPadding(FMargin(9,5))
			.OnClicked_Lambda([Fn=Choose,Id=Item->Id]{
				FSlateApplication::Get().DismissAllMenus();
				Fn(Id);
				return FReply::Handled();
			})
			[SNew(SHorizontalBox)
				+SHorizontalBox::Slot().FillWidth(1)[SNew(SVerticalBox)
					+SVerticalBox::Slot().AutoHeight()[SNew(STextBlock).Text(FText::FromString(Item->Label))
						.Font(FCoreStyle::GetDefaultFontStyle("Bold",10)).OverflowPolicy(ETextOverflowPolicy::Ellipsis)
						.ColorAndOpacity(Item->bCurrent?Accent:FLinearColor::White)]
					+SVerticalBox::Slot().AutoHeight().Padding(0,2,0,0)[SNew(STextBlock).Text(FText::FromString(Item->Place))
						.OverflowPolicy(ETextOverflowPolicy::Ellipsis).ColorAndOpacity(Quiet)]
				]
				+SHorizontalBox::Slot().FillWidth(.64f).Padding(10,0).VAlign(VAlign_Center)[SNew(STextBlock)
					.Text(FText::FromString(Item->Owner)).OverflowPolicy(ETextOverflowPolicy::Ellipsis)
					.ColorAndOpacity(Item->bOwn?Accent:FLinearColor::White)]
				+SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(STextBlock)
					.Text(FText::FromString(Item->bLoaded?TEXT("已加载"):TEXT("未加载")))
					.ColorAndOpacity(Item->bLoaded?FLinearColor(.53f,.84f,.64f):Quiet)]
			]];
	}
public:
	void Search(const FText& Value) { Input=Value.ToString().TrimStartAndEnd(); ApplyFilter(); }
	const TArray<FItem>& Matches() const { return Filtered; }
	SLATE_BEGIN_ARGS(SChoices) {}
	SLATE_END_ARGS()
	void Construct(const FArguments&,UWorld* World,FFilter Filter,TFunction<void(FGuid)> Select)
	{
		Choose=MoveTemp(Select);
		TSet<FGuid> Live;
		if (!Filter.Type.IsNone())
		{
			const auto Snapshot=UTownObjectCatalog::Assemble(*World,true,Filter.Type,&Live);
			const auto& Rows=Snapshot.Records;
			const auto& Places=Snapshot.Layout;
			TSet<FGuid> Seen,Duplicate;
			for (const auto& Row : Rows)
			{
				if (Seen.Contains(Row.Id)) Duplicate.Add(Row.Id);
				Seen.Add(Row.Id);
			}
			for (const auto& Row : Rows)
			{
				if (!Filter.Allows(Row.Owner.GetTagName(),Row.bDisabled) || !Row.Id.IsValid() || Duplicate.Contains(Row.Id)) continue;
				auto Item=MakeShared<FChoice>();
				Item->Id=Row.Id;
				Item->bLoaded=Live.Contains(Row.Id);
				Item->bOwn=!Filter.Owner.IsNone() && Row.Owner.GetTagName()==Filter.Owner;
				Item->bCurrent=Row.Id==Filter.Current;
				Item->Label=Row.Label;
				Item->Label.RemoveFromStart(TEXT("Town_"));
				if (Item->bCurrent) Item->Label=TEXT("当前  ·  ")+Item->Label;
				Item->Owner=Row.Owner.IsValid()?Row.Owner.ToString():TEXT("公共");
				const FString Level=Row.Level.ToString();
				Item->Place=FPackageName::GetShortName(Level)+TEXT("  ·  ")+Row.Id.ToString().Left(8);
				if (!Places.Areas.IsEmpty()) Item->Place=Places.Describe(Row.Membership)+TEXT("  ·  ")+Item->Place;
				if (Filter.Origin.IsSet())
				{
					Item->DistanceSq=FVector::DistSquared(Filter.Origin.GetValue(),Row.Stand);
					Item->Place=FString::Printf(TEXT("%.1f 米  ·  "),FMath::Sqrt(Item->DistanceSq)/100.)+Item->Place;
				}
				Item->Search=Item->Place+TEXT("  ")+Row.Label+TEXT("  ")+Row.Tag.ToString()+TEXT("  ")+Item->Owner+TEXT("\n")+Level+
					TEXT("  ")+FString::JoinBy(Row.Layers,TEXT(" "),[](FName Name){return Name.ToString();})+
					TEXT("\n")+Row.Stand.ToCompactString()+TEXT("\n")+Row.Id.ToString();
				All.Add(MoveTemp(Item));
			}
		}
		All.Sort([](const FItem& A,const FItem& B){
			if (A->bCurrent!=B->bCurrent) return A->bCurrent;
			if (A->bOwn!=B->bOwn) return A->bOwn;
			if (A->DistanceSq!=B->DistanceSq) return A->DistanceSq<B->DistanceSq;
			return A->Label!=B->Label ? A->Label<B->Label : A->Id<B->Id;
		});
		ApplyFilter();
		ChildSlot[SNew(SBox).WidthOverride(550.f).HeightOverride(386.f)
			[SNew(SVerticalBox)
				+SVerticalBox::Slot().AutoHeight().Padding(9,7,9,3)[SNew(SHorizontalBox)
					+SHorizontalBox::Slot().FillWidth(1)[SNew(STextBlock).Text(FText::FromString(Filter.Type.ToString()+
						(Filter.bOwnOnly ? TEXT("   /   ")+Filter.Owner.ToString() : FString())))
						.ColorAndOpacity(FLinearColor(.48f,.88f,.9f)).Font(FCoreStyle::GetDefaultFontStyle("Bold",11))]
					+SHorizontalBox::Slot().AutoWidth()[SNew(STextBlock).Text_Lambda([this]{
						return FText::FromString(FString::Printf(TEXT("%d / %d 项"),Filtered.Num(),All.Num()));
					})]]
				+SVerticalBox::Slot().AutoHeight().Padding(7,4)[SNew(SSearchBox)
					.HintText(FText::FromString(TEXT("搜索名称、归属、关卡、数据层或 ID，空格组合关键词")))
					.OnTextChanged(this,&SChoices::Search)]
				+SVerticalBox::Slot().AutoHeight().Padding(9,2,9,7)[SNew(SHorizontalBox)
					+SHorizontalBox::Slot().AutoWidth()[SNew(SCheckBox).OnCheckStateChanged_Lambda([this](ECheckBoxState V){
						bOnlyLive=V==ECheckBoxState::Checked; ApplyFilter(); })[SNew(STextBlock).Text(FText::FromString(TEXT("仅已加载")))]]
					+SHorizontalBox::Slot().AutoWidth().Padding(14,0)[SNew(SCheckBox)
						.Visibility(Filter.bOwnOnly || Filter.Owner.IsNone()?EVisibility::Collapsed:EVisibility::Visible)
						.OnCheckStateChanged_Lambda([this](ECheckBoxState V){ bOnlyMine=V==ECheckBoxState::Checked; ApplyFilter(); })
						[SNew(STextBlock).Text(FText::FromString(TEXT("仅同归属")))]]
					+SHorizontalBox::Slot().FillWidth(1).HAlign(HAlign_Right)[SNew(STextBlock)
						.Text(FText::FromString(Filter.Origin.IsSet()?TEXT("当前优先 · 同归属优先 · 按直线距离"):TEXT("当前优先 · 同归属优先 · 按名称")))]]
				+SVerticalBox::Slot().AutoHeight().Padding(10,6)[SNew(STextBlock)
					.Visibility_Lambda([this]{return Filtered.IsEmpty()?EVisibility::Visible:EVisibility::Collapsed;})
					.Text(FText::FromString(Filter.bOwnOnly && Filter.Owner.IsNone() ? TEXT("请先给 NPC 设置归属。") : TEXT("没有符合条件的物件，请检查类型、归属和筛选条件。")))]
				+SVerticalBox::Slot().FillHeight(1.f)[SAssignNew(List,SListView<FItem>).ListItemsSource(&Filtered)
					.SelectionMode(ESelectionMode::None).OnGenerateRow(this,&SChoices::MakeRow)]
			]];
	}
};

TSharedRef<SWidget> Menu(UWorld& World,const FFilter& Filter,TFunction<void(FGuid)> OnSelect)
{
	return SNew(SChoices,&World,Filter,OnSelect);
}

#if WITH_DEV_AUTOMATION_TESTS
class FPickerPreview final : public IAutomationLatentCommand
{
	TSharedPtr<SWindow> Window;
	TSharedPtr<SChoices> Picker;
	FAutomationTestBase* Test;
	int32 Frames=0;
public:
	explicit FPickerPreview(FAutomationTestBase* InTest) : Test(InTest) {}
	virtual bool Update() override
	{
		if (!Window)
		{
			auto* World=GEditor->GetEditorWorldContext().World();
			TFunction<void(FGuid)> NoChange=[](FGuid){};
			FFilter Filter;
			Filter.Type="Interact.Bed";
			Filter.Owner="Owner.Blacksmith";
			Filter.Origin=FVector(135,-1540,4);
			Picker=SNew(SChoices,World,Filter,NoChange);
			Test->TestEqual(TEXT("Only indexed beds"),Picker->Matches().Num(),6);
			Picker->Search(FText::FromString(TEXT("Owner.Blacksmith")));
			Test->TestTrue(TEXT("Search by ownership yields the smith bed"),Picker->Matches().Num()==1 &&
				Picker->Matches()[0]->bOwn && Picker->Matches()[0]->Id.IsValid());
			Picker->Search(FText::FromString(TEXT("铁匠  Blacksmith")));
			Test->TestEqual(TEXT("Combined query"),Picker->Matches().Num(),1);
			Picker->Search(FText::GetEmpty());
			Test->TestTrue(TEXT("Owner ranked first"),!Picker->Matches().IsEmpty() && Picker->Matches()[0]->bOwn);
			Filter.bOwnOnly=true;
			auto Restricted=SNew(SChoices,World,Filter,NoChange);
			Test->TestEqual(TEXT("Restrict to own bed"),Restricted->Matches().Num(),1);
			Filter.Owner=NAME_None;
			auto NoOwner=SNew(SChoices,World,Filter,NoChange);
			Test->TestTrue(TEXT("Missing owner cannot broaden to every bed"),NoOwner->Matches().IsEmpty());
			if (!FParse::Param(FCommandLine::Get(),TEXT("StudioScreenshots"))) return true;
			Window=SNew(SWindow).Title(FText::FromString(TEXT("交互目标"))).ClientSize(FVector2D(550,386))[Picker.ToSharedRef()];
			FSlateApplication::Get().AddWindow(Window.ToSharedRef());
			return false;
		}
		if (++Frames<10) return false;
		TArray<FColor> Pixels;
		FIntVector Size;
		if (FSlateApplication::Get().TakeScreenshot(Picker.ToSharedRef(),Pixels,Size))
		{
			for (auto& Pixel : Pixels) Pixel.A=255;
			TArray64<uint8> Bytes;
			FImageUtils::PNGCompressImageArray(Size.X,Size.Y,Pixels,Bytes);
			FFileHelper::SaveArrayToFile(Bytes,*(FPaths::ProjectLogDir()/TEXT("Town-ObjectPicker.png")));
		}
		Window->RequestDestroyWindow();
		return true;
	}
};
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownPickerTest,"EcoForge.Studio.ObjectPicker",
	EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FTownPickerTest::RunTest(const FString&)
{
	if (AutomationCommon::GetAnyGameWorld()) return false;
	ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/EcoForge/Maps/L_EcoForge_Showcase")));
	ADD_LATENT_AUTOMATION_COMMAND(FPickerPreview(this));
	return true;
}
#endif

}
