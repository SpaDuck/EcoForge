#include "TownPlaceDetails.h"
#include "Town/TownArea.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Town/TownObjectCatalog.h"
#include "Town/TownTags.h"
#include "Editor.h"
#include "EditorLevelUtils.h"
#include "Engine/LevelStreaming.h"
#include "Misc/AutomationTest.h"
#include "Tests/AutomationEditorCommon.h"
#include "Tests/AutomationCommon.h"
#endif
#include "Town/TownNPCSpawner.h"
#include "Town/TownWorldObject.h"
#include "DetailLayoutBuilder.h"
#include "DetailWidgetRow.h"
#include "DetailCategoryBuilder.h"
#include "EngineUtils.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "IDetailCustomization.h"
#include "IPropertyUtilities.h"
#include "PropertyEditorModule.h"
#include "ScopedTransaction.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Text/STextBlock.h"

namespace TownPlaceDetails
{
namespace
{
FText Txt(const FString& S) { return FText::FromString(S); }
FTownEventBinding& Binding(AActor& Actor)
{
	if (auto* Marker = Cast<ATownNPCSpawner>(&Actor)) return Marker->EventBinding;
	return CastChecked<ATownWorldObject>(&Actor)->EventBinding;
}

FString Describe(const FTownPlaces& Places, AActor& Actor)
{
	if (auto* A = Cast<ATownArea>(&Actor))
	{
		if (!A->HasEvents()) return TEXT("未启用");
		const auto* Town = Places.Find(Places.ParentOf(*A));
		return (A->ParentTownId.IsValid() ? FString(TEXT("手动 · ")) : FString(TEXT("自动 · "))) +
			(Town && Town->HasEvents() ? Town->PlaceName : FString(TEXT("上级缺失或冲突")));
	}
	const auto& B = Binding(Actor);
	if (B.Mode == ETownEventMode::None) return TEXT("不参与事件");
	const auto M = Places.Resolve(Actor.GetActorLocation(),B);
	const auto* Root = Places.Find(M.Town);
	const auto* Venue = Places.Find(M.Place);
	const FString Prefix = B.Mode==ETownEventMode::Manual ? TEXT("手动 · ") : TEXT("自动 · ");
	if (M.bConflict || !Root || !Root->HasEvents())
		return Prefix + (M.bConflict ? Places.Describe(M) : FString(TEXT("未匹配启用的小镇")));
	return Prefix + (Venue && Venue->HasEvents() ? Places.Describe(M) : Root->PlaceName);
}

FString Preview(const FTownPlaces& Places, ATownArea& Area)
{
	if (!Area.HasEvents()) return TEXT("仅用于空间判断");
	if (Places.Find(Area.PlaceId)!=&Area) return TEXT("PlaceID 缺失或重复");
	if (Area.IsShop())
	{
		auto* Root = Places.Find(Places.ParentOf(Area));
		if (!Root || !Root->HasEvents()) return TEXT("上级小镇缺失、未启用或归属冲突");
	}
	int32 NPCs=0, Objects=0, Children=0, Conflicts=0;
	auto Count = [&](AActor& Actor, int32& Total)
	{
		const auto& B = Binding(Actor);
		if (B.Mode==ETownEventMode::None) return;
		const auto M = Places.Resolve(Actor.GetActorLocation(),B);
		if (M.bConflict)
		{
			if (Area.Contains(Actor.GetActorLocation()) || B.PlaceId==Area.PlaceId) ++Conflicts;
			return;
		}
		const auto* Shop = Places.Find(M.Place);
		if ((Shop && Shop->HasEvents() ? M.Place : M.Town) == Area.PlaceId) ++Total;
	};
	for (TActorIterator<ATownNPCSpawner> It(Area.GetWorld());It;++It) Count(**It,NPCs);
	for (TActorIterator<ATownWorldObject> It(Area.GetWorld());It;++It) Count(**It,Objects);
	for (const auto& Ref : Places.Areas)
		if (Ref.IsValid() && Ref->IsShop() && Ref->HasEvents() && Places.ParentOf(*Ref.Get())==Area.PlaceId) ++Children;
	return FString::Printf(TEXT("已加载 · 直属 NPC %d   交互物 %d   子场所 %d   冲突 %d"),NPCs,Objects,Children,Conflicts);
}

class FDetails final : public IDetailCustomization
{
public:
	void CustomizeDetails(IDetailLayoutBuilder& Builder) override
	{
		TArray<TWeakObjectPtr<UObject>> Selection;
		Builder.GetObjectsBeingCustomized(Selection);
		if (Selection.Num()!=1) return;
		auto* Actor = Cast<AActor>(Selection[0].Get());
		if (Actor && Actor->GetWorld() && Actor->GetWorld()->WorldType==EWorldType::Editor) Customize(Builder,*Actor);
	}
};
}

void Customize(IDetailLayoutBuilder& Builder,AActor& Actor)
{
	const TWeakObjectPtr<AActor> Weak(&Actor);
	const TWeakPtr<IPropertyUtilities> Utils = Builder.GetPropertyUtilities();
	FTownPlaces Places;
	Places.Collect(*Actor.GetWorld());
	auto* Area = Cast<ATownArea>(&Actor);
	const FName Prop = Area ? FName("ParentTownId") : FName("EventBinding");
	Builder.HideProperty(Prop);
	auto& Group = Builder.EditCategory("TownEventBox",Txt(TEXT("场所事件")),ECategoryPriority::Important);
	if (Area)
	{
		auto Enabled = Builder.GetProperty(GET_MEMBER_NAME_CHECKED(ATownArea,bEnableEvents));
		Group.AddProperty(Enabled);
		Enabled->SetOnPropertyValueChanged(FSimpleDelegate::CreateLambda([Utils]{
			if (auto U=Utils.Pin()) U->RequestForceRefresh();
		}));
		Group.AddCustomRow(Txt(TEXT("直属 归属冲突"))).WholeRowContent()
			[SNew(STextBlock).Text(Txt(Preview(Places,*Area))).AutoWrapText(true)];
	}
	if (!Area || (Area->IsShop() && Area->HasEvents()))
	{
		const FText Caption = Txt(Area ? TEXT("上级小镇") : TEXT("直接管理者"));
		Group.AddCustomRow(Caption).NameContent()[SNew(STextBlock).Text(Caption)]
		.ValueContent().MinDesiredWidth(245)
		[
			SNew(SComboButton)
			.ButtonContent()[SNew(STextBlock).Text(Txt(Describe(Places,Actor))).AutoWrapText(true)]
			.OnGetMenuContent_Lambda([Weak,Utils,Prop]()
			{
				FMenuBuilder Menu(true,nullptr);
				if (!Weak.IsValid()) return Menu.MakeWidget();
				const bool bParent = Weak->IsA<ATownArea>();
				auto Option = [&](FString Label, ETownEventMode Mode, FGuid Id)
				{
					Menu.AddMenuEntry(Txt(Label),Txt(Id.IsValid()?Id.ToString():Label),FSlateIcon(),
						FUIAction(FExecuteAction::CreateLambda([Weak,Utils,Prop,Mode,Id]{
							if (!Weak.IsValid()) return;
							const FScopedTransaction Transaction(Txt(TEXT("修改场所事件归属")));
							Weak->Modify();
							auto* Field = FindFProperty<FProperty>(Weak->GetClass(),Prop);
							Weak->PreEditChange(Field);
							if (auto* A=Cast<ATownArea>(Weak.Get())) A->ParentTownId=Id;
							else
							{
								auto& B=Binding(*Weak.Get());
								B.Mode=Mode;
								B.PlaceId=Id;
							}
							FPropertyChangedEvent Change(Field);
							Weak->PostEditChangeProperty(Change);
							if (auto U=Utils.Pin()) U->RequestForceRefresh();
						})));
				};
				Option(TEXT("自动匹配"),ETownEventMode::Automatic,{});
				if (!bParent) Option(TEXT("不参与事件"),ETownEventMode::None,{});
				FTownPlaces Live;
				Live.Collect(*Weak->GetWorld());
				Menu.BeginSection("Manual",Txt(TEXT("手动指定 · 已加载的场所")));
				for (const auto& Ref : Live.Areas)
				{
					if (!Ref.IsValid() || !Ref->HasEvents() || (bParent && !Ref->IsTown())) continue;
					const auto* Parent = Live.Find(Live.ParentOf(*Ref.Get()));
					if (Ref->IsShop() && (!Parent || !Parent->HasEvents())) continue;
					const FString Name = (Parent ? Parent->PlaceName + TEXT(" › ") : FString()) + Ref->PlaceName;
					Option(Name + TEXT("  ·  ") + Ref->PlaceId.ToString().Left(6),ETownEventMode::Manual,Ref->PlaceId);
				}
				Menu.EndSection();
				return Menu.MakeWidget();
			})
		];
	}
	Group.AddCustomRow(Txt(TEXT("刷新归属预览"))).ValueContent()
		[SNew(SButton).Text(Txt(TEXT("刷新归属预览"))).OnClicked_Lambda([Utils]{
			if (auto U=Utils.Pin()) U->RequestForceRefresh();
			return FReply::Handled();
		})];
}

void Register(FPropertyEditorModule& Editor)
{
	for (auto* Class : {ATownArea::StaticClass(),ATownWorldObject::StaticClass()})
		Editor.RegisterCustomClassLayout(Class->GetFName(),FOnGetDetailCustomizationInstance::CreateLambda([]{return MakeShared<FDetails>();}));
}

void Unregister(FPropertyEditorModule& Editor)
{
	for (auto* Class : {ATownArea::StaticClass(),ATownWorldObject::StaticClass()})
		Editor.UnregisterCustomClassLayout(Class->GetFName());
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownPlaceEditorTest,"EcoForge.Studio.PlaceOwnership",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTownPlaceEditorTest::RunTest(const FString&)
{
	if (AutomationCommon::GetAnyGameWorld()) return false;
	ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/EcoForge/Maps/L_EcoForge_Twinford")));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this](){
		auto* World = GEditor->GetEditorWorldContext().World();
		if (!TestNotNull(TEXT("Editor world"),World)) return true;
		FTownPlaces Places;
		Places.Collect(*World);
		ULevel* RemoteLD = nullptr;
		TSet<ULevel*> Districts;
		int32 Taverns=0;
		TSet<FGuid> Towns, Leaders, Raiders;
		for (TActorIterator<ATownArea> It(World); It; ++It)
		{
			if (!It->HasEvents()) continue;
			if (It->IsTown()) Towns.Add(It->PlaceId);
			Districts.Add(It->GetLevel());
			if (It->GetActorLocation().X < -15000) RemoteLD = It->GetLevel();
			const auto Summary = Preview(Places,**It);
			TestTrue(TEXT("No conflicts in direct membership preview"),Summary.EndsWith(TEXT("冲突 0")));
			if (It->AreaTags.HasTagExact(FGameplayTag::RequestGameplayTag("Area.Town.Tavern")))
			{
				++Taverns;
				TestTrue(TEXT("Only one manager per tavern"),Summary.Contains(TEXT("直属 NPC 1 ")));
			}
		}
		// Additional manual spawners (e.g. the scout) also need valid membership.
		// Check the two original camp roles per town, independently of those additions.
		for (TActorIterator<ATownNPCSpawner> It(World); It; ++It)
		{
			const bool bLeader=It->NPCId=="100007", bRaider=It->NPCId=="100008";
			const bool bManual=It->EventBinding.Mode==ETownEventMode::Manual;
			if (bLeader || bRaider) TestTrue(TEXT("Camp uses manual membership"),bManual);
			if (!bManual) continue;
			const auto Member=Places.Resolve(It->GetActorLocation(),It->EventBinding);
			const auto* Root=Places.Find(Member.Town);
			TestTrue(TEXT("Manual preview resolves a live town"), !Member.bConflict && Root && Towns.Contains(Member.Town) &&
				Describe(Places,**It).Equals(TEXT("手动 · ")+Root->PlaceName));
			if (bLeader || bRaider)
			{
				auto& RoleTowns=bLeader ? Leaders : Raiders;
				TestFalse(TEXT("No duplicate camp role within one town"), RoleTowns.Contains(Member.Town));
				RoleTowns.Add(Member.Town);
			}
		}
		TestEqual(TEXT("Taverns"),Taverns,4);
		TestEqual(TEXT("Event towns"),Towns.Num(),3);
		TestTrue(TEXT("Every camp has its leader and raider"),Towns.Difference(Leaders).IsEmpty() && Towns.Difference(Raiders).IsEmpty());
		if (!TestNotNull(TEXT("Frost LD"),RemoteLD) || RemoteLD==World->PersistentLevel) return true;
		TestEqual(TEXT("Three independent LD maps"),Districts.Num(),3);
		const auto* Parent=UTownObjectCatalog::LoadFor(*World);
		TestTrue(TEXT("No child rows in the persistent level"),!Parent || (Parent->Records.IsEmpty() && Parent->Areas.IsEmpty()));
		const auto Saved=UTownObjectCatalog::Assemble(*World);
		const auto Full=UTownObjectCatalog::EditorSnapshot(*World);
		TestEqual(TEXT("Saved LD boundaries"),Saved.Layout.Areas.Num(),23);
		TestEqual(TEXT("All LD records"),Full.Num(),94);
		TestTrue(TEXT("All authored IDs unique"),Saved.Conflicts.IsEmpty());
		auto Compare=[&](const TArray<FTownObjectRecord>& Rows)
		{
			if (!TestEqual(TEXT("Assembled record count"),Rows.Num(),Full.Num())) return;
			for (int32 I=0;I<Full.Num();++I)
			{
				const auto& A=Full[I];
				const auto& B=Rows[I];
				TestTrue(A.Label+TEXT(" · positions, bindings and membership"),A.Id==B.Id && A.Level==B.Level &&
					A.Location.Equals(B.Location,.01) && A.Stand.Equals(B.Stand,.01) &&
					A.EventBinding.Mode==B.EventBinding.Mode && A.EventBinding.PlaceId==B.EventBinding.PlaceId &&
					A.Membership.Town.IsValid() && A.Membership.Town==B.Membership.Town &&
					A.Membership.Place==B.Membership.Place && !B.Membership.bConflict);
			}
		};
		Compare(Saved.Records);
		const FName RemoteMap=RemoteLD->GetOutermost()->GetFName();
		auto* Catalog=UTownObjectCatalog::LoadLevel(RemoteMap);
		if (!TestNotNull(TEXT("Independent remote LD asset"),Catalog)) return true;
		TestEqual(TEXT("Remote LD only owns local records"),Catalog->Records.Num(),28);
		TestEqual(TEXT("Remote LD only owns local areas"),Catalog->Areas.Num(),7);
		TestFalse(TEXT("Map revision was recorded"),Catalog->SourceStamp.IsEmpty());
		// Simulate the same authored slice placed by a different parent. No level transform
		// is baked into the child and no actual actor is moved.
		for (auto* Stream : World->GetStreamingLevels())
		{
			if (!Stream || Stream->GetLoadedLevel()!=RemoteLD) continue;
			const FTransform Placement(FRotator(0,90,0),FVector(200000,300000,10));
			TGuardValue<FTransform> Guard(Stream->LevelTransform,Placement);
			const auto Other=UTownObjectCatalog::Assemble(*World);
			if (Other.Records.Num()!=Saved.Records.Num()) { AddError(TEXT("Missing placed records")); break; }
			for (int32 I=0;I<Other.Records.Num();++I)
			{
				const auto& A=Saved.Records[I];
				const auto& B=Other.Records[I];
				const auto Stand=A.Level==RemoteMap ? Placement.TransformPosition(A.Stand) : A.Stand;
				TestTrue(TEXT("Placement affects positions and bounds exactly once"),Stand.Equals(B.Stand,.01) &&
					A.Id==B.Id && A.Membership.Direct()==B.Membership.Direct());
			}
			break;
		}
		UEditorLevelUtils::SetLevelVisibility(RemoteLD,false,false,ELevelVisibilityDirtyMode::DontModify);
		TSet<FGuid> Loaded;
		const auto Partial=UTownObjectCatalog::EditorSnapshot(*World,NAME_None,&Loaded);
		{
			TGuardValue<FString> Guard(Catalog->SourceStamp,FString(TEXT("stale")));
			AddExpectedError(TEXT("与索引版本不一致"),EAutomationExpectedErrorFlags::Contains,1);
			TestEqual(TEXT("Stale hidden slice is rejected"),UTownObjectCatalog::EditorSnapshot(*World).Num(),66);
		}
		UEditorLevelUtils::SetLevelVisibility(RemoteLD,true,false,ELevelVisibilityDirtyMode::DontModify);
		TestEqual(TEXT("Hidden remote objects are offline"),Loaded.Num(),66);
		Compare(Partial);
		// Change only the editor view. The disk-only path must remain unchanged.
		for (TActorIterator<ATownWorldObject> It(World);It;++It)
		{
			if (It->GetLevel()!=RemoteLD) continue;
			const auto Tag=It->ObjectTag;
			It->ObjectTag={};
			const auto Overlay=UTownObjectCatalog::EditorSnapshot(*World);
			It->ObjectTag=Tag;
			TestEqual(TEXT("Unsaved removal replaces rather than appends a slice"),Overlay.Num(),Full.Num()-1);
			TestEqual(TEXT("Saved rows still read independently"),UTownObjectCatalog::Assemble(*World).Records.Num(),94);
			break;
		}
		return true;
	}));
	return true;
}
#endif
}
