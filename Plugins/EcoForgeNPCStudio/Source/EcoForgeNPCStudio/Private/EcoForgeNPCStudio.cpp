#include "CoreMinimal.h"
#include "Editor.h"
#include "Widgets/Input/SNumericEntryBox.h"
#include "AssetThumbnail.h"
#include "NPCVisualCatalog.h"
#include "TownDefinitions.h"
#include "TownCatalogBuilder.h"
#include "TownObjectPicker.h"
#include "TownViewport.h"
#include "AbilityStudio.h"
#include "BehaviorPreview.h"
#include "StudioReview.h"
#include "StudioDialogue.h"
#include "TownScopeOptions.h"
#include "Town/TownWorldObject.h"
#include "Town/TownProgram.h"
#include "Town/TownObjectCatalog.h"
#include "EngineUtils.h"
#include "Engine/SkeletalMesh.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Misc/ObjectThumbnail.h"
#include "ObjectTools.h"
#include "ThumbnailRendering/ThumbnailManager.h"
#include "Widgets/Colors/SColorBlock.h"
#include "Widgets/Colors/SColorPicker.h"
#include "Widgets/Layout/SUniformGridPanel.h"
#include "Widgets/Layout/SWrapBox.h"
#include "UObject/Package.h"
#include "IPythonScriptPlugin.h"
#include "Json.h"
#include "Misc/FileHelper.h"
#include "Misc/MessageDialog.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Framework/Docking/TabManager.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "WorkspaceMenuStructure.h"
#include "WorkspaceMenuStructureModule.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "StudioPrompt.h"
#include "Widgets/Input/SSearchBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSplitter.h"
#include "Widgets/SOverlay.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

namespace NPCStudio
{
using Obj = TSharedPtr<FJsonObject>;
using Values = TArray<TSharedPtr<FJsonValue>>;
using Widget = TSharedRef<SWidget>;
static const FName TabId(TEXT("EcoForgeNPCStudio"));
static FText Txt(const FString& S) { return FText::FromString(S); }
static FString Str(const Obj& O, const TCHAR* K) { return O->GetStringField(K); }
static FString Encode(const Obj& O)
{
	FString S;
	FJsonSerializer::Serialize(O.ToSharedRef(), TJsonWriterFactory<>::Create(&S));
	return S;
}
static Obj Decode(const FString& S)
{
	Obj O;
	FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(S), O);
	return O;
}
static bool OncePerSlot(const Obj& Block)
{
	bool bOnce=false;
	return Block->TryGetBoolField(TEXT("oncePerSlot"),bOnce) && bOnce;
}
static bool StartsNext(const Obj& Block)
{
	bool bNext=false;
	return OncePerSlot(Block) && Block->TryGetBoolField(TEXT("startNextOnSuccess"),bNext) && bNext;
}
static void SetSingle(const Obj& Block,bool On)
{
	Block->SetBoolField(TEXT("oncePerSlot"),On);
	if (!On) Block->RemoveField(TEXT("startNextOnSuccess"));
}
static TArray<Obj> ScheduleChoices(const Obj& Block)
{
	TArray<Obj> Items{Block};
	const Values* Extra=nullptr;
	if (Block->TryGetArrayField(TEXT("alternatives"),Extra))
		for (const auto& V:*Extra) Items.Add(V->AsObject());
	return Items;
}

// Keep editor copy separate from the gameplay tags carried in drafts and DataTables.
struct FAbilityText
{
	FString Name;
	FString Summary;
	FString Steps;
	FString PersonLabel = {};
};

static FAbilityText DescribeAbility(const FString& Tag, const FNPCAbilityDefinitionRow* Definition)
{
	static const TMap<FString, FAbilityText> Known = {
		{TEXT("Ability.Move"), {TEXT("定点移动"), TEXT("走到一个目标点后停留，不使用交互物。"), {}}},
		{TEXT("Ability.Interact"), {TEXT("使用交互物"), TEXT("走到物件旁，按交互类型执行睡觉、打铁或入座等动作。"), {}}},
		{TEXT("Ability.Wait"), {TEXT("到点等待"), TEXT("到达指定位置后待命，不占用工位。"), {}}},
		{TEXT("Ability.Patrol"), {TEXT("多点巡逻"), TEXT("在同类点位间轮流移动并短暂停留，适合巡逻或散步。"), {}}},
		{TEXT("Ability.Combat"), {TEXT("战斗"), TEXT("接近并攻击符合敌我和本轮攻城规则的目标。"), {}}},
		{TEXT("Ability.ServeCustomer"), {TEXT("招待顾客"), TEXT("走向等候服务的顾客，完成服务并回应。"), {}}},
		{TEXT("Ability.DoorControl"), {TEXT("开关门"), TEXT("走到门边操作。日程默认关门，开门反应才开门。"), {}}},
		{TEXT("Ability.Disguise"), {TEXT("阵营伪装"), TEXT("让指定阵营视自己为友方，保留真实阵营。"), {}}},
		{TEXT("Ability.GoHomeAndSleep"), {TEXT("回家睡觉"), {}, {}}}
	};
	FAbilityText Result = Known.FindRef(Tag);
	if (Definition)
	{
		const FString Title=Definition->DisplayName.TrimStartAndEnd();
		const FString Notes=Definition->Description.TrimStartAndEnd();
		if (!Title.IsEmpty()) Result.Name=Title;
		if (!Notes.IsEmpty()) Result.Summary=Notes;
	}
	if (Definition && !Definition->Steps.IsEmpty())
	{
		// Read the live DT, including abilities just published while this panel was open.
		if (!FTownProgram::NeedsObject(Definition->Steps))
		{
			Result.PersonLabel=TEXT("能力自行处理目标");
			for (const auto& Step : Definition->Steps)
				if (Step.Op=="FindNPC" || Step.Op=="FindLocalNPC" || Step.Op=="FindVisibleNPC")
				{
					Result.PersonLabel=Step.Arg.IsEmpty()?FString(TEXT("能力查找最近的其他 NPC")):TEXT("能力查找 NPC · ")+Step.Arg;
					break;
				}
		}
		TArray<FString> Steps, Preview;
		for (const auto& Step : Definition->Steps)
		{
			FString Action = AbilityStudio::Hint(Step.Op);
			if (Step.Op == "GetBinding") Action = TEXT("取目标 ") + Step.Arg;
			else if (Step.Op == "FindNPC") Action = Step.Arg.IsEmpty()?FString(TEXT("查找最近的 NPC")):TEXT("查找 NPC ")+Step.Arg;
			else if (Step.Op == "AttackOnce") Action = TEXT("攻击一次（仅表现）");
			else if (Step.Op == "MoveTo") Action = TEXT("走向目标");
			else if (Step.Op == "Wait") Action = TEXT("等待 ") + FString::SanitizeFloat(Step.Seconds,0) + TEXT(" 秒");
			else if (Step.Op == "PlayAnimation")
				Action = Step.Arg == TEXT("Sleep") ? FString(TEXT("播放睡眠动作")) : TEXT("播放动作 ") + Step.Arg;
			else if (Action.IsEmpty()) Action = Step.Op.ToString();
			// In long programs, keep the visible action in the first three preview steps.
			if (Preview.Num()<3 && (Definition->Steps.Num()<=3 || Step.Op!="StopMove")) Preview.Add(Action);
			Steps.Add(MoveTemp(Action));
		}
		Result.Steps = FString::Join(Steps,TEXT(" → "));
		if (Result.Summary.IsEmpty())
		{
			if (Preview.IsEmpty()) Preview.Add(Steps[0]);
			Result.Summary = FString::Join(Preview,TEXT(" → "));
			if (Steps.Num()>Preview.Num()) Result.Summary += FString::Printf(TEXT(" … 共 %d 步"),Steps.Num());
		}
	}
	if (Result.Name.IsEmpty()) Result.Name = Result.Steps.IsEmpty() ? TEXT("自定义能力") : TEXT("组合能力");
	if (Result.Summary.IsEmpty()) Result.Summary = TEXT("请在能力工作台查看定义。");
	return Result;
}

static FString Share(const Obj& Block,const Obj& Item)
{
	double Total=0,Weight=0;
	for (const auto& Activity:ScheduleChoices(Block))
	{
		double W=1;
		if (Activity->HasField(TEXT("weight")) &&
			(!Activity->HasTypedField<EJson::Number>(TEXT("weight")) ||
			 !Activity->TryGetNumberField(TEXT("weight"),W) || W<1 || W>MAX_int32 || W!=FMath::FloorToDouble(W)))
			return TEXT("权重须为正整数");
		Total+=W;
		if (Activity==Item) Weight=W;
	}
	const double Percent=100.0*Weight/Total;
	if (Percent<0.05) return TEXT("<0.1%");
	if (Percent>99.95 && Weight<Total) return TEXT(">99.9%");
	return FString::Printf(TEXT("%.1f%%"),Percent);
}

static void AppendChoice(const Obj& Block)
{
	Values Extra;
	const Values* Current=nullptr;
	if (Block->TryGetArrayField(TEXT("alternatives"),Current)) Extra=*Current;
	Obj New=MakeShared<FJsonObject>();
	for (const auto& Pair:Block->Values)
		if (Pair.Key!=TEXT("start") && Pair.Key!=TEXT("end") && Pair.Key!=TEXT("alternatives") && Pair.Key!=TEXT("oncePerSlot") && Pair.Key!=TEXT("startNextOnSuccess"))
			New->SetField(Pair.Key,Pair.Value);
	if (!Block->HasField(TEXT("weight"))) Block->SetNumberField(TEXT("weight"),1);
	New->SetNumberField(TEXT("weight"),1);
	New->SetStringField(TEXT("activityLabel"),TEXT("候选活动"));
	Extra.Add(MakeShared<FJsonValueObject>(New));
	Block->SetArrayField(TEXT("alternatives"),MoveTemp(Extra));
}

static void RemoveChoice(const Obj& Block,int32 Index)
{
	Values Extra=Block->GetArrayField(TEXT("alternatives"));
	if (Index==0)
	{
		Block->RemoveField(TEXT("targetScope"));
		for (const auto& Pair:Extra[0]->AsObject()->Values) Block->SetField(Pair.Key,Pair.Value);
	}
	Extra.RemoveAt(FMath::Max(0,Index-1));
	if (Extra.IsEmpty())
	{
		Block->RemoveField(TEXT("alternatives"));
		Block->RemoveField(TEXT("weight"));
	}
	else Block->SetArrayField(TEXT("alternatives"),MoveTemp(Extra));
}

static Obj Read(const FString& Path)
{
	FString S;
	return FFileHelper::LoadFileToString(S, *Path) ? Decode(S) : nullptr;
}
static TArray<FString> Strings(const Obj& O, const TCHAR* K)
{
	TArray<FString> Result;
	for (auto& V : O->GetArrayField(K)) Result.Add(V->AsString());
	return Result;
}
static void Put(const Obj& O, const TCHAR* K, const TArray<FString>& Items)
{
	Values Result;
	for (auto& S : Items) Result.Add(MakeShared<FJsonValueString>(S));
	O->SetArrayField(K, MoveTemp(Result));
}
static bool EditMode()
{
	return GEditor && !GEditor->IsPlaySessionInProgress() && !GEditor->PlayWorld && !GEditor->IsSimulatingInEditor();
}
static FString Project() { return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()); }
static FString JobDir(const FString& Id) { return Project()/TEXT("Saved/NPCStudio")/Id; }

// Pass only a locally generated GUID to the editor interpreter. All user text stays in JSON.
static bool Apply(const FString& Id, const FString& Batch, FString& Status)
{
	FGuid Guid;
	if (!FGuid::ParseExact(Id, EGuidFormats::Digits, Guid) || !EditMode())
	{
		Status = TEXT("请退出 PIE / 模拟后再导入，草稿保留。");
		return false;
	}
	// Never publish over pending edits or save unrelated changes on the GameMode BP.
	for (TObjectIterator<UPackage> It; It; ++It)
	{
		if (!It->IsDirty()) continue;
		const FString Name=It->GetName();
		if (Name==TEXT("/Game/EcoForge/Blueprints/BP_EcoForgeGameMode") ||
			Name.StartsWith(TEXT("/Game/EcoForge/DataTown/SlotA/")) ||
			Name.StartsWith(TEXT("/Game/EcoForge/DataTown/SlotB/")))
		{
			Status=TEXT("有未保存的资产，请先处理再导入：")+Name;
			return false;
		}
	}
	IPythonScriptPlugin* Python = IPythonScriptPlugin::Get();
	if (!Python || !Python->IsPythonAvailable())
	{
		Status = TEXT("UE Python 插件尚未就绪。");
		return false;
	}
	const FString Code = FString::Printf(TEXT("import runpy, unreal, os; runpy.run_path(os.path.join(unreal.Paths.project_dir(), 'Tools/UE_Scripts/ue_import_town.py'))['main']('%s')"), *Id);
	const bool bOK = Python->ExecPythonCommand(*Code);
	Obj Receipt = Read(Project()/TEXT("Saved/Logs/ue_town_import_report.json"));
	FString Applied, Hash, Error, Slot;
	bool bSuccess = false;
	if (!Receipt || !Receipt->TryGetStringField(TEXT("job"), Applied) || Applied != Id ||
		!bOK || !Receipt->TryGetBoolField(TEXT("success"), bSuccess) || !bSuccess ||
		!Receipt->TryGetStringField(TEXT("batch_id"), Hash) || Hash != Batch ||
		!Receipt->TryGetStringField(TEXT("target"), Slot))
	{
		if (Receipt && Applied == Id) Receipt->TryGetStringField(TEXT("error"), Error);
		Status = TEXT("导入未确认，请检查输出日志。 ") + Error;
		return false;
	}
	Status = TEXT("已导入 ") + FPaths::GetCleanFilename(Slot) + TEXT("  ·  ") + Hash + TEXT("  ·  关卡铺设未变");
	GEditor->RedrawLevelEditingViewports();
	return true;
}

class SStudio : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SStudio) {}
	SLATE_END_ARGS()
	bool CanClose() const { return !Busy() && Discard(); }
	virtual ~SStudio() override
	{
		if (Proc.IsValid()) FPlatformProcess::CloseProc(Proc);
	}
	void Construct(const FArguments&)
	{
		ChildSlot
		[
			SNew(SBorder).Padding(12)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(0,0,0,10)
				[
					SNew(SHorizontalBox).IsEnabled_Lambda([this]{ return !Reviewing; })
					+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)[Title(TEXT("EcoForge   /   NPC Studio"))]
					+ SHorizontalBox::Slot().AutoWidth()
					[SNew(SButton).IsEnabled_Lambda([this]{return Unit.IsValid() && !Busy();})
						.Text_Lambda([this]{return Txt(bPreviewEditing?TEXT("返回 NPC 列表"):TEXT("行为预览"));})
						.OnClicked_Lambda([this]{bPreviewEditing=!bPreviewEditing;Behavior->Refresh(true);return FReply::Handled();})]
					+ SHorizontalBox::Slot().AutoWidth().Padding(6,0)[Button(TEXT("能力工作台"),[this]{ OpenAbilities(); })]
					+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("重新载入"), [this]{ if (Discard()) Start(TEXT("load")); })]
				]
				+ SVerticalBox::Slot().FillHeight(1)
				[
					SNew(SSplitter).IsEnabled_Lambda([this]{return !Busy();})
					+ SSplitter::Slot().Value_Lambda([this]{return ColumnSizes().X;})
						.OnSlotResized_Lambda([this](float Size){ColumnSizes().X=Size;})
					[
						SNew(SOverlay)
						+ SOverlay::Slot()
						[SAssignNew(Behavior,StudioBehavior::SPreview).Read([this]{return BehaviorReport();})
							.Visibility_Lambda([this]{return HasPreview()?EVisibility::Visible:EVisibility::Collapsed;})]
						+ SOverlay::Slot()
						[SNew(SVerticalBox).Visibility_Lambda([this]{return HasPreview()?EVisibility::Collapsed:EVisibility::Visible;})
						+ SVerticalBox::Slot().AutoHeight().Padding(4)
						[SNew(SSearchBox).HintText(Txt(TEXT("搜索编号或姓名"))).OnTextChanged_Lambda([this](const FText& S){ Query=S.ToString(); List(); })]
						+ SVerticalBox::Slot().AutoHeight().Padding(4)
						[Button(TEXT("＋ 新建 NPC"),[this]{if (Catalog && Discard()) Select(Catalog->GetObjectField(TEXT("blank")),true);})]
						+ SVerticalBox::Slot().FillHeight(1)[SAssignNew(Roster,SScrollBox)]]
					]
					+ SSplitter::Slot().Value_Lambda([this]{return ColumnSizes().Y;})
						.OnSlotResized_Lambda([this](float Size){ColumnSizes().Y=Size;})
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight().Padding(8,2)
						[
							SNew(SHorizontalBox).IsEnabled_Lambda([this]{ return !Reviewing; })
							+ SHorizontalBox::Slot().FillWidth(1)
							[MakeStudioPrompt(Prompt,Txt(TEXT("描述新 NPC 或对所选配置的修改要求…")))]
							+ SHorizontalBox::Slot().AutoWidth().Padding(5,0)
							[Choice(Provider,{TEXT("codex"),TEXT("openai"),TEXT("mock")},[this](FString S){Provider=S;})]
							+ SHorizontalBox::Slot().AutoWidth()[SNew(SBox).ToolTipText(Txt(TEXT("从顶部描述重新开始。在线生成后，可在回复下方继续修改。每份新候选都要独立复评。离线模板不调用模型。")))
								[Button(TEXT("生成草稿"),[this]{Start(TEXT("generate"));})]]
						]
						+ SVerticalBox::Slot().FillHeight(1).Padding(8,6)
						[SAssignNew(ResponseBox,SScrollBox).Visibility_Lambda([this]{return Reviewing?EVisibility::Visible:EVisibility::Collapsed;})]
						+ SVerticalBox::Slot().AutoHeight().Padding(8,4)
						[SAssignNew(Dialogue,SStudioDialogue)
							.Visibility_Lambda([this]{return Reviewing && Dialogue->HasThread()?EVisibility::Visible:EVisibility::Collapsed;})
							.OnRevise(this,&SStudio::Revise)
							.OnRestart(this,&SStudio::NewConversation)]
						+ SVerticalBox::Slot().AutoHeight().Padding(8,4)
						[SAssignNew(ResponseActions,SHorizontalBox).Visibility_Lambda([this]{return Reviewing?EVisibility::Visible:EVisibility::Collapsed;})]
						+ SVerticalBox::Slot().FillHeight(1).Padding(8,6)
						[SAssignNew(Form,SScrollBox).Visibility_Lambda([this]{return Reviewing?EVisibility::Collapsed:EVisibility::Visible;})]
						+ SVerticalBox::Slot().AutoHeight().Padding(8,4)
						[
							SNew(SHorizontalBox).Visibility_Lambda([this]{return Reviewing?EVisibility::Collapsed:EVisibility::Visible;})
							+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)
								[SNew(STextBlock).Text_Lambda([this]{return Txt(Dirty?TEXT("● 未发布的草稿"):TEXT("仅更新数据，不创建 Spawner"));})]
							+ SHorizontalBox::Slot().AutoWidth().Padding(6,0)
								[SNew(SBox).Visibility_Lambda([this]{return LastResponse?EVisibility::Visible:EVisibility::Collapsed;})
								[Button(TEXT("查看上次回复"),[this]{ShowResponse(false);})]]
							+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("校验"),[this]{Start(TEXT("validate"));})]
							+ SHorizontalBox::Slot().AutoWidth().Padding(6,0)[Button(TEXT("校验并导入 UE"),[this]{Start(TEXT("publish"));},true,true)]
						]
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(4,8,4,0)
				[SNew(STextBlock).AutoWrapText(true).Text_Lambda([this]{return Txt(Status);})
					.ColorAndOpacity_Lambda([this]{return FSlateColor(Failed? FLinearColor(1,.38f,.26f):FLinearColor(.4f,.85f,.77f));})]
			]
		];
		Start(TEXT("load"));
	}
private:
	friend class FStudioCheck;
	TSharedPtr<SScrollBox> Roster, Form, ResponseBox;
	TSharedPtr<SHorizontalBox> ResponseActions;
	TSharedPtr<SComboButton> PresetButton;
	TSharedPtr<SSearchBox> ModelSearch;
	TSharedPtr<SBox> ModelBox;
	TSharedPtr<SEditableTextBox> HexField;
	TSharedPtr<SWrapBox> AbilityOptions;
	TMap<FString,FAbilityText> AbilityText;
	TSharedPtr<SMultiLineEditableText> Prompt;
	TSharedPtr<SStudioDialogue> Dialogue;
	bool bContinuing=false;
	FString LastProvider;
	Obj Catalog, Unit, Library, LastResponse;
	FString LastPrompt;
	bool Reviewing=false, Pending=false, bMayAdopt=false;
	FString EditingRule, Query, Status, Job, Op, Provider=TEXT("codex"), LastPublished;
	FProcHandle Proc;
	bool Dirty=false, Failed=false;
	TSharedPtr<StudioBehavior::SPreview> Behavior;
	bool bPreviewEditing=false;
	FVector2f RosterColumns{.25f,.75f}, PreviewColumns{.32f,.68f}, ReviewColumns{.46f,.54f};
	FVector2f& ColumnSizes() { return Reviewing?ReviewColumns:bPreviewEditing?PreviewColumns:RosterColumns; }
	TWeakObjectPtr<UDataTable> ObservedDefinitions;
	StudioBehavior::FReport GeneratedBehavior;
	bool HasPreview() const { return Reviewing || (bPreviewEditing && Unit.IsValid()); }
	void Changed()
	{
		Dirty=true;
		if (Behavior && bPreviewEditing && !Reviewing) Behavior->Refresh();
	}
	StudioBehavior::FReport BehaviorReport() const
	{
		if (!Reviewing) return DescribeUnit(Unit,Library,TEXT("当前编辑"));
		auto Report=GeneratedBehavior;
		if (!Pending && Report.Lines.Num()>1) Report.Lines[0].Title=TEXT("行为预览   /   上次生成快照");
		return Report;
	}

	StudioBehavior::FReport DescribeUnit(const Obj& Source,const Obj& Rules,const FString& Origin) const
	{
		using namespace StudioBehavior;
		FReport Report;
		if (!Source || !Rules || !Catalog) return Report;
		const Obj D=Source->GetObjectField(TEXT("draft"));
		const FString Group=Str(D,TEXT("ownerTag"));
		auto Granted=Strings(Catalog,TEXT("common"));
		Granted.Append(Strings(D,TEXT("specialAbilities")));
		auto* Table=TownDefinitions::Load(TEXT("DT_AbilityDefinitions"));
		auto Definition=[Table](const FString& Key){
			return TownScopeOptions::Find(Table,FGameplayTag::RequestGameplayTag(FName(*Key),false));
		};
		Report.Section(TEXT("行为预览   /   ")+Origin,Str(Source,TEXT("id"))+TEXT("   ")+Str(D,TEXT("displayName"))+
			TEXT("   ·   真实阵营 ")+Str(D,TEXT("faction"))+TEXT("\n按配置推导，未运行关卡。反应优先于日程。"));
		for (const auto& Entry:D->GetArrayField(TEXT("abilityParameters")))
		{
			const auto Param=Entry->AsObject();
			const auto Key=Str(Param,TEXT("ability"));
			const auto Value=Str(Param,TEXT("value"));
			if (!Granted.Contains(Key)) continue;
			if (Key==TEXT("Ability.Disguise") && Str(Param,TEXT("key"))==TEXT("TargetFaction"))
			{
				if (Value.IsEmpty() || Value==Str(D,TEXT("faction"))) Report.Warn(TEXT("伪装需要选择与真实阵营不同的目标阵营。"));
				else Report.Add(TEXT("被动   ·   阵营伪装"),Value+TEXT(" 阵营会将该 NPC 视为友方，真实阵营不变。"));
			}
			else Report.Add(AbilityLabel(Key),Str(Param,TEXT("key"))+TEXT(" = ")+Value);
		}

		auto Period=[](const Obj& Row,bool bReaction){
			const TCHAR* From=bReaction?TEXT("timeWindowStart"):TEXT("start");
			const TCHAR* To=bReaction?TEXT("timeWindowEnd"):TEXT("end");
			double A=0,B=0;
			if (!Row->HasTypedField<EJson::Number>(From) || !Row->HasTypedField<EJson::Number>(To) ||
				!Row->TryGetNumberField(From,A) || !Row->TryGetNumberField(To,B) ||
				!(A>=0 && A<1440 && B>=0 && B<=1440 && A!=B) ||
				A!=FMath::FloorToDouble(A) || B!=FMath::FloorToDouble(B)) return FString(TEXT("时段无效，请检查起止分钟"));
			return Window(int32(A),int32(B));
		};
		TArray<FString> Programs;
		TArray<FName> Slots;
		bool bWeighted=false,bOnce=false,bDefault=false,bInteraction=false;
		auto Explain=[&](const Obj& Item,bool bSingle){
			const auto Key=Str(Item,TEXT("requiredAbility"));
			const auto Type=Str(Item,TEXT("targetObject"));
			const auto Binding=SlotOf(Item);
			const auto* Def=Definition(Key);
			FString Body=AbilityLabel(Key,true);
			if (!Granted.Contains(Key)) return Body+TEXT(" · 未授予，当前无法执行");
			if (!Def || !Def->AbilityClass) return Body+TEXT(" · 缺少能力定义，无法推导");
			if (Def->bPassive) return Body+TEXT(" · 被动能力无法主动执行");
			const auto Class=Def->AbilityClass;
			const bool bProgram=Class==UNPCAbility_Program::StaticClass();
			if (!Type.IsEmpty())
			{
				Body+=TEXT("\n目标   ")+ObjectName(Type);
				if (!Binding.IsEmpty())
				{
					Slots.AddUnique(FName(*Binding));
					Body+=TEXT("   ·   Spawner 绑定「")+Binding+TEXT("」");
				}
				else
				{
					FString Mode;
					Item->TryGetStringField(TEXT("targetScope"),Mode);
					const auto Override=TownScopeOptions::Parse(Mode);
					auto Target=FGameplayTag::RequestGameplayTag(FName(*Type),false);
					const auto Scope=Def->ScopeFor(Target,Override,true);
					bDefault |= Scope!=Def->ScopeFor(Target,Override,false);
					Body+=TEXT("   ·   ")+TownScopeOptions::Label(Scope);
				}
				if (Item->GetBoolField(TEXT("useOwnerFilter")))
					Body+=Group.IsEmpty()?TEXT("   ·   缺少共享组，无法匹配"):TEXT("   ·   限同组 ")+Group;
			}
			if (bProgram)
			{
				int32 Index=Programs.AddUnique(Key);
				if (Type.IsEmpty() && FTownProgram::NeedsObject(Def->Steps)) Body+=TEXT("\n未指定所需物件，请补充目标。");
				Body+=FString::Printf(TEXT("\n组合 %d   ·   %s"),Index+1,*Opening(Def->Steps));
			}
			else if (Class==UNPCAbility_Move::StaticClass())
				Body+=bSingle?TEXT("\n前往一个点，到达即完成，无交互。"):TEXT("\n前往一个点并停留，不轮巡、不交互。");
			else if (Class==UNPCAbility_Interact::StaticClass())
			{
				bInteraction=true;
				Body+=TEXT("\n走近后尝试占位并交互。");
			}
			else if (Class==UNPCAbility_Wait::StaticClass()) Body+=TEXT("\n到点等待，不占用工位。");
			else if (Class==UNPCAbility_Combat::StaticClass()) Body+=TEXT("\n按敌我关系与本轮攻城规则选敌，接近后反复攻击。");
			else if (Class==UNPCAbility_DoorControl::StaticClass())
			{
				FString Trigger;
				Item->TryGetStringField(TEXT("triggerType"),Trigger);
				Body+=Trigger==TEXT("DoorNeedsOpen")?TEXT("\n走到门边尝试开门。"):TEXT("\n走到门边尝试关门。");
			}
			else if (Class==UNPCAbility_Patrol::StaticClass()) Body+=TEXT("\n在同类点位间依次巡逻。");
			else if (Class==UNPCAbility_ServeCustomer::StaticClass()) Body+=TEXT("\n前往等待服务的顾客处结单。");
			else Body+=TEXT("\n原生能力，暂无可展开的行为说明。");
			return Body;
		};

		Report.Section(TEXT("日程   /   无可用反应时执行"),TEXT("活动名 → 实际调用的能力。时间含起点、不含终点。持续日程内，能力结束后可再次启动。"));
		auto Schedule=D->GetArrayField(TEXT("schedule"));
		Schedule.StableSort([](const auto& Left,const auto& Right){
			double A=1441,B=1441;
			Left->AsObject()->TryGetNumberField(TEXT("start"),A);
			Right->AsObject()->TryGetNumberField(TEXT("start"),B);
			return A<B;
		});
		for (const auto& V:Schedule)
		{
			const Obj Row=V->AsObject();
			const auto Choices=ScheduleChoices(Row);
			const bool bSingle=OncePerSlot(Row);
			bOnce |= bSingle;
			bWeighted |= Choices.Num()>1;
			const FString Time=Period(Row,false)+(bSingle?TEXT("   ·   每时段一次"):TEXT("   ·   持续"));
			FString Body;
			for (const auto& Choice:Choices)
			{
				if (!Body.IsEmpty()) Body+=TEXT("\n\n");
				if (Choices.Num()>1) Body+=Share(Row,Choice)+TEXT("   ");
				Body+=Str(Choice,TEXT("activityLabel"))+TEXT("   →   ")+Explain(Choice,bSingle);
			}
			if (bSingle)
			{
				if (!StartsNext(Row)) Body+=TEXT("\n成功后 · 等待本时段结束");
				else
				{
					int32 End=-1;
					Obj Next;
					if (Row->TryGetNumberField(TEXT("end"),End) && End>=0 && End<=1440)
						for (const auto& Other:Schedule)
						{
							int32 Start=-1;
							if (Other->AsObject()!=Row && Other->AsObject()->TryGetNumberField(TEXT("start"),Start) && Start==End%1440)
							{ Next=Other->AsObject(); break; }
						}
					if (Next && !OncePerSlot(Next))
					{
						TArray<FString> Labels;
						for (const auto& A:ScheduleChoices(Next)) Labels.Add(Str(A,TEXT("activityLabel")));
						Body+=TEXT("\n成功后 · 提前执行 ")+Period(Next,false)+TEXT("  ")+FString::Join(Labels,TEXT(" / "));
						Body+=TEXT("\n本段未成功时等待重试。接续被打断后不会重做已完成的活动。");
					}
					else Report.Warn(TEXT("提前接续需要紧邻的持续时段，请检查时间或下一段的单次设置。"));
				}
			}
			Report.Add(Time,Body);
		}
		if (Schedule.IsEmpty()) Report.Warn(TEXT("当前没有基础日程。"));
		if (bWeighted) Report.Add(TEXT("同一时段只选一项"),TEXT("百分比是首次抽取的权重占比。反应打断后保留选择，不可用时在其余可用项中按权重改选。"),ETone::Detail);
		if (bOnce) Report.Add(TEXT("单次按整个时段计算"),TEXT("以整项能力成功结束计次。成功前中断或失败可重试。所有候选共用一次，跨午夜仍算同一段。反应仍可触发。"),ETone::Detail);
		Report.Add(TEXT("资源被占或执行失败"),TEXT("一般会借用当天后续的持续日程，跳过单次时段。设置提前接续的单次时段，成功前只重试本段。"),ETone::Detail);

		const auto Ids=Strings(D,TEXT("reactionIds"));
		const auto Paused=Strings(Source,TEXT("paused"));
		Report.Section(TEXT("反应   /   ")+FString::FromInt(Ids.Num())+TEXT(" 条"),
			Ids.IsEmpty()?TEXT("未挂载反应。"):TEXT("从上到下取第一条满足条件且能执行的反应。停用、能力受限或目标不可用时继续向下判断。"));
		for (int32 I=0;I<Ids.Num();++I)
		{
			const auto& Id=Ids[I];
			if (!Rules->HasTypedField<EJson::Object>(Id)) { Report.Warn(TEXT("找不到反应 ")+Id); continue; }
			const auto Rule=Rules->GetObjectField(Id);
			const bool bOff=Paused.Contains(Id);
			const FString Name=FString::Printf(TEXT("%02d   %s%s   ·   %s"),I+1,bOff?TEXT("[停用] "):TEXT(""),*Str(Rule,TEXT("displayName")),*Id);
			const auto Trigger=Str(Rule,TEXT("triggerType"));
			FString Body=Period(Rule,true)+TEXT("   ·   ")+Criteria(Rule);
			if (Trigger==TEXT("ObjectVacant")) Body+=TEXT("\n检查物件有空位或自己已占位，无法据此确定其他 NPC 去向。");
			else if (Trigger==TEXT("EnemyInSight")) Body+=TEXT("（自身感知）");
			else if (Trigger==TEXT("TownUnderAttack") || Trigger==TEXT("BanditRaidActive") ||
				Trigger==TEXT("Raining") || Trigger==TEXT("ClearWeather") || Trigger==TEXT("Storm")) Body+=TEXT("（出生事件箱）");
			Body+=TEXT("\n")+Str(Rule,TEXT("actionLabel"))+TEXT("   →   ")+Explain(Rule,false);
			const FString Words=Str(Rule,TEXT("dialogueText"));
			if (!Words.IsEmpty()) Body+=TEXT("\n反应台词「")+Words+TEXT("」");
			Report.Add(Name,Body,bOff?ETone::Detail:ETone::Action);
		}
		if (bInteraction) Report.Add(TEXT("交互表现"),TEXT("物件标签用于选择目标。睡觉、打铁、入座等具体动作由场景物件的交互类型决定。"),ETone::Detail);
		if (!Slots.IsEmpty()) Report.Add(TEXT("实例绑定   /   ")+FString::FromInt(Slots.Num())+TEXT(" 项"),
			FString::JoinBy(Slots,TEXT("、"),[](FName Slot){return Slot.ToString();})+
			TEXT("。同名共用，实际物件由每个 Spawner 指定。"),ETone::Detail);
		if (bDefault) Report.Add(TEXT("场所范围"),TEXT("能力自动匹配按已划分场所的地图说明。未分区时，这类自动推断的范围不限场所。"),ETone::Detail);
		for (int32 I=0;I<Programs.Num();++I)
		{
			Report.Section(FString::Printf(TEXT("组合 %d   /   %s"),I+1,*AbilityLabel(Programs[I])));
			Report.Program(Definition(Programs[I])->Steps);
		}
		return Report;
	}

	bool Busy() const { return Proc.IsValid(); }
	bool Discard() const
	{
		return (!Dirty && !Pending && !(Dialogue && Dialogue->HasInput())) || FMessageDialog::Open(EAppMsgType::YesNo,Txt(TEXT("放弃未发布的草稿和待选方案？"))) == EAppReturnType::Yes;
	}
	void Note(FString Message, bool Error=false) { Status=MoveTemp(Message); Failed=Error; }
	void Revise() { Start(TEXT("generate"),true); }
	void NewConversation()
	{
		if (Busy()) return;
		LeaveResponse(false);
		Dialogue->Reset();
		LastResponse.Reset(); LastPrompt.Reset(); LastProvider.Reset();
		GeneratedBehavior.Lines.Reset();
		Prompt->SetText(FText::GetEmpty());
		Note(TEXT("已开始新对话。编辑区未改变。"));
	}
	void LeaveResponse(bool Adopt)
	{
		if (Busy() || !Reviewing || (Adopt && (!Pending || !bMayAdopt || Dialogue->HasInput()))) return;
		Reviewing=Pending=false;
		Behavior->Refresh(true);
		if (Adopt)
		{
			bPreviewEditing=true;
			// Keep the reply immutable even while the designer edits the adopted draft.
			Unit=Decode(Encode(LastResponse->GetObjectField(TEXT("unit"))));
			ResetLibrary();
			Changed();
			Refresh();
			Form->ScrollToStart();
			Note(TEXT("已采用方案，尚未发布。请复核后再导入 UE。"));
		}
		else Note(Dialogue->HasThread()?TEXT("原草稿未变。查看上次回复可继续对话，顶部生成会重新开始。"):TEXT("原草稿未变。可以修改描述后再次生成。"));
	}
	// The toolbar only opens the tab. A reply action carries its own immutable
	// ability brief, even when the designer reopens history after editing the NPC.
	void OpenAbilities(const FString& AbilityRequest=FString())
	{
		AbilityStudio::Open(AbilityRequest,[Weak=TWeakPtr<SStudio>(SharedThis(this))](const FString& AbilityName,const FString& Info){
			if (auto Self=Weak.Pin(); Self && Self->Catalog)
			{
				auto Tags=Strings(Self->Catalog,TEXT("abilities"));
				Tags.AddUnique(AbilityName);
				Put(Self->Catalog,TEXT("abilities"),Tags);
				Self->Catalog->GetObjectField(TEXT("abilityInfo"))->SetStringField(AbilityName,Info);
				Self->Note(TEXT("已同步 ")+AbilityName+TEXT("，可勾选后配置到日程。"));
				if (!Self->Reviewing) Self->Refresh();
			}
		});
	}
	void ShowMissingAbilities(const Obj& Reply)
	{
		const FString Match=Str(Reply,TEXT("status"));
		if (Match!=TEXT("partial") && Match!=TEXT("unsupported")) return;

		// Gaps also cover missing triggers, level setup and unsupported assets.
		// Never forward those explanations or fall back to the original prompt.
		const Values* Items=nullptr;
		TArray<FString> Briefs;
		if (Reply->TryGetArrayField(TEXT("missingAbilities"),Items))
		{
			for (const auto& Item:*Items)
			{
				if (!Item || Item->Type!=EJson::Object) continue;
				const Obj Ability=Item->AsObject();
				FString Name, Requirement;
				if (!Ability->TryGetStringField(TEXT("name"),Name) ||
					!Ability->TryGetStringField(TEXT("requirement"),Requirement)) continue;
				Name.TrimStartAndEndInline();
				Requirement.TrimStartAndEndInline();
				if (Name.IsEmpty() || Requirement.IsEmpty() || Requirement==LastPrompt) continue;
				Briefs.AddUnique(TEXT("「")+Name+TEXT("」")+Requirement);
			}
		}
		if (Briefs.IsEmpty())
		{
			ResponseBox->AddSlot().Padding(0,5)[SNew(STextBlock).AutoWrapText(true)
				.Text(Txt(TEXT("本次分析未列出需要新建的能力。"))).ColorAndOpacity(FSlateColor::UseSubduedForeground())];
			return;
		}
		ResponseBox->AddSlot().Padding(0,12,0,2)[Title(TEXT("缺少的能力"))];
		ResponseBox->AddSlot().Padding(0,3)[SNew(STextBlock).AutoWrapText(true)
			.Text(Txt(TEXT("每次只带入所选能力的描述。可在能力工作台修改后生成草稿，确认现有原子动作能否实现。")))];
		for (const FString& Brief:Briefs)
		{
			auto Transfer=Button(TEXT("带到能力工作台"),[this,Brief]{OpenAbilities(Brief);});
			Transfer->SetTag(TEXT("NPCStudioTransferAbility"));
			ResponseBox->AddSlot().Padding(0,3)
			[SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Transfer]
				+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center).Padding(10,0)
				[SNew(STextBlock).AutoWrapText(true).Text(Txt(Brief))]];
		}
	}
	void ShowResponse(bool Fresh)
	{
		if (!LastResponse) return;
		Dialogue->SetResponse(LastResponse);
		const Obj Reply=LastResponse->GetObjectField(TEXT("reply"));
		const FString Match=Str(Reply,TEXT("status"));
		const bool HasDraft=LastResponse->GetBoolField(TEXT("ok")) &&
			(Match==TEXT("partial") || Match==TEXT("full") || Match==TEXT("mock")) &&
			LastResponse->HasTypedField<EJson::Object>(TEXT("unit")) &&
			LastResponse->HasTypedField<EJson::Object>(TEXT("library"));
		Reviewing=true;
		Pending=Fresh && HasDraft;
		const bool bMock=Match==TEXT("mock") && Provider==TEXT("mock");
		const bool bOnline=HasDraft && !bMock;
		FString SelfStatus;
		LastResponse->TryGetStringField(TEXT("selfStatus"),SelfStatus);
		const auto Peer=StudioReview::Read(LastResponse,SelfStatus,
			!Strings(Reply,TEXT("gaps")).IsEmpty() || !Strings(Reply,TEXT("alternatives")).IsEmpty());
		bMayAdopt=Pending && (bMock || Peer.bAllowed);
		Behavior->Refresh(true);
		if (!HasDraft)
		{
			GeneratedBehavior.Lines.Reset();
			GeneratedBehavior.Section(TEXT("行为预览"),TEXT("本次没有可用的候选配置，当前编辑内容保持不变。"));
		}
		else if (Fresh || GeneratedBehavior.Lines.IsEmpty())
		{
			GeneratedBehavior=DescribeUnit(LastResponse->GetObjectField(TEXT("unit")),
				LastResponse->GetObjectField(TEXT("library")),bMayAdopt?TEXT("待采用方案"):TEXT("未通过复核 · 仅供查看"));
		}
		ResponseBox->ClearChildren();
		ResponseActions->ClearChildren();
		const FLinearColor Amber(1.f,.66f,.23f), Mint(.39f,.87f,.70f), Coral(1.f,.42f,.32f);
		const FString Heading=Match==TEXT("unsupported")?TEXT("AI 回复   /   无法满足"):
			!HasDraft?TEXT("AI 回复   /   配置未通过校验"):
			bMock?TEXT("离线模板   /   未调用 AI"):
			Peer.bAllowed?TEXT("需求核对   /   可采用"):TEXT("需求核对   /   禁止采用");
		ResponseBox->AddSlot().Padding(0,6)[SNew(STextBlock).Font(FCoreStyle::GetDefaultFontStyle("Bold",15))
			.Text(Txt(Heading)).ColorAndOpacity(!HasDraft || (bOnline && !Peer.bAllowed)?Coral:Peer.bExternal?Amber:Mint)];
		auto Line=[this](const FString& S)
		{
			ResponseBox->AddSlot().Padding(0,3)[SNew(STextBlock).Text(Txt(S)).AutoWrapText(true)];
		};
		Line(TEXT("原始需求   ·   ")+LastPrompt);
		const auto Revision=Dialogue->UpdateText(LastResponse);
		if (!Revision.IsEmpty()) Line(Revision);
		auto Group=[this,&Line,&Reply](const TCHAR* Field,const TCHAR* Label,FLinearColor Color)
		{
			const auto Items=Strings(Reply,Field);
			if (Items.IsEmpty()) return;
			ResponseBox->AddSlot().Padding(0,12,0,2)[SNew(STextBlock).Text(Txt(Label))
				.Font(FCoreStyle::GetDefaultFontStyle("Bold",12)).ColorAndOpacity(Color)];
			for (const auto& S:Items) Line(TEXT("•   ")+S);
		};
		if (bOnline)
		{
			TArray<FString> Self;
			for (const auto& Gap : Strings(Reply,TEXT("gaps"))) Self.Add(TEXT("未满足  ·  ")+Gap);
			for (const auto& Alt : Strings(Reply,TEXT("alternatives"))) Self.Add(TEXT("替代方案  ·  ")+Alt);
			for (const auto& Met : Strings(Reply,TEXT("satisfied"))) Self.Add(TEXT("已满足  ·  ")+Met);
			ResponseBox->AddSlot().Padding(0,8)[StudioReview::Compare(FString::Join(Self,TEXT("\n\n")),Peer)];
		}
		else
		{
			Group(TEXT("gaps"),TEXT("无法准确实现"),Coral);
			Group(TEXT("alternatives"),TEXT("替代方案与取舍"),Amber);
			Group(TEXT("satisfied"),TEXT("AI 认为可行的部分"),Mint);
		}
		ShowMissingAbilities(Reply);
		Group(TEXT("checks"),TEXT("工作台复核"),FLinearColor(.5f,.82f,1.f));
		if (HasDraft)
		{
			const Obj Candidate=LastResponse->GetObjectField(TEXT("unit"));
			const Obj Draft=Candidate->GetObjectField(TEXT("draft"));
			// Schedule, reactions and resolved ability steps are shown together in the preview.
			ResponseBox->AddSlot().Padding(0,14,0,3)[Title(TEXT("生成时的配置   /   ")+Str(Candidate,TEXT("id")))];
			ResponseBox->AddSlot().Padding(0,4)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth()[Thumbnail(Str(Draft,TEXT("visualPreset")),104)]
				+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center).Padding(12,0)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()[SNew(STextBlock).AutoWrapText(true)
						.Text(Txt(Str(Draft,TEXT("displayName"))+TEXT("   ·   ")+Str(Draft,TEXT("occupation"))+
							TEXT("   ·   真实阵营 ")+Str(Draft,TEXT("faction"))))]
					+ SVerticalBox::Slot().AutoHeight().Padding(0,6)[SNew(STextBlock)
						.Text(Txt(TEXT("外观   ")+Str(Draft,TEXT("visualPreset"))))]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth()[SNew(SColorBlock).Color(Swatch(Draft)).Size(FVector2D(60,16))]
						+ SHorizontalBox::Slot().AutoWidth().Padding(7,0)[SNew(STextBlock).Text(Txt(Str(Draft,TEXT("visualColorHex"))))]
					]
				]
			];
			for (const auto& Entry : Draft->GetArrayField(TEXT("abilityParameters")))
			{
				const auto Param = Entry->AsObject();
				Line(AbilityLabel(Str(Param,TEXT("ability"))) + TEXT("    ") + Str(Param,TEXT("key")) + TEXT(" = ") + Str(Param,TEXT("value")));
			}
			Line(TEXT("左侧可查看生成时的日程、反应、目标及组合能力步骤。"));
		}
		ResponseBox->ScrollToStart();
		ResponseActions->AddSlot().FillWidth(1)[SNullWidget::NullWidget];
		ResponseActions->AddSlot().AutoWidth()[Button(Fresh?TEXT("返回修改需求"):TEXT("返回编辑"),
			[this]{LeaveResponse(false);})];
		if (Pending)
		{
			ResponseActions->AddSlot().AutoWidth().Padding(8,0,0,0)
			[SNew(SBox).IsEnabled_Lambda([this]{return bMayAdopt && !Dialogue->HasInput();})[Button(
				!bMayAdopt?TEXT("禁止采用"):Dirty?TEXT("采用并替换当前草稿"):TEXT("采用草稿"),
				[this]{LeaveResponse(true);},false,true)]];
		}
		if (!Fresh) Note(TEXT("上次生成快照，不含后续手动编辑。"));
		else if (!HasDraft) Note(TEXT("未生成可用方案，原草稿已保留。"),true);
		else if (!bMayAdopt) Note(Peer.Message+TEXT(" 原草稿已保留。"),true);
		else Note(Dirty?TEXT("采用后会替换编辑区未发布的修改。"):TEXT("预览中，采用后仍需手动发布。"));
	}
	Widget Title(FString S)
	{
		return SNew(STextBlock).Text(Txt(S)).Font(FCoreStyle::GetDefaultFontStyle("Bold",13)).ColorAndOpacity(FLinearColor(.5f,.86f,.95f));
	}
	Widget Button(FString Label, TFunction<void()> Fn, bool Gate=false, bool Primary=false)
	{
		return SNew(SButton).Text(Txt(Label)).HAlign(HAlign_Center).ContentPadding(FMargin(8,5))
			.ButtonColorAndOpacity(Primary?FLinearColor(.05f,.5f,.42f):FLinearColor::White)
			.IsEnabled_Lambda([this,Gate]{return !Busy() && (!Gate || (Catalog && EditMode()));})
			.OnClicked_Lambda([Fn]{Fn(); return FReply::Handled();});
	}
	Widget Choice(FString Current, TArray<FString> Items, TFunction<void(FString)> Fn)
	{
		auto Display=MakeShared<FString>(Current);
		return SNew(SComboButton).OnGetMenuContent_Lambda([Items,Fn,Display]()->Widget{
			FMenuBuilder Menu(true,nullptr);
			for (auto S : Items)
				Menu.AddMenuEntry(Txt(S.IsEmpty()?TEXT("无"):S),FText(),FSlateIcon(),
					FUIAction(FExecuteAction::CreateLambda([S,Fn,Display]{*Display=S; Fn(S);})));
			return Menu.MakeWidget();
		}).ButtonContent()[SNew(STextBlock).Text_Lambda([Display]{return Txt(Display->IsEmpty()?TEXT("无"):*Display);})];
	}
	void List()
	{
		Roster->ClearChildren();
		if (!Catalog) return;
		for (auto& Value : Catalog->GetArrayField(TEXT("roster")))
		{
			Obj Entry=Value->AsObject();
			FString Label=Str(Entry,TEXT("id"))+TEXT("  ")+Str(Entry->GetObjectField(TEXT("draft")),TEXT("displayName"));
			if (Label.Contains(Query))
				Roster->AddSlot().Padding(4,2)[Button(Label,[this,Entry]{if (Discard()) Select(Entry,false);})];
		}
	}
	void Select(Obj Entry, bool New)
	{
		Dialogue->Reset();
		LastResponse.Reset();
		LastPrompt.Reset(); LastProvider.Reset();
		Reviewing=Pending=false;
		GeneratedBehavior.Lines.Reset();
		Behavior->Refresh(true);
		Unit=Decode(Encode(Entry));
		ResetLibrary();
		Dirty=false;
		Prompt->SetText(FText());
		Refresh();
		Form->ScrollToStart();
		Note(New?TEXT("新编号将在发布时写入。mock 仅演示离线模板。"):TEXT("可编辑当前单位，或使用「新建 NPC」添加定义。"));
	}
	Widget Labelled(FString Label, Widget W)
	{
		return SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SBox).WidthOverride(116)[SNew(STextBlock).Text(Txt(Label))]]
			+ SHorizontalBox::Slot().FillWidth(1)[W];
	}
	void Row(FString Label, Widget W)
	{
		Form->AddSlot().Padding(0,3)[Labelled(Label,W)];
	}
	Widget WithHint(Widget Editor, const FString& Hint)
	{
		return SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(10,3))
			+ SWrapBox::Slot().FillLineWhenSizeLessThan(480.f).VAlign(VAlign_Center)
			[SNew(SBox).WidthOverride(215.f)[Editor]]
			+ SWrapBox::Slot().FillEmptySpace(true).VAlign(VAlign_Center)
			[SNew(SBox).WidthOverride(250.f)
				[SNew(STextBlock).Text(Txt(Hint)).AutoWrapText(true).ColorAndOpacity(FLinearColor(.62f,.69f,.73f))]];
	}
	Widget Field(Obj O, FString Key, bool Number=false)
	{
		double Num=0;
		const FString Initial=Number && O->TryGetNumberField(Key,Num)?FString::SanitizeFloat(Num,0):O->GetStringField(Key);
		return SNew(SEditableTextBox).Text(Txt(Initial)).SelectAllTextWhenFocused(true)
			.OnTextChanged_Lambda([this,O,Key,Number](const FText& V){
				FString S=V.ToString();
				if (Number && S.IsNumeric() && !S.IsEmpty()) O->SetNumberField(Key,FCString::Atod(*S));
				else O->SetStringField(Key,S);
				Changed();
			});
	}
	Widget Pick(Obj O, const TCHAR* Key, TArray<FString> Options)
	{
		return Choice(Str(O,Key),Options,[this,O,Key](FString S){
			O->SetStringField(Key,S);
			Changed();
		});
	}
	Widget Check(FString Label, bool On, TFunction<void(bool)> Change)
	{
		return SNew(SCheckBox).IsChecked(On?ECheckBoxState::Checked:ECheckBoxState::Unchecked)
			.OnCheckStateChanged_Lambda([this,Change](ECheckBoxState S){Changed(); Change(S==ECheckBoxState::Checked);})
			[SNew(STextBlock).Text(Txt(Label))];
	}
	Widget Thumbnail(const FString& Preset, float Size) const
	{
		FString Path;
		const auto& Paths=Catalog->GetObjectField(TEXT("visualMeshes"));
		Widget Content=SNew(STextBlock).Text(Txt(TEXT("模型不可用"))).Justification(ETextJustify::Center);
		if (Paths->TryGetStringField(Preset,Path))
		{
			// Use the saved thumbnail when possible. Opening the gallery should not compile every mesh.
			auto* Registry=IAssetRegistry::Get();
			FAssetData Data=Registry?Registry->GetAssetByObjectPath(FSoftObjectPath(Path)):FAssetData();
			FObjectThumbnail Cached;
			if (!Data.IsValid() || (!Data.IsAssetLoaded() &&
				(!ThumbnailTools::LoadThumbnailFromPackage(Data,Cached) || Cached.GetImageWidth()<=0)))
			{
				Data=FAssetData(LoadObject<USkeletalMesh>(nullptr,*Path,nullptr,LOAD_NoWarn));
			}
			if (Data.IsValid())
			{
				auto Asset=MakeShared<FAssetThumbnail>(Data,256,256,UThumbnailManager::Get().GetSharedThumbnailPool());
				FAssetThumbnailConfig Config;
				Config.ThumbnailLabel=EThumbnailLabel::NoLabel;
				Config.ClassThumbnailBrushOverride=TEXT("ClassIcon.Character");
				Config.GenericThumbnailSize=20;
				Config.bAllowHintText=false;
				Config.bAllowRealTimeOnHovered=false;
				Content=Asset->MakeThumbnailWidget(Config);
			}
		}
		return SNew(SBox).WidthOverride(Size).HeightOverride(Size)
			.Visibility(EVisibility::HitTestInvisible)[Content];
	}
	void ChoosePreset(const Obj& D, const FString& Name)
	{
		PresetButton->SetIsOpen(false);
		if (Str(D,TEXT("visualPreset"))==Name) return;
		D->SetStringField(TEXT("visualPreset"),Name);
		ModelBox->SetContent(Thumbnail(Name,160));
		Changed();
	}
	void FillGallery(const TSharedRef<SUniformGridPanel>& Grid,const Obj& D,const TArray<FString>& Names,
		const TSet<FString>& Unavailable,const FString& Search)
	{
		Grid->ClearChildren();
		int32 I=0;
		for (const FString& Name : Names)
		{
			if (!Name.Contains(Search)) continue;
			const bool Selected=Str(D,TEXT("visualPreset"))==Name;
			const bool Ready=!Unavailable.Contains(Name);
			Grid->AddSlot(I%4,I/4)
			[
				SNew(SButton).ContentPadding(FMargin(4)).HAlign(HAlign_Center)
					.ButtonColorAndOpacity(Selected?FLinearColor(.04f,.6f,.52f):FLinearColor::White)
					.ToolTipText(Txt(Ready?Name:Name+TEXT(" · 未匹配到完整动画集，仅供预览")))
					.OnClicked_Lambda([this,D,Name,Ready]{if (Ready) ChoosePreset(D,Name); return FReply::Handled();})
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)[Thumbnail(Name,132)]
					+ SVerticalBox::Slot().AutoHeight().Padding(0,5,0,2).HAlign(HAlign_Center)
						[SNew(SBox).WidthOverride(145)[SNew(STextBlock).Justification(ETextJustify::Center)
							.OverflowPolicy(ETextOverflowPolicy::Ellipsis).Text(Txt(Name))]]
					+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
						[SNew(STextBlock).Visibility(Ready?EVisibility::Collapsed:EVisibility::Visible)
							.ColorAndOpacity(FLinearColor(1,.65f,.32f)).Text(Txt(TEXT("待适配动画")))]
				]
			];
			++I;
		}
		if (!I) Grid->AddSlot(0,0)[SNew(STextBlock).Text(Txt(TEXT("没有匹配的外观")))];
	}
	Widget PresetGrid(Obj D)
	{
		// Refresh just the gallery. Re-opening it must preserve unsaved draft fields.
		TMap<FString,FString> Available, Unmatched;
		FString Report;
		TArray<FString> Names;
		TSet<FString> PendingNames;
		if (UNPCVisualCatalog::Discover(Available,Unmatched,Report))
		{
			Available.GenerateKeyArray(Names);
			Put(Catalog,TEXT("visuals"),Names);
			const Obj Paths=Catalog->GetObjectField(TEXT("visualMeshes"));
			for (const auto& Pair : Available) Paths->SetStringField(Pair.Key,Pair.Value);
			for (const auto& Pair : Unmatched)
			{
				Paths->SetStringField(Pair.Key,Pair.Value);
				Names.Add(Pair.Key);
				PendingNames.Add(Pair.Key);
			}
		}
		else Names=Strings(Catalog,TEXT("visuals"));
		auto Grid=SNew(SUniformGridPanel).SlotPadding(FMargin(3));
		auto Scroll=SNew(SScrollBox)+SScrollBox::Slot()[Grid];
		FillGallery(Grid,D,Names,PendingNames,TEXT(""));
		return SNew(SBox).WidthOverride(666).HeightOverride(418)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(6,5)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1)[SAssignNew(ModelSearch,SSearchBox).HintText(Txt(TEXT("搜索外观名称")))
					.OnTextChanged_Lambda([this,Grid,Scroll,D,Names,PendingNames](const FText& V){
						FillGallery(Grid,D,Names,PendingNames,V.ToString().TrimStartAndEnd());
						Scroll->ScrollToStart();
					})]
				+ SHorizontalBox::Slot().AutoWidth().Padding(10,0,0,0).VAlign(VAlign_Center)[SNew(STextBlock).Text(Txt(Report))]
			]
			+ SVerticalBox::Slot().FillHeight(1)[Scroll]
		];
	}
	Widget PresetPicker(Obj D)
	{
		return SAssignNew(PresetButton,SComboButton).HasDownArrow(false).ContentPadding(FMargin(4))
			.ToolTipText(Txt(TEXT("点击查看和更换外观预设")))
			.OnGetMenuContent(this,&SStudio::PresetGrid,D)
			.ButtonContent()
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
					[SAssignNew(ModelBox,SBox)[Thumbnail(Str(D,TEXT("visualPreset")),160)]]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0,4,0,1)
					[SNew(STextBlock).Text_Lambda([D]{return Txt(Str(D,TEXT("visualPreset"))+TEXT("  ·  更换"));})]
			];
	}
	static bool ValidHex(const FString& Value)
	{
		if (Value.Len()!=7 || Value[0]!='#') return false;
		for (int32 I=1; I<7; ++I)
			if (!FChar::IsHexDigit(Value[I])) return false;
		return true;
	}
	static FLinearColor Swatch(const Obj& D)
	{
		const auto Hex=Str(D,TEXT("visualColorHex"));
		return ValidHex(Hex)?FLinearColor::FromSRGBColor(FColor::FromHex(Hex)):FLinearColor::Transparent;
	}
	void CommitColor(const Obj& D, FLinearColor Color)
	{
		const FString Hex=TEXT("#")+Color.ToFColorSRGB().ToHex().Left(6);
		if (Str(D,TEXT("visualColorHex")).Equals(Hex,ESearchCase::IgnoreCase)) return;
		D->SetStringField(TEXT("visualColorHex"),Hex);
		HexField->SetText(Txt(Hex));
		Changed();
	}
	Widget ColorEditor(Obj D)
	{
		return SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().Padding(0,0,6,0)
			[
				SNew(SButton).ContentPadding(FMargin(2)).ToolTipText(Txt(TEXT("点击选色，使用 sRGB")))
				.OnClicked_Lambda([this,D]{
					FColorPickerArgs Args;
					Args.ParentWidget=AsShared();
					Args.bIsModal=true;
					Args.bClampValue=true;
					Args.sRGBOverride=true;
					Args.InitialColor=ValidHex(Str(D,TEXT("visualColorHex")))?Swatch(D):FLinearColor::White;
					Args.OnColorCommitted=FOnLinearColorValueChanged::CreateLambda([this,D](FLinearColor Value){CommitColor(D,Value);});
					Args.OnColorPickerCancelled=FOnColorPickerCancelled::CreateLambda([](FLinearColor){});
					OpenColorPicker(Args);
					return FReply::Handled();
				})
				[
					SNew(SColorBlock).Size(FVector2D(74,18)).UseSRGB(true).ShowBackgroundForAlpha(true)
						.Color_Lambda([D]{return Swatch(D);})
						.Visibility(EVisibility::HitTestInvisible)
				]
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SBox).WidthOverride(108)
				[SAssignNew(HexField,SEditableTextBox).Text(Txt(Str(D,TEXT("visualColorHex"))))
					.SelectAllTextWhenFocused(true).HintText(Txt(TEXT("#RRGGBB")))
					.OnTextChanged_Lambda([this,D](const FText& V){
						D->SetStringField(TEXT("visualColorHex"),V.ToString());
						Changed();
					})]
			]
			+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center).Padding(8,0)
				[SNew(STextBlock).Text(Txt(TEXT("请输入 #RRGGBB"))).ColorAndOpacity(FLinearColor(1,.4f,.28f))
					.Visibility_Lambda([D]{return ValidHex(Str(D,TEXT("visualColorHex")))?EVisibility::Collapsed:EVisibility::Visible;})];
	}
	static FString SlotOf(const Obj& Item)
	{
		FString Slot;
		Item->TryGetStringField(TEXT("targetBinding"),Slot);
		return Slot;
	}

	static FString ModeOf(const Obj& Item)
	{
		if (!SlotOf(Item).IsEmpty()) return TEXT("实例绑定");
		if (Item->GetBoolField(TEXT("useOwnerFilter"))) return TEXT("同组筛选");
		FString Scope;
		Item->TryGetStringField(TEXT("targetScope"),Scope);
		return TownScopeOptions::Label(TownScopeOptions::Parse(Scope));
	}

	static FString SlotLabel(const Obj& Item)
	{
		const FString Slot=SlotOf(Item);
		return ModeOf(Item)+(Slot.IsEmpty()?FString():TEXT(" · ")+Slot);
	}

	struct FBindingUsage
	{
		TArray<FString> Sources;

		FString List() const { return FString::Join(Sources,TEXT(" / ")); }

		FString Label() const
		{
			if (Sources.Num() <= 1) return TEXT("独立绑定");
			return FString::Printf(TEXT("%d 项共用 · %s"),Sources.Num(),*List());
		}
	};

	struct FBindingNames
	{
		TMap<FName,FString> Types;
		// Matching the type makes another name selectable. Only references to the
		// same Spawner key share a binding, even when the activity labels match.
		TMap<FName,FBindingUsage> Compatible;

		void Include(const Obj& Other, const FString& Source, const FString& Type)
		{
			const FString Name = SlotOf(Other);
			if (Name.IsEmpty()) return;
			const FName Key(*Name);
			const FString OtherType = Str(Other,TEXT("targetObject"));
			Types.Add(Key,OtherType);
			if (OtherType != Type) return;
			Compatible.FindOrAdd(Key).Sources.Add(Source);
		}

		FString Error(const FString& Name, const FString& Type) const
		{
			if (Name.IsEmpty() || Name.Len()>64) return TEXT("请输入 1 至 64 个字符的绑定名。");
			for (const TCHAR Ch : Name)
				if (!FChar::IsAlnum(Ch) && !(Ch>=0x3400 && Ch<=0x9FFF) && Ch!='_' && Ch!='-' && Ch!='.')
					return TEXT("绑定名可用中文、字母、数字、下划线、短横线和点。");
			const FName Key(*Name);
			FGuid Id;
			FString Digits = Name.Replace(TEXT("-"),TEXT(""));
			if (Key.IsNone() || Name.StartsWith(TEXT("Interact.")) || Name.StartsWith(TEXT("World.")) ||
				FTownObjectQuery::RoleTag(Key).IsValid() || FGuid::Parse(Digits,Id))
				return TEXT("请使用逻辑名称，如「铁匠的床」。不能使用 None、物件类型或实例 ID。");
			if (const auto* OtherType=Types.Find(Key); OtherType && *OtherType!=Type)
				return TEXT("这个名称已用于 ") + *OtherType + TEXT("，不同类型不能共用绑定。");
			return {};
		}

		FString Suggest(const FString& Type, const FString& Activity) const
		{
			const FString Standard = Type==TEXT("Interact.Bed") ? TEXT("HomeBed") :
				Type==TEXT("Interact.Forge") ? TEXT("WorkForge") : TEXT("");
			if (!Standard.IsEmpty() && (Compatible.Contains(FName(*Standard)) ||
				(Compatible.IsEmpty() && !Types.Contains(FName(*Standard))))) return Standard;
			if (Compatible.Num()==1) return Compatible.CreateConstIterator().Key().ToString();
			const FString Base = Error(Activity,Type).IsEmpty() ? Activity.Left(54) : TEXT("交互目标");
			FString Name = Base;
			for (int32 I=2; Types.Contains(FName(*Name)) || !Error(Name,Type).IsEmpty(); ++I)
				Name = Base + TEXT("_") + FString::FromInt(I);
			return Name;
		}
	};

	FBindingNames BindingNames(const Obj& Draft, const FString& Type) const
	{
		FBindingNames Names;
		for (const auto& Value : Draft->GetArrayField(TEXT("schedule")))
		{
			const Obj Other=Value->AsObject();
			int32 Minute=0;
			Other->TryGetNumberField(TEXT("start"),Minute);
			for (const auto& A:ScheduleChoices(Other))
				Names.Include(A,FString::Printf(TEXT("%s %02d:%02d"),*Str(A,TEXT("activityLabel")),Minute/60,Minute%60),Type);
		}
		for (const auto& Id : Strings(Draft,TEXT("reactionIds")))
		{
			const auto Rule=Library->GetObjectField(Id);
			Names.Include(Rule,Str(Rule,TEXT("displayName")),Type);
		}
		return Names;
	}

	void CommitBinding(const Obj& Draft, const Obj& Item, const FString& Input)
	{
		const FString Name=Input.TrimStartAndEnd();
		const FString Type=Str(Item,TEXT("targetObject"));
		const auto Names=BindingNames(Draft,Type);
		const FString Error=Names.Error(Name,Type);
		if (!Error.IsEmpty())
		{
			Note(Error+TEXT(" 已保留原绑定。"),true);
			Refresh();
			return;
		}
		const FName Key(*Name);
		const auto Shared=Names.Compatible.CreateConstKeyIterator(Key);
		// The name is a lookup key on each placed spawner. Never rewrite other activities
		// or a published library rule when editing one reference.
		if (Key!=FName(*SlotOf(Item)))
		{
			const FString BindingName = Shared ? Shared.Key().ToString() : Name;
			Item->SetStringField(TEXT("targetBinding"),BindingName);
			Changed();
			Note(Shared ? TEXT("本项已共用「")+BindingName+TEXT("」 · ")+Shared.Value().List() :
				TEXT("仅本项使用新名称「")+Name+TEXT("」。发布后请在对应的 NPC Spawner 上指定物件，旧绑定保留。"));
		}
		Refresh();
	}

	FString NPCQueryLabel(const Obj& Item) const
	{
		const auto* Info=AbilityText.Find(Str(Item,TEXT("requiredAbility")));
		return Info ? Info->PersonLabel : FString();
	}

	void TargetSettings(Obj Draft,Obj Item)
	{
		const FString Type=Str(Item,TEXT("targetObject"));
		const FString PersonLabel=NPCQueryLabel(Item);
		if (Type.IsEmpty() && !PersonLabel.IsEmpty())
		{
			Row(TEXT("执行目标"),SNew(STextBlock).Text(Txt(PersonLabel+TEXT("，无需指定交互物。"))));
			return;
		}
		const FString Slot=SlotOf(Item);
		const auto Names = BindingNames(Draft,Type);
		auto Update=[this,Item](FString Key,bool bGroup){
			Item->SetStringField(TEXT("targetBinding"),Key);
			Item->SetBoolField(TEXT("useOwnerFilter"),bGroup);
			Changed();
			Refresh();
		};
		Row(TEXT("目标类型"),Choice(Type.IsEmpty()?TEXT("请选择目标类型"):Type,Strings(Catalog,TEXT("objects")),[Item,Type,Update](FString Selected){
			if (Type==Selected) return;
			Item->SetStringField(TEXT("targetObject"),Selected);
			Update(TEXT(""),Item->GetBoolField(TEXT("useOwnerFilter")));
		}));
		if (Type.IsEmpty()) return;
		const FString Mode=ModeOf(Item);
		FString CurrentMode=Mode;
		if (Mode==TEXT("能力默认"))
		{
			const auto Ability=FGameplayTag::RequestGameplayTag(FName(*Str(Item,TEXT("requiredAbility"))),false);
			const auto Target=FGameplayTag::RequestGameplayTag(FName(*Type),false);
			const auto* Def=TownScopeOptions::Find(TownDefinitions::Load(TEXT("DT_AbilityDefinitions")),Ability);
			if (Def)
			{
				const auto Effective=Def->ScopeFor(Target,ETownTargetScope::Inherit,true);
				CurrentMode+=TEXT(" · ")+TownScopeOptions::Label(Effective);
			}
		}
		const FString Activity = Str(Item,Item->HasField(TEXT("activityLabel")) ? TEXT("activityLabel") : TEXT("displayName"));
		const FString Suggested = Names.Suggest(Type,Activity);
		TArray<FString> Modes;
		for (auto Scope : TownScopeOptions::Modes) Modes.Add(TownScopeOptions::Label(Scope));
		Modes.Append({TEXT("同组筛选"),TEXT("实例绑定")});
		auto ModePicker=Choice(CurrentMode,Modes,
			[Item,Update,Suggested,Mode](FString Picked){
				if (Mode==Picked) return;
				auto Selected=ETownTargetScope::Inherit;
				for (auto Scope : TownScopeOptions::Modes)
					if (Picked==TownScopeOptions::Label(Scope)) Selected=Scope;
				Item->SetStringField(TEXT("targetScope"),TownScopeOptions::Key(Selected));
				Update(Picked==TEXT("实例绑定")?Suggested:FString(),Picked==TEXT("同组筛选"));
			});
		ModePicker->SetToolTipText(Txt(TEXT("能力默认会显示实际查找范围。所属场所由生成点确定，当前场所随移动变化。\n同组筛选匹配共享组，实例绑定使用 Spawner 上的指定物件。")));
		Row(TEXT("匹配方式"),ModePicker);
		if (Item->GetBoolField(TEXT("useOwnerFilter")))
		{
			Row(TEXT("共享组"),SNew(STextBlock).AutoWrapText(true)
				.Text_Lambda([Draft]{
					const FString Owner = Str(Draft,TEXT("ownerTag"));
					return Txt(Owner.IsEmpty() ? FString(TEXT("请先在身份中选择共享组，否则无法通过校验。")) :
						TEXT("只匹配 Owner Tag 为 ") + Owner + TEXT(" 的同类物件。"));
				}).ColorAndOpacity_Lambda([Draft]{return FSlateColor(Str(Draft,TEXT("ownerTag")).IsEmpty() ?
					FLinearColor(1,.42f,.24f) : FLinearColor(.62f,.78f,.76f));}));
		}
		if (Slot.IsEmpty()) return;
		TArray<FString> Choices;
		TMap<FString,FString> Options;
		const FName Key(*Slot);
		for (const auto& Pair : Names.Compatible)
		{
			if (Pair.Key==Key) continue;
			const FString Label=Pair.Key.ToString()+TEXT("   ·   ")+Pair.Value.List();
			Choices.Add(Label);
			Options.Add(Label,Pair.Key.ToString());
		}
		Choices.Sort();
		const auto* Usage=Names.Compatible.Find(Key);
		const FString Summary=Usage ? Usage->Label() : TEXT("未引用");
		const FText Preview=Txt(Summary.Len()>80 ? Summary.Left(78)+TEXT("…") : Summary);
		const FString Hint=TEXT("同名活动共用一个 Spawner 配置项。输入新名称并回车可拆分，发布后需在各 Spawner 指定物件。");
		auto UsageText=SNew(STextBlock).Text(Preview).AutoWrapText(true)
			.ToolTipText(Txt(Usage ? Usage->List()+TEXT("\n")+Hint : Hint))
			.ColorAndOpacity(FLinearColor(.62f,.78f,.76f));
		auto Controls = SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(.4f).VAlign(VAlign_Center)
			[SNew(SEditableTextBox).Text(Txt(Slot)).HintText(Txt(TEXT("例如 铁匠的床")))
				.SelectAllTextWhenFocused(true).RevertTextOnEscape(true).ToolTipText(Txt(Hint))
				.OnTextChanged_Lambda([UsageText,Slot,Preview](const FText& Value){
					UsageText->SetText(Value.ToString().TrimStartAndEnd()==Slot ? Preview : Txt(TEXT("编辑中 · 回车确认")));
				})
				.OnTextCommitted_Lambda([this,Draft,Item,Slot](const FText& Value,ETextCommit::Type How){
					const FString Name=Value.ToString();
					if (How!=ETextCommit::OnCleared && !Name.Equals(Slot,ESearchCase::CaseSensitive) && SlotOf(Item)==Slot &&
						Unit && Unit->GetObjectField(TEXT("draft"))==Draft) CommitBinding(Draft,Item,Name);
				})]
			+ SHorizontalBox::Slot().FillWidth(.6f).VAlign(VAlign_Center).Padding(10,0,0,0)[UsageText];
		if (!Choices.IsEmpty())
		{
			auto Switch=Choice(TEXT("改用其他绑定"),Choices,[this,Draft,Item,Options](FString Label){
				CommitBinding(Draft,Item,Options.FindChecked(Label));
			});
			Switch->SetToolTipText(Txt(TEXT("仅列出同类型的其他绑定。选中后，本项才会与所选活动共用该绑定。")));
			Controls->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(6,0,0,0)[Switch];
		}
		Row(TEXT("绑定名称"),Controls);
	}

	FString Criteria(const Obj& Rule) const
	{
		FString Label=Str(Catalog->GetObjectField(TEXT("triggerLabels")),*Str(Rule,TEXT("triggerType")));
		const FString Object=Str(Rule,TEXT("conditionObjectTag"));
		if (!Object.IsEmpty()) Label+=TEXT("  ")+Object;
		const FString Mode=Str(Rule,TEXT("extraCondition"));
		if (Mode!=TEXT("Always"))
		{
			const auto Spec=Catalog->GetObjectField(TEXT("extraConditions"))->GetObjectField(Mode);
			Label+=TEXT("  ·  仅当 ")+Str(Spec,TEXT("label"))+TEXT(" ")+Str(Rule,TEXT("extraValue"));
		}
		return Label;
	}

	void ResetLibrary()
	{
		EditingRule.Reset();
		Library=MakeShared<FJsonObject>();
		// Published rules are read-only. Draft rules must share the objects sent to Python.
		Library->Values=Catalog->GetObjectField(TEXT("library"))->Values;
		for (const auto& Item:Unit->GetObjectField(TEXT("draft"))->GetArrayField(TEXT("customReactions")))
		{
			const Obj Rule=Item->AsObject();
			Library->SetObjectField(Str(Rule,TEXT("reactionId")),Rule);
		}
	}

	void AddReaction(Obj D,FString SourceId=FString())
	{
		int32 Number=400001;
		while (Number<500000 && Library->HasField(FString::FromInt(Number))) ++Number;
		if (Number>=500000) { Note(TEXT("反应编号已用完"),true); return; }
		const FString Id=FString::FromInt(Number);
		auto IDs=Strings(D,TEXT("reactionIds"));
		Obj Rule;
		if (SourceId.IsEmpty())
		{
			Rule=MakeShared<FJsonObject>();
			Rule->SetStringField(TEXT("displayName"),TEXT("下雨回屋"));
			Rule->SetStringField(TEXT("triggerType"),TEXT("Raining"));
			Rule->SetStringField(TEXT("conditionObjectTag"),TEXT(""));
			Rule->SetStringField(TEXT("extraCondition"),TEXT("Always"));
			Rule->SetStringField(TEXT("extraValue"),TEXT(""));
			Rule->SetNumberField(TEXT("timeWindowStart"),0);
			Rule->SetNumberField(TEXT("timeWindowEnd"),1440);
			Rule->SetStringField(TEXT("requiredAbility"),TEXT("Ability.Move"));
			Rule->SetStringField(TEXT("targetObject"),TEXT("Interact.Bed"));
			Rule->SetBoolField(TEXT("useOwnerFilter"),false);
			Rule->SetStringField(TEXT("targetBinding"),BindingNames(D,TEXT("Interact.Bed")).Suggest(TEXT("Interact.Bed"),TEXT("回屋避雨")));
			Rule->SetStringField(TEXT("actionLabel"),TEXT("回屋避雨"));
			Rule->SetStringField(TEXT("dialogueText"),TEXT(""));
			IDs.Add(Id);
		}
		else
		{
			const int32 Index=IDs.IndexOfByKey(SourceId);
			if (Index==INDEX_NONE || !Catalog->GetObjectField(TEXT("library"))->HasField(SourceId)) return;
			Rule=Decode(Encode(Library->GetObjectField(SourceId)));
			Rule->SetStringField(TEXT("displayName"),Str(Rule,TEXT("displayName")).Left(28)+TEXT("副本"));
			IDs[Index]=Id;
			auto Paused=Strings(Unit,TEXT("paused"));
			if (Paused.Remove(SourceId)) Paused.Add(Id);
			Put(Unit,TEXT("paused"),Paused);
		}
		Rule->SetStringField(TEXT("reactionId"),Id);
		Values PendingRules=D->GetArrayField(TEXT("customReactions"));
		PendingRules.Add(MakeShared<FJsonValueObject>(Rule));
		D->SetArrayField(TEXT("customReactions"),PendingRules);
		Library->SetObjectField(Id,Rule);
		Put(D,TEXT("reactionIds"),IDs);
		EditingRule=Id;
		Changed();
		Refresh();
		if (SourceId.IsEmpty()) Form->ScrollToEnd();
		Note(TEXT("正在编辑新反应。发布后可供其他 NPC 挂载，原反应不变。"));
	}

	void RemoveRule(Obj D,const FString& Id)
	{
		auto IDs=Strings(D,TEXT("reactionIds")); IDs.Remove(Id); Put(D,TEXT("reactionIds"),IDs);
		auto Paused=Strings(Unit,TEXT("paused")); Paused.Remove(Id); Put(Unit,TEXT("paused"),Paused);
		if (!Catalog->GetObjectField(TEXT("library"))->HasField(Id))
		{
			Values Rules=D->GetArrayField(TEXT("customReactions"));
			Rules.RemoveAll([&](const auto& Item){return Str(Item->AsObject(),TEXT("reactionId"))==Id;});
			D->SetArrayField(TEXT("customReactions"),Rules);
			Library->RemoveField(Id);
		}
		if (EditingRule==Id) EditingRule.Reset();
		Changed();
		Refresh();
	}

	void EditRule(Obj D,Obj Rule,const TArray<FString>& Tags)
	{
		Row(TEXT("反应名称"),Field(Rule,TEXT("displayName")));
		const auto Triggers=Catalog->GetObjectField(TEXT("triggerLabels"));
		const auto ObjectTriggers=Strings(Catalog,TEXT("objectTriggers"));
		const FString When=Str(Rule,TEXT("triggerType"));
		TArray<FString> Labels;
		for (const auto& Pair:Triggers->Values) Labels.Add(Pair.Value->AsString());
		Row(TEXT("当"),Choice(Str(Triggers,*When),Labels,[this,Rule,Triggers,ObjectTriggers](FString Label){
			for (const auto& Pair:Triggers->Values)
			{
				if (Pair.Value->AsString()!=Label || Pair.Key==Str(Rule,TEXT("triggerType"))) continue;
				Rule->SetStringField(TEXT("triggerType"),Pair.Key);
				Rule->SetStringField(TEXT("conditionObjectTag"),ObjectTriggers.Contains(Pair.Key)?Str(Rule,TEXT("targetObject")):FString());
				Changed(); Refresh(); break;
			}
		}));
		if (ObjectTriggers.Contains(When))
			Row(TEXT("条件交互物"),Pick(Rule,TEXT("conditionObjectTag"),Strings(Catalog,TEXT("objects"))));
		const auto Modes=Catalog->GetObjectField(TEXT("extraConditions"));
		const FString Mode=Str(Rule,TEXT("extraCondition"));
		Labels.Reset();
		for (const auto& Pair:Modes->Values) Labels.Add(Str(Pair.Value->AsObject(),TEXT("label")));
		const Obj Spec=Modes->GetObjectField(Mode);
		Row(TEXT("仅当"),Choice(Str(Spec,TEXT("label")),Labels,[this,Rule,Modes](FString Label){
			for (const auto& Pair:Modes->Values)
			{
				const Obj Option=Pair.Value->AsObject();
				if (Str(Option,TEXT("label"))!=Label || Pair.Key==Str(Rule,TEXT("extraCondition"))) continue;
				const auto Allowed=Strings(Option,TEXT("values"));
				const FString Previous=Str(Rule,TEXT("extraValue"));
				Rule->SetStringField(TEXT("extraCondition"),Pair.Key);
				Rule->SetStringField(TEXT("extraValue"),Allowed.Contains(Previous)?Previous:(Allowed.IsEmpty()?FString():Allowed[0]));
				Changed(); Refresh(); break;
			}
		}));
		const auto Allowed=Strings(Spec,TEXT("values"));
		if (!Allowed.IsEmpty()) Row(TEXT("条件参数"),Pick(Rule,TEXT("extraValue"),Allowed));
		if (Mode==TEXT("OutsideArea") || Mode==TEXT("InArea"))
			Row(TEXT("区域来源"),SNew(STextBlock).AutoWrapText(true).Text(Txt(TEXT("在关卡放置 Town Area 并指定 Area Tags。缺少区域时跳过此条反应。"))));
		Row(TEXT("生效分钟"),SNew(SHorizontalBox)
			+SHorizontalBox::Slot()[Field(Rule,TEXT("timeWindowStart"),true)]
			+SHorizontalBox::Slot().AutoWidth().Padding(6,0)[SNew(STextBlock).Text(Txt(TEXT("至")))]
			+SHorizontalBox::Slot()[Field(Rule,TEXT("timeWindowEnd"),true)]);
		Row(TEXT("动作"),Field(Rule,TEXT("actionLabel")));
		Row(TEXT("执行能力"),AbilityPicker(Rule,Tags));
		TargetSettings(D,Rule);
		Row(TEXT("台词（选填）"),Field(Rule,TEXT("dialogueText")));
	}

	void ReadAbilityText()
	{
		AbilityText.Reset();
		auto* Table = TownDefinitions::Load(TEXT("DT_AbilityDefinitions"));
		if (Table && ObservedDefinitions.Get()!=Table)
		{
			ObservedDefinitions=Table;
			Table->OnDataTableChanged().AddSP(this,&SStudio::OnDefinitionsChanged);
		}
		auto Tags = Strings(Catalog,TEXT("abilities"));
		Tags.Append(Strings(Catalog,TEXT("common")));
		for (const auto& AbilityTagName : Tags)
		{
			const auto Key = FGameplayTag::RequestGameplayTag(FName(*AbilityTagName),false);
			AbilityText.Add(AbilityTagName,DescribeAbility(AbilityTagName,TownScopeOptions::Find(Table,Key)));
		}
	}

	void OnDefinitionsChanged()
	{
		if (!Catalog) return;
		ReadAbilityText();
		if (bPreviewEditing && !Reviewing) Behavior->Refresh();
	}

	FString AbilityLabel(const FString& AbilityTagName, bool bCompact = false) const
	{
		const auto* Text = AbilityText.Find(AbilityTagName);
		if (!Text) return AbilityTagName;
		const bool bCustom = Text->Name == TEXT("组合能力") || Text->Name == TEXT("自定义能力");
		FString Name = Text->Name;
		if (!bCompact || bCustom) Name += TEXT(" · ") + AbilityTagName;
		if (Strings(Catalog,TEXT("passive")).Contains(AbilityTagName)) Name += TEXT(" · 被动");
		return Name;
	}

	FString AbilityTip(const FString& AbilityTagName) const
	{
		FString Tip;
		if (const auto* Text = AbilityText.Find(AbilityTagName))
		{
			Tip = Text->Name + TEXT(" · ") + Text->Summary;
			if (!Text->Steps.IsEmpty()) Tip += TEXT("\n步骤  ") + Text->Steps;
		}
		FString Info;
		if (Catalog->GetObjectField(TEXT("abilityInfo"))->TryGetStringField(AbilityTagName,Info)) Tip += TEXT("\n") + Info;
		return Tip;
	}

	FString AbilityLine(const FString& AbilityTagName) const
	{
		const auto* Text = AbilityText.Find(AbilityTagName);
		if (!Text) return AbilityTagName;
		FString Preview=Text->Summary;
		int32 Break=INDEX_NONE;
		if (Preview.FindChar(TEXT('\n'),Break)) Preview=Preview.Left(Break).TrimEnd();
		if (Preview.Len()>48 || Preview.Len()<Text->Summary.Len()) Preview=Preview.Left(48)+TEXT("…");
		return AbilityLabel(AbilityTagName) + TEXT("      ") + Preview;
	}

	Widget AbilityPicker(const Obj& Item, const TArray<FString>& Tags)
	{
		const FString Current = Str(Item,TEXT("requiredAbility"));
		return SNew(SComboButton).Tag(TEXT("NPCStudioAbilityPicker")).ToolTipText(Txt(AbilityTip(Current)))
			.OnGetMenuContent_Lambda([this,Item,Tags]()->Widget {
				FMenuBuilder Menu(true,nullptr);
				for (const auto& AbilityTagName : Tags)
				{
					Menu.AddMenuEntry(Txt(AbilityLine(AbilityTagName)),Txt(AbilityTip(AbilityTagName)),FSlateIcon(),
						FUIAction(FExecuteAction::CreateLambda([this,Item,AbilityTagName]{
							if (Str(Item,TEXT("requiredAbility")) == AbilityTagName) return;
							Item->SetStringField(TEXT("requiredAbility"),AbilityTagName);
							if (!NPCQueryLabel(Item).IsEmpty())
							{
								Item->SetStringField(TEXT("targetObject"),TEXT(""));
								Item->SetStringField(TEXT("targetBinding"),TEXT(""));
								Item->SetBoolField(TEXT("useOwnerFilter"),false);
								Item->RemoveField(TEXT("targetScope"));
							}
							Changed();
							Refresh();
						})));
				}
				return Menu.MakeWidget();
			}).ButtonContent()[SNew(STextBlock).AutoWrapText(true).Text(Txt(AbilityLine(Current)))];
	}

	void SetGrant(Obj Draft, const FString& GrantTag, bool Enabled)
	{
		auto Abilities = Strings(Draft,TEXT("specialAbilities"));
		if (Enabled) Abilities.AddUnique(GrantTag); else Abilities.Remove(GrantTag);
		Put(Draft,TEXT("specialAbilities"),Abilities);
		const auto Specs = Catalog->GetObjectField(TEXT("parameters"));
		if (!Specs->HasField(GrantTag)) return;
		auto Params = Draft->GetArrayField(TEXT("abilityParameters"));
		Params.RemoveAll([&](const auto& Entry){ return Str(Entry->AsObject(),TEXT("ability")) == GrantTag; });
		if (Enabled)
			for (const auto& Entry : Specs->GetArrayField(GrantTag))
			{
				auto P = MakeShared<FJsonObject>();
				const auto Spec = Entry->AsObject();
				const auto Type = Str(Spec,TEXT("Type"));
				P->SetStringField(TEXT("ability"),GrantTag);
				P->SetStringField(TEXT("key"),Str(Spec,TEXT("Key")));
				P->SetStringField(TEXT("value"), Type==TEXT("Boolean") ? TEXT("false") :
					(Type==TEXT("Integer") || Type==TEXT("Float")) ? TEXT("0") : TEXT(""));
				Params.Add(MakeShared<FJsonValueObject>(P));
			}
		Draft->SetArrayField(TEXT("abilityParameters"),Params);
		Refresh();
	}

	template<class T>
	Widget GrantNumber(Obj Param)
	{
		return SNew(SNumericEntryBox<T>).AllowSpin(false)
			.Value_Lambda([Param]() -> TOptional<T>{
				T V{};
				if (LexTryParseString(V,*Str(Param,TEXT("value")))) return V;
				return {};
			})
			.OnValueChanged_Lambda([this,Param](T V){
				Param->SetStringField(TEXT("value"),LexToString(V));
				Changed();
			});
	}

	Widget GrantEditor(Obj D, Obj Param, Obj Spec)
	{
		const auto Type = Str(Spec,TEXT("Type"));
		if (Type==TEXT("Boolean"))
			return Check(TEXT("开启"),Str(Param,TEXT("value"))==TEXT("true"),[Param](bool On){
				Param->SetStringField(TEXT("value"), On ? TEXT("true") : TEXT("false"));
			});
		if (Type==TEXT("Integer")) return GrantNumber<int32>(Param);
		if (Type==TEXT("Float")) return GrantNumber<float>(Param);
		auto Options = Strings(Spec,TEXT("Options"));
		if (Str(Param,TEXT("ability"))==TEXT("Ability.Disguise")) Options.Remove(Str(D,TEXT("faction")));
		const auto Current = Str(Param,TEXT("value"));
		return Choice(Current.IsEmpty()?TEXT("请选择"):Current,Options,[this,Param](FString NewValue){
			Param->SetStringField(TEXT("value"), NewValue);
			Changed();
		});
	}

	void GrantFields(Obj D)
	{
		auto Specs = Catalog->GetObjectField(TEXT("parameters"));
		for (const auto& GrantTag : Strings(D,TEXT("specialAbilities")))
		{
			if (!Specs->HasField(GrantTag)) continue;
			Form->AddSlot().Padding(0,6,0,3)[Title(AbilityLabel(GrantTag))];
			for (const auto& Entry : Specs->GetArrayField(GrantTag))
			{
				auto Spec = Entry->AsObject();
				const FString Key = Str(Spec,TEXT("Key"));
				const FString Label = Str(Spec,TEXT("Label"));
				for (const auto& Value : D->GetArrayField(TEXT("abilityParameters")))
				{
					auto Param = Value->AsObject();
					if (Str(Param,TEXT("ability")) == GrantTag && Str(Param,TEXT("key")) == Key)
						Row(Label.IsEmpty()?Key:Label,GrantEditor(D,Param,Spec));
				}
			}
		}
	}

	void Refresh()
	{
		if (bPreviewEditing && !Reviewing) Behavior->Refresh();
		Form->ClearChildren();
		ReadAbilityText();
		Obj D=Unit->GetObjectField(TEXT("draft"));
		Form->AddSlot().Padding(0,8)[SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1)[Title(TEXT("01   身份   /   ")+Str(Unit,TEXT("id")))]
			+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("复制为新 NPC"),[this]{
				const FString Next=Str(Catalog->GetObjectField(TEXT("blank")),TEXT("id"));
				if (Str(Unit,TEXT("id"))==Next) { Note(TEXT("当前为新建草稿，请先发布。"),true); return; }
				Dialogue->Reset();
				LastResponse.Reset(); LastProvider.Reset();
				LastPrompt.Reset();
				Prompt->SetText(FText::GetEmpty());
				Unit->SetStringField(TEXT("id"),Next);
				Obj Draft=Unit->GetObjectField(TEXT("draft"));
				Draft->SetStringField(TEXT("displayName"),Str(Draft,TEXT("displayName"))+TEXT(" · 副本"));
				Changed(); Refresh(); Note(TEXT("已复制到新草稿，原定义保持不变。"));
			})]];
		auto Fields=SNew(SVerticalBox);
		auto AddField=[this,&Fields](const TCHAR* Name, Widget Editor){
			Fields->AddSlot().AutoHeight().Padding(0,3)[Labelled(Name,Editor)];
		};
		AddField(TEXT("显示名称"),Field(D,TEXT("displayName")));
		AddField(TEXT("职业"),Field(D,TEXT("occupation")));
		const FString Side = Str(D,TEXT("faction"));
		AddField(TEXT("真实阵营"),Choice(Side,{TEXT("Town"),TEXT("Bandit")},[this,D](FString Value){
			if (Value == Str(D,TEXT("faction"))) return;
			D->SetStringField(TEXT("faction"),Value);
			for (const auto& Entry : D->GetArrayField(TEXT("abilityParameters")))
			{
				auto P = Entry->AsObject();
				if (Str(P,TEXT("ability")) == TEXT("Ability.Disguise") && Str(P,TEXT("value")) == Value)
					P->SetStringField(TEXT("value"),TEXT(""));
			}
			Changed();
			Refresh();
		}));
		AddField(TEXT("移动速度"),Field(D,TEXT("baseMoveSpeed"),true));
		AddField(TEXT("感知半径"),Field(D,TEXT("senseRadius"),true));
		AddField(TEXT("颜色  sRGB"),ColorEditor(D));
		AddField(TEXT("共享组（选填）"),WithHint(Pick(D,TEXT("ownerTag"),Strings(Catalog,TEXT("owners"))),
			TEXT("同组筛选按物件的 Owner Tag 匹配。私人床铺用实例绑定。")));
		Form->AddSlot().Padding(0,2,0,6)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1)[Fields]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top).Padding(16,2,4,0)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(0,0,0,5)[SNew(STextBlock).Text(Txt(TEXT("外观预设")))]
				+ SVerticalBox::Slot().AutoHeight()[PresetPicker(D)]
			]
		];
		const auto Common=Strings(Catalog,TEXT("common"));
		TArray<FString> CommonNames, Hints;
		for (const auto& AbilityName : Common)
		{
			CommonNames.Add(AbilityLabel(AbilityName,true));
			Hints.Add(AbilityTip(AbilityName));
		}
		Row(TEXT("通用能力"),SNew(STextBlock).Text(Txt(FString::Join(CommonNames,TEXT("  /  "))))
			.ToolTipText(Txt(FString::Join(Hints,TEXT("\n\n")))));
		auto Tags=Strings(Catalog,TEXT("abilities"));
		SAssignNew(AbilityOptions,SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(18,7));
		for (const FString& AbilityName : Tags)
		{
			Widget Toggle=Check(AbilityLabel(AbilityName,true),Strings(D,TEXT("specialAbilities")).Contains(AbilityName),[this,D,AbilityName](bool On){
				SetGrant(D,AbilityName,On);
			});
			Toggle->SetToolTipText(Txt(AbilityTip(AbilityName)));
			AbilityOptions->AddSlot()[Toggle];
		}
		Row(TEXT("专属能力"),AbilityOptions.ToSharedRef());
		GrantFields(D);
		Tags.Append(Common);
		for (const auto& GrantTag : Strings(Catalog,TEXT("passive"))) Tags.Remove(GrantTag);
		Form->AddSlot().Padding(0,14,0,6)[Title(TEXT("02   日程   /   分钟 0–1440，支持跨午夜"))];
		int32 Index=0;
		Row(TEXT("目标选择"),SNew(STextBlock).Text(Txt(TEXT("实例绑定可直接输入中文名称。改名只影响本项，同名共用。新名称发布后，需在各 NPC Spawner 指定物件。"))).AutoWrapText(true));
		for (auto& Value : D->GetArrayField(TEXT("schedule")))
		{
			const int32 I=Index++;
			Obj Item=Value->AsObject();
			Row(FString::Printf(TEXT("时段 %d"),I+1),SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1)[Field(Item,TEXT("start"),true)]
				+ SHorizontalBox::Slot().AutoWidth().Padding(7,2)[SNew(STextBlock).Text(Txt(TEXT("至")))]
				+ SHorizontalBox::Slot().FillWidth(1)[Field(Item,TEXT("end"),true)]
				+ SHorizontalBox::Slot().AutoWidth().Padding(8,0,2,0).VAlign(VAlign_Center)
				[SNew(SBox).ToolTipText(Txt(TEXT("默认持续执行。勾选后可设置完成后等待或提前执行下一段。失败或打断可重试，跨午夜算同一时段。")))
					[Check(TEXT("每时段只执行一次"),OncePerSlot(Item),[this,Item](bool On){ SetSingle(Item,On); Refresh(); })]]
				+ SHorizontalBox::Slot().AutoWidth().Padding(6,0)[Button(TEXT("＋ 添加候选活动"),[this,Item]{
					AppendChoice(Item); Changed(); Refresh();
				})]
				+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("移除时段"),[this,D,I]{
					Values A=D->GetArrayField(TEXT("schedule")); A.RemoveAt(I); D->SetArrayField(TEXT("schedule"),A); Changed(); Refresh();
				})]);
			if (OncePerSlot(Item))
			{
				const FString Wait=TEXT("等待本时段结束"), Next=TEXT("提前执行下一段");
				Row(TEXT("完成后"),SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth()[Choice(StartsNext(Item)?Next:Wait,{Wait,Next},[this,Item,Next](FString Value){
						Item->SetBoolField(TEXT("startNextOnSuccess"),Value==Next);
						Changed();
					})]
					+ SHorizontalBox::Slot().FillWidth(1).Padding(10,0).VAlign(VAlign_Center)
					[SNew(STextBlock).AutoWrapText(true).Text_Lambda([Item]{return Txt(StartsNext(Item)?
						TEXT("成功后立即接续紧邻的持续时段。未成功先重试，到点照常换段。"):
						TEXT("成功后待命至本段结束，仍可响应事件。"));})]);
			}
			const auto Items=ScheduleChoices(Item);
			if (Items.Num()>1) Row(TEXT("概率日程"),SNew(STextBlock)
				.Text(Txt(TEXT("同一时段只选一项。填写相对权重，遇到反应打断时保留选择。"))).AutoWrapText(true));
			for (int32 J=0; J<Items.Num(); ++J)
			{
				const Obj A=Items[J];
				if (Items.Num()>1)
				{
					Row(FString::Printf(TEXT("候选 %d"),J+1),SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1)[Field(A,TEXT("activityLabel"))]
						+ SHorizontalBox::Slot().AutoWidth().Padding(8,0).VAlign(VAlign_Center)[SNew(STextBlock).Text(Txt(TEXT("权重")))]
						+ SHorizontalBox::Slot().AutoWidth()[SNew(SBox).WidthOverride(80)[Field(A,TEXT("weight"),true)]]
						+ SHorizontalBox::Slot().AutoWidth().Padding(10,0).VAlign(VAlign_Center)
							[SNew(SBox).MinDesiredWidth(60)[SNew(STextBlock).ColorAndOpacity(FLinearColor(.36f,.85f,.78f))
								.Text_Lambda([Item,A]{return Txt(Share(Item,A));})]]
						+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("移除候选"),[this,Item,J]{
							RemoveChoice(Item,J); Changed(); Refresh();
						})]);
				}
				else Row(TEXT("活动"),Field(A,TEXT("activityLabel")));
				Row(TEXT("执行能力"),AbilityPicker(A,Tags));
				TargetSettings(D,A);
			}
		}
		Row(TEXT(""),Button(TEXT("＋ 添加时段"),[this,D]{ AddTimeBlock(D); }));
		Form->AddSlot().Padding(0,14,0,6)[Title(TEXT("03   反应   /   从上到下，执行首条可用反应"))];
		TArray<FString> IDs=Strings(D,TEXT("reactionIds"));
		for (int32 I=0; I<IDs.Num(); ++I)
		{
			const FString Id=IDs[I];
			const bool Published=Catalog->GetObjectField(TEXT("library"))->HasField(Id);
			auto Move=[this,D,I](int32 Delta){
				auto A=Strings(D,TEXT("reactionIds"));
				if (!A.IsValidIndex(I+Delta)) return;
				A.Swap(I,I+Delta);
				Put(D,TEXT("reactionIds"),A); Changed(); Refresh();
			};
			Obj Rule=Library->GetObjectField(Id);
			Row(Id,SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1)[Check(Str(Rule,TEXT("displayName")),!Strings(Unit,TEXT("paused")).Contains(Id),[this,Id](bool On){
					auto A=Strings(Unit,TEXT("paused")); if (On) A.Remove(Id); else A.AddUnique(Id); Put(Unit,TEXT("paused"),A);})]
				+ SHorizontalBox::Slot().AutoWidth()[Button(Published?TEXT("复制调整"):EditingRule==Id?TEXT("收起"):TEXT("编辑"),
					[this,D,Id,Published]{
						if (Published) { AddReaction(D,Id); return; }
						EditingRule=EditingRule==Id?FString():Id;
						Refresh();
					})]
				+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("上移"),[Move]{Move(-1);})]
				+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("下移"),[Move]{Move(1);})]
				+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("移除"),[this,D,Id]{RemoveRule(D,Id);})]);
			auto Summary=[Rule](const TCHAR* FieldName){
				double Value=0;
				if (!Rule->TryGetNumberField(FieldName,Value) || Value<0 || Value>1440) return FString(TEXT("??"));
				const int32 Minute=static_cast<int32>(Value);
				return FString::Printf(TEXT("%02d:%02d"),Minute/60,Minute%60);
			};
			Row(Published?TEXT("公共反应"):TEXT("新反应"),SNew(STextBlock).AutoWrapText(true)
				.ToolTipText(Txt(AbilityTip(Str(Rule,TEXT("requiredAbility"))))).Text_Lambda([this,Rule,Summary]{
				const FString Words=Str(Rule,TEXT("dialogueText"));
				return Txt(Summary(TEXT("timeWindowStart"))+TEXT(" – ")+Summary(TEXT("timeWindowEnd"))+TEXT("   ·   ")+Criteria(Rule)+
					TEXT(" → ")+Str(Rule,TEXT("actionLabel"))+TEXT(" · ")+AbilityLabel(Str(Rule,TEXT("requiredAbility")))+TEXT(" · ")+
					(Str(Rule,TEXT("targetObject")).IsEmpty()?NPCQueryLabel(Rule):Str(Rule,TEXT("targetObject"))+TEXT(" · ")+SlotLabel(Rule))+
					(Words.IsEmpty()?FString():TEXT("   “")+Words+TEXT("”")));
			}));
			if (!Published && EditingRule==Id) EditRule(D,Rule,Tags);
		}
		Row(TEXT(""),Button(TEXT("＋ 新建反应"),[this,D]{AddReaction(D);}));
		TArray<FString> Choices;
		for (auto& Pair : Library->Values)
			if (!IDs.Contains(Pair.Key)) Choices.Add(Pair.Key+TEXT("   ")+Str(Pair.Value->AsObject(),TEXT("displayName")));
		Choices.Sort();
		if (Choices.Num()) Row(TEXT("公共反应库"),Choice(TEXT("＋ 挂载反应"),Choices,[this,D](FString S){
			auto A=Strings(D,TEXT("reactionIds")); A.AddUnique(S.Left(6)); Put(D,TEXT("reactionIds"),A); Changed(); Refresh();
		}));
	}
	void AddTimeBlock(const Obj& Draft)
	{
		Values Blocks=Draft->GetArrayField(TEXT("schedule"));
		Obj Item=MakeShared<FJsonObject>();
		Item->SetNumberField(TEXT("start"),0);
		Item->SetNumberField(TEXT("end"),1440);
		Item->SetStringField(TEXT("targetBinding"),TEXT(""));
		Item->SetStringField(TEXT("activityLabel"),TEXT("待命"));
		Item->SetBoolField(TEXT("useOwnerFilter"),false);
		Item->SetStringField(TEXT("requiredAbility"),TEXT("Ability.Wait"));
		Item->SetStringField(TEXT("targetObject"),TEXT(""));
		Blocks.Add(MakeShared<FJsonValueObject>(Item));
		Draft->SetArrayField(TEXT("schedule"),MoveTemp(Blocks));
		Changed();
		Refresh();
	}
	void Start(FString Action, bool bRevision=false)
	{
		if (Busy() || Reviewing!=bRevision || (Action!=TEXT("load") && !Unit)) return;
		if (bRevision)
		{
			if (Action!=TEXT("generate") || !Dialogue->HasInput()) return;
			if (Provider!=LastProvider || Provider==TEXT("mock"))
			{
				Note(TEXT("模型服务已切换。请返回编辑区换回原服务，或开始新对话。"),true);
				return;
			}
		}
		if (Action==TEXT("validate") || Action==TEXT("publish"))
		{
			int32 BlockNumber=0;
			for (const auto& Block : Unit->GetObjectField(TEXT("draft"))->GetArrayField(TEXT("schedule")))
			{
				++BlockNumber;
				for (const auto& Item : ScheduleChoices(Block->AsObject()))
				{
					if (!Str(Item,TEXT("targetObject")).IsEmpty() || !NPCQueryLabel(Item).IsEmpty()) continue;
					Note(FString::Printf(TEXT("时段 %d「%s」请选择目标类型。"),BlockNumber,*Str(Item,TEXT("activityLabel"))),true);
					return;
				}
			}
		}
		if (Action==TEXT("publish") && !EditMode())
		{
			Note(TEXT("请先结束 PIE 或模拟。"),true); return;
		}
		if (Action==TEXT("load") || Action==TEXT("generate"))
		{
			const FString Sync=UNPCVisualCatalog::SyncVisuals();
			if (Sync.StartsWith(TEXT("ERROR:"))) {Note(Sync,true); return;}
		}
		Op=Action;
		Obj Request=Unit?Decode(Encode(Unit)):MakeShared<FJsonObject>();
		Request->SetStringField(TEXT("op"),Op);
		if (Catalog) Request->SetStringField(TEXT("base"),Str(Catalog,TEXT("batch")));
		if (Op==TEXT("generate"))
		{
			if (bRevision)
			{
				if (!Dialogue->Prepare(Request.ToSharedRef())) return;
			}
			else
			{
				const FString Input=Prompt->GetText().ToString().TrimStartAndEnd();
				if (Input.IsEmpty()) { Note(TEXT("请先输入人物设定。"),true); return; }
				Request->SetStringField(TEXT("prompt"),Input);
			}
			Request->SetStringField(TEXT("provider"),Provider);
			Request->SetStringField(TEXT("faction"),Str(Unit->GetObjectField(TEXT("draft")),TEXT("faction")));
		}
		const FString Root=Project()/TEXT("Tools/EcoForge_Pipeline");
		FString Python=FPlatformMisc::GetEnvironmentVariable(TEXT("ECOFORGE_PYTHON"));
		if (Python.IsEmpty()) Python=Root/TEXT(".venv/Scripts/python.exe");
		if (!FPaths::FileExists(Python))
		{
			Note(TEXT("找不到项目 Python 虚拟环境，请配置 ECOFORGE_PYTHON 后重启编辑器。"),true); return;
		}
		Job=FGuid::NewGuid().ToString(EGuidFormats::Digits);
		const FString Dir=JobDir(Job);
		if (!IFileManager::Get().MakeDirectory(*Dir,true) ||
			!FFileHelper::SaveStringToFile(Encode(Request),*(Dir/TEXT("request.json")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
		{
			Note(TEXT("无法写入 Saved/NPCStudio。"),true); return;
		}
		const FString Args=FString::Printf(TEXT("-B -X utf8 \"%s\" \"%s\""),*(Root/TEXT("editor_studio.py")),*Dir);
		Proc=FPlatformProcess::CreateProc(*Python,*Args,false,true,true,nullptr,0,*Root,nullptr);
		if (!Busy()) { Note(TEXT("Python 启动失败。"),true); return; }
		bContinuing=bRevision;
		Note(bRevision?TEXT("正在修改上一版方案，当前编辑内容保留…"):
			Op==TEXT("generate")?TEXT("生成并校验中，请稍候…"):TEXT("正在读取并校验数据…"));
		RegisterActiveTimer(.12f,FWidgetActiveTimerDelegate::CreateSP(this,&SStudio::Poll));
	}
	EActiveTimerReturnType Poll(double, float)
	{
		if (FPlatformProcess::IsProcRunning(Proc))
		{
			if (Op==TEXT("generate") && FPaths::FileExists(JobDir(Job)/TEXT("reviewing")))
				Note(TEXT("生成已完成，正在用独立会话逐项复评…"));
			return EActiveTimerReturnType::Continue;
		}
		int32 Code=-1;
		FPlatformProcess::GetProcReturnCode(Proc,&Code);
		FPlatformProcess::CloseProc(Proc);
		Proc.Reset();
		const FString Dir=JobDir(Job);
		Obj Result=Read(Dir/TEXT("response.json"));
		if (Code!=0 || !Result) Note(TEXT("工作进程未返回数据，请检查 Python 环境及依赖。"),true);
		else if (Op==TEXT("generate") && Result->HasTypedField<EJson::Object>(TEXT("reply")))
		{
			if (bContinuing && !Result->HasTypedField<EJson::Object>(TEXT("conversation")))
			{
				Note(TEXT("续改未返回对话记录，已保留上一版和补充内容。"),true);
				return EActiveTimerReturnType::Stop;
			}
			if (!bContinuing)
			{
				LastPrompt=Prompt->GetText().ToString().TrimStartAndEnd();
				LastProvider=Provider;
			}
			LastResponse=Result;
			if (Result->HasTypedField<EJson::Object>(TEXT("visualMeshes")))
				Catalog->SetObjectField(TEXT("visualMeshes"),Result->GetObjectField(TEXT("visualMeshes")));
			ShowResponse(true);
		}
		else if (!Result->GetBoolField(TEXT("ok"))) Note(Str(Result,TEXT("error")),true);
		else if (Op==TEXT("load"))
		{
			Catalog=Result; List();
			auto Items=Catalog->GetArrayField(TEXT("roster"));
			Obj Selected=Items[0]->AsObject();
			const FString Previous=Unit?Str(Unit,TEXT("id")):FString();
			for (auto& Entry : Items) if (Str(Entry->AsObject(),TEXT("id"))==Previous) Selected=Entry->AsObject();
			Select(Selected,false);
			if (!LastPublished.IsEmpty()) { Note(LastPublished); LastPublished.Reset(); }
			else Note(FString::Printf(TEXT("已载入 %d 个定义  ·  %s  ·  mock 为离线模板"),Items.Num(),*Str(Catalog,TEXT("batch"))));
		}
		else if (Op==TEXT("generate"))
		{
			Note(TEXT("缺少需求回复，未替换草稿。请检查工作进程版本。"),true);
		}
		else if (Op==TEXT("validate"))
		{
			Note(TEXT("配置校验通过  ·  未写入 UE  ·  仅检查数据规则，不验证需求是否满足  ")+FString::Join(Strings(Result,TEXT("warnings")),TEXT(" / ")));
		}
		else
		{
			FString Message;
			if (!Apply(Job,Str(Result,TEXT("batch")),Message))
			{
				Note(Message,true);
				// Keep only failed import diagnostics and recovery data.
				return EActiveTimerReturnType::Stop;
			}
			Dirty=false; LastPublished=Message;
		}
		IFileManager::Get().DeleteDirectory(*Dir,false,true);
		if (!LastPublished.IsEmpty() && Op!=TEXT("load")) Start(TEXT("load"));
		return EActiveTimerReturnType::Stop;
	}
};
}

class FEcoForgeNPCStudioModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		if (IsRunningCommandlet()) return;
		TownDefinitions::Start();
		UTownCatalogBuilder::Start();
		TownObjectPicker::Start();
		TownViewport::Start();
		AbilityStudio::Register();
		FGlobalTabmanager::Get()->RegisterNomadTabSpawner(NPCStudio::TabId,
			FOnSpawnTab::CreateLambda([](const FSpawnTabArgs&){
				TSharedRef<NPCStudio::SStudio> Studio=SNew(NPCStudio::SStudio);
				return SNew(SDockTab).TabRole(ETabRole::NomadTab)
					.OnCanCloseTab(SDockTab::FCanCloseTab::CreateSP(Studio,&NPCStudio::SStudio::CanClose))[Studio];
			})).SetDisplayName(FText::FromString(TEXT("NPC Studio")))
			.SetGroup(WorkspaceMenu::GetMenuStructure().GetToolsCategory())
			.SetIcon(FSlateIcon(FAppStyle::GetAppStyleSetName(),"ClassIcon.Character"));
	}
	virtual void ShutdownModule() override
	{
		TownViewport::Stop();
		if (!IsRunningCommandlet()) TownObjectPicker::Stop();
		UTownCatalogBuilder::Stop();
		TownDefinitions::Stop();
		if (!IsRunningCommandlet()) AbilityStudio::Unregister();
		if (!IsRunningCommandlet()) FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(NPCStudio::TabId);
	}
};
IMPLEMENT_MODULE(FEcoForgeNPCStudioModule, EcoForgeNPCStudio)

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Tests/AutomationCommon.h"
#include "ImageUtils.h"
#include "Framework/Application/SlateApplication.h"
#include "EngineUtils.h"
#include "Engine/DataTable.h"
#include "GameFramework/WorldSettings.h"

namespace NPCStudio
{
class FStudioCheck : public IAutomationLatentCommand
{
	FAutomationTestBase* Test;
	TSharedPtr<SDockTab> Tab;
	TSharedPtr<SWindow> PreviewWindow;
	TSharedPtr<SStudio> Panel;
	Obj OfflineSample;
	int32 Step=0;
	double Timeout=0, ReadyAt=0;
	int32 PreviewStep=0, RenderFrames=0;
	TSharedPtr<SComboButton> AbilityMenu;
	static void CollectTagged(const Widget& Root,FName Tag,TArray<Widget>& Matches)
	{
		if (Root->GetTag()==Tag) Matches.Add(Root);
		auto* Children=Root->GetChildren();
		for (int32 I=0;I<Children->Num();++I) CollectTagged(Children->GetChildAt(I),Tag,Matches);
	}
	TArray<Widget> Transfers() const
	{
		TArray<Widget> Matches;
		CollectTagged(Panel->ResponseBox.ToSharedRef(),TEXT("NPCStudioTransferAbility"),Matches);
		return Matches;
	}
	void CheckHandoff()
	{
		// A fresh unattended test process may restore an empty tab from the editor layout.
		// Keep interactive sessions untouched, including hand-written ability prompts.
		const FName AbilityTabId(TEXT("EcoForgeAbilityStudio"));
		auto Manager=FGlobalTabmanager::Get();
		const bool Restored=Manager->FindExistingLiveTab(AbilityTabId).IsValid();
		if (Restored && !FApp::IsUnattended())
		{
			Test->AddWarning(TEXT("Existing Ability Studio tab left intact. Skipped transfer clicks."));
			return;
		}
		auto Buttons=Transfers();
		if (!Test->TestEqual(TEXT("Separate action per ability"),Buttons.Num(),2)) return;
		Panel->Prompt->SetText(Txt(TEXT("后来输入的整段人物要求")));
		StaticCastSharedRef<SButton>(Buttons[1])->SimulateClick();
		auto AbilityTab=Manager->FindExistingLiveTab(AbilityTabId);
		if (!Test->TestTrue(TEXT("Transfer opens Ability Studio"),AbilityTab.IsValid())) return;
		TArray<Widget> Fields;
		CollectTagged(AbilityTab->GetContent(),TEXT("AbilityStudioPrompt"),Fields);
		if (Test->TestEqual(TEXT("One ability prompt"),Fields.Num(),1))
		{
			const auto Field=StaticCastSharedRef<SMultiLineEditableText>(Fields[0]);
			Test->TestEqual(TEXT("Only selected action, target and timing transferred"),Field->GetText().ToString(),
				FString(TEXT("「眩晕后喝酒」使老铁匠眩晕 5 秒，随后由施放者前往酒馆入座喝酒。")));
			StaticCastSharedRef<SButton>(Buttons[0])->SimulateClick();
			Test->TestEqual(TEXT("Selecting another ability replaces the brief"),Field->GetText().ToString(),
				FString(TEXT("「隐身」让施放者隐身 10 秒。")));
			Field->SetText(Txt(TEXT("手写的能力描述")));
			Panel->OpenAbilities();
			Test->TestEqual(TEXT("Plain toolbar never sends the NPC prompt"),Field->GetText().ToString(),FString(TEXT("手写的能力描述")));
			Test->TestTrue(TEXT("NPC preview still open"),Panel->Reviewing && !Panel->Pending);
			Test->AddInfo(TEXT("Exercised both ability handoff buttons and the plain toolbar entry."));
		}
		if (!Restored) AbilityTab->RequestCloseTab();
	}
	static TSharedPtr<SComboButton> FindAbilityMenu(const Widget& Root)
	{
		if (Root->GetType()=="SComboButton" && Root->GetTag()=="NPCStudioAbilityPicker")
			return StaticCastSharedRef<SComboButton>(Root);
		auto* Children=Root->GetChildren();
		for (int32 I=0; I<Children->Num(); ++I)
			if (auto Result=FindAbilityMenu(Children->GetChildAt(I))) return Result;
		return nullptr;
	}
	void CheckBehaviorReport()
	{
		const Obj Copy=Decode(Encode(Panel->Catalog->GetObjectField(TEXT("blank"))));
		const Obj Character=Copy->GetObjectField(TEXT("draft"));
		const auto& Blocks=Character->GetArrayField(TEXT("schedule"));
		if (!Test->TestTrue(TEXT("Test has schedule data"),Blocks.Num()>=2)) return;
		const Obj Block=Blocks[0]->AsObject();
		const Obj Night=Blocks.Last()->AsObject();
		Night->SetNumberField(TEXT("start"),1260);
		Night->SetNumberField(TEXT("end"),360);
		Night->SetStringField(TEXT("targetBinding"),TEXT("HomeBed"));
		Night->SetStringField(TEXT("requiredAbility"),TEXT("Ability.Interact"));
		Night->SetStringField(TEXT("targetObject"),TEXT("Interact.Bed"));
		Block->SetStringField(TEXT("activityLabel"),TEXT("假装巡逻"));
		Block->SetStringField(TEXT("requiredAbility"),TEXT("Ability.Move"));
		Block->SetNumberField(TEXT("weight"),7);
		Block->SetBoolField(TEXT("oncePerSlot"),true);
		Block->SetBoolField(TEXT("startNextOnSuccess"),true);
		AppendChoice(Block);
		const auto Alt=ScheduleChoices(Block).Last();
		Alt->SetNumberField(TEXT("weight"),3);
		Alt->SetStringField(TEXT("requiredAbility"),TEXT("Ability.Patrol"));
		Put(Character,TEXT("specialAbilities"),{TEXT("Ability.Patrol")});
		const auto Before=Encode(Copy);
		auto Read=[&](){
			const auto Preview=Panel->DescribeUnit(Copy,Panel->Library,TEXT("离线测试"));
			return FString::JoinBy(Preview.Lines,TEXT("\n"),[](const auto& L){return L.Title+L.Body;});
		};
		const auto Preview=Read();
		Test->TestTrue(TEXT("Use data and program, not the activity's name"),Preview.Contains(TEXT("前往一个点")) &&
			Preview.Contains(TEXT("PatrolPoint")) && Preview.Contains(TEXT("70.0%")) && Preview.Contains(TEXT("30.0%")) &&
			Preview.Contains(TEXT("每时段一次")) && Preview.Contains(TEXT("次日")) && Preview.Contains(TEXT("HomeBed")));
		Test->TestTrue(TEXT("Preview identifies early continuation and its real target"),
			Preview.Contains(TEXT("成功后 · 提前执行")) && Preview.Contains(Str(Night,TEXT("activityLabel"))));
		Test->TestEqual(TEXT("Reading a preview is side effect free"),Encode(Copy),Before);
		SetSingle(Night,true);
		Test->TestTrue(TEXT("A second single slot cannot be pre-started"),Read().Contains(TEXT("提前接续需要")));
		SetSingle(Night,false);
		Block->SetStringField(TEXT("start"),TEXT(""));
		Block->SetStringField(TEXT("weight"),TEXT("-"));
		Put(Character,TEXT("specialAbilities"),{});
		const auto Invalid=Read();
		Test->TestTrue(TEXT("Live incomplete fields never become valid zeroes"),Invalid.Contains(TEXT("时段无效")) &&
			Invalid.Contains(TEXT("权重须为正整数")) && Invalid.Contains(TEXT("未授予")));
	}
	void CheckBindingsAndAbilities()
	{
		Test->TestTrue(TEXT("Selector includes a localized action, its stored tag and use"),
			Panel->AbilityLine(TEXT("Ability.Patrol")).Contains(TEXT("多点巡逻 · Ability.Patrol")) &&
			Panel->AbilityLine(TEXT("Ability.Patrol")).Contains(TEXT("散步")) &&
			Panel->AbilityLine(TEXT("Ability.Move")).Contains(TEXT("定点移动")));
		FNPCAbilityDefinitionRow Custom;
		auto& Action=Custom.Steps.AddDefaulted_GetRef();
		Action.Op="Wait";
		Action.Seconds=5;
		Test->TestTrue(TEXT("Unknown combo gets a step summary"),
			DescribeAbility(TEXT("Ability.FutureCombo"),&Custom).Summary.Contains(TEXT("等待 5 秒")));
		Custom.DisplayName=TEXT("稍作休息");
		Custom.Description=TEXT("在原地等候。\n不要占用工位。");
		const FString Future=TEXT("Ability.FutureCombo");
		Panel->AbilityText.Add(Future,DescribeAbility(Future,&Custom));
		Test->TestTrue(TEXT("Selector shows name and first line, tooltip retains notes and actual steps"),
			Panel->AbilityLine(Future).Contains(TEXT("稍作休息 · Ability.FutureCombo")) &&
			Panel->AbilityLine(Future).Contains(TEXT("在原地等候。")) &&
			!Panel->AbilityLine(Future).Contains(TEXT("不要占用工位")) &&
			Panel->AbilityTip(Future).Contains(Custom.Description) && Panel->AbilityTip(Future).Contains(TEXT("等待 5 秒")));
		Panel->AbilityText.Remove(Future);

		Panel->Select(Panel->Catalog->GetObjectField(TEXT("blank")),true);
		const Obj D=Panel->Unit->GetObjectField(TEXT("draft"));
		const auto& Days=D->GetArrayField(TEXT("schedule"));
		if (!Test->TestTrue(TEXT("Draft has day and night activities"),Days.Num()>=2)) return;
		const Obj Work=Days[0]->AsObject(), Bed=Days.Last()->AsObject();
		CheckBehaviorReport();
		Test->TestFalse(TEXT("New blocks default to continuous execution"),OncePerSlot(Work));
		const Obj TestBlock=Decode(Encode(Work));
		SetSingle(TestBlock,true);
		TestBlock->SetBoolField(TEXT("startNextOnSuccess"),true);
		AppendChoice(TestBlock);
		Test->TestFalse(TEXT("Only the time block owns continuation"),ScheduleChoices(TestBlock).Last()->HasField(TEXT("startNextOnSuccess")));
		Test->TestFalse(TEXT("Only the time block owns the switch"),ScheduleChoices(TestBlock).Last()->HasField(TEXT("oncePerSlot")));
		RemoveChoice(TestBlock,0);
		Test->TestTrue(TEXT("Promotion preserves the time block switch"),OncePerSlot(TestBlock) && StartsNext(TestBlock));
		SetSingle(TestBlock,false);
		Test->TestFalse(TEXT("Turning off once clears continuation"),TestBlock->HasField(TEXT("startNextOnSuccess")));
		TestBlock->SetStringField(TEXT("requiredAbility"),Future);
		Action.Op="FindNPC"; Action.Arg=TEXT("100001"); Action.Seconds=0;
		Panel->AbilityText.Add(Future,DescribeAbility(Future,&Custom));
		Test->TestTrue(TEXT("A lookup program identifies the NPC without an object"),Panel->NPCQueryLabel(TestBlock).Contains(TEXT("100001")));
		const Obj TestReaction=MakeShared<FJsonObject>();
		TestReaction->SetStringField(TEXT("requiredAbility"),Future);
		Action.Op="Gesture"; Action.Arg=TEXT("Bow"); Action.Seconds=1;
		Panel->AbilityText.Add(Future,DescribeAbility(Future,&Custom));
		Test->TestFalse(TEXT("Standalone performances also work in reactions"),Panel->NPCQueryLabel(TestReaction).IsEmpty());
		Panel->AbilityText.Remove(Future);
		Work->SetStringField(TEXT("targetObject"),TEXT("Interact.Forge"));
		Work->SetStringField(TEXT("targetBinding"),TEXT("WorkForge"));
		Bed->SetStringField(TEXT("targetObject"),TEXT("Interact.Bed"));
		Bed->SetStringField(TEXT("targetBinding"),TEXT("HomeBed"));
		AppendChoice(Bed);
		const Obj Nap=ScheduleChoices(Bed).Last();
		Nap->SetStringField(TEXT("activityLabel"),Str(Bed,TEXT("activityLabel")));
		Panel->CommitBinding(D,Nap,TEXT("workforge"));
		Test->TestTrue(TEXT("A different object type cannot reuse the same name"),
			Panel->Failed && !Panel->Dirty && SStudio::SlotOf(Nap)==TEXT("HomeBed"));
		const auto Names=Panel->BindingNames(D,TEXT("Interact.Bed"));
		Test->TestTrue(TEXT("Shared status counts references, including identical activity labels"),
			Names.Compatible.FindRef("HomeBed").Label().StartsWith(TEXT("2 项共用")));
		for (const TCHAR* Invalid : {TEXT(""),TEXT("None"),TEXT("Bed"),TEXT("Interact.Bed"),TEXT("bad/path"),TEXT("33613942D38743BEA214CC889ED21994")})
			Test->TestFalse(TEXT("Reserved or invalid slot rejected"),Names.Error(Invalid,TEXT("Interact.Bed")).IsEmpty());
		Panel->CommitBinding(D,Bed,TEXT("HomeBed222"));
		Panel->CommitBinding(D,Nap,TEXT("HomeBed111"));
		const auto Split=Panel->BindingNames(D,TEXT("Interact.Bed"));
		for (const FName Name : {FName("HomeBed222"), FName("HomeBed111")})
		{
			const auto* Use=Split.Compatible.Find(Name);
			Test->TestTrue(TEXT("Two same-type choices with different names are independent"),
				Use && Use->Label()==TEXT("独立绑定") && Use->Sources.Num()==1);
		}
		Panel->CommitBinding(D,Bed,TEXT("HomeBed"));
		Panel->CommitBinding(D,Nap,TEXT("  铁匠备用床  "));
		Test->TestTrue(TEXT("Naming an alternative detaches only this reference"),
			Panel->Dirty && !Panel->Failed && SStudio::SlotOf(Nap)==TEXT("铁匠备用床") && SStudio::SlotOf(Bed)==TEXT("HomeBed"));
		Panel->AddReaction(D);
		const Obj Rule=Panel->Library->GetObjectField(Panel->EditingRule);
		Panel->CommitBinding(D,Rule,TEXT("铁匠备用床"));
		Test->TestTrue(TEXT("Draft reaction can share an alternative's binding"),
			Panel->BindingNames(D,TEXT("Interact.Bed")).Compatible.FindRef(FName(TEXT("铁匠备用床"))).Label().Contains(TEXT("下雨回屋")));
		Panel->CommitBinding(D,Nap,TEXT("homebed"));
		Test->TestTrue(TEXT("Rejoin by name keeps existing spelling and independent reaction"),
			SStudio::SlotOf(Nap).Equals(TEXT("HomeBed"),ESearchCase::CaseSensitive) && SStudio::SlotOf(Rule)==TEXT("铁匠备用床"));
		Panel->AddTimeBlock(D);
		const Obj NewBlock=D->GetArrayField(TEXT("schedule")).Last()->AsObject();
		Test->TestTrue(TEXT("New time blocks require an explicit target and leave previous activities intact"),
			Str(NewBlock,TEXT("targetObject")).IsEmpty() && Str(Bed,TEXT("targetObject"))==TEXT("Interact.Bed"));
		Panel->Start(TEXT("validate"));
		Test->TestTrue(TEXT("Missing target reports the block before starting a job"),
			Panel->Failed && !Panel->Busy() && Panel->Status.Contains(TEXT("请选择目标类型")));
	}
	void Snapshot(const Widget& Target, const TCHAR* File)
	{
		TArray<FColor> Pixels;
		FIntVector Size;
		if (!Test->TestTrue(TEXT("Slate preview rendered"), FSlateApplication::Get().TakeScreenshot(Target,Pixels,Size))) return;
		for (auto& Pixel : Pixels) Pixel.A=255;
		TArray64<uint8> Bytes;
		FImageUtils::PNGCompressImageArray(Size.X,Size.Y,Pixels,Bytes);
		Test->TestTrue(TEXT("Saved Studio screenshot"),FFileHelper::SaveArrayToFile(Bytes,*(FPaths::ProjectLogDir()/File)));
	}
public:
	explicit FStudioCheck(FAutomationTestBase* InTest) : Test(InTest) {}
	bool Finish()
	{
		if (Panel)
		{
			Test->AddInfo(Panel->Status);
			// Only this test's own tab is used. Never prompt to discard its mock draft.
			Panel->Dirty=false;
			Panel->Pending=false;
		}
		if (Tab) Tab->RequestCloseTab();
		if (PreviewWindow) PreviewWindow->RequestDestroyWindow();
		return true;
	}
	virtual bool Update() override
	{
		if (!Step)
		{
			if (FParse::Param(FCommandLine::Get(),TEXT("StudioScreenshots")))
			{
				// Isolate screenshot fixtures from any restored editor tab and its edits.
				PreviewWindow=SNew(SWindow).Title(Txt(TEXT("NPC Studio"))).ClientSize(FVector2D(1320,800))
					[SAssignNew(Panel,SStudio)];
				FSlateApplication::Get().AddWindow(PreviewWindow.ToSharedRef());
			}
			else
			{
				Tab=FGlobalTabmanager::Get()->TryInvokeTab(TabId);
				if (!Test->TestTrue(TEXT("Native NPC Studio tab opens"),Tab.IsValid())) return true;
				Panel=StaticCastSharedRef<SStudio>(Tab->GetContent());
			}
			Timeout=FPlatformTime::Seconds()+70.;
			++Step;
			return false;
		}
		if (FPlatformTime::Seconds()>Timeout) { Test->AddError(TEXT("Studio timed out")); return Finish(); }
		if (Panel->Busy()) return false;
		if (Panel->Failed || !Panel->Unit) { Test->AddError(Panel->Status); return Finish(); }
		if (Step==1)
		{
			const Obj Draft=Panel->Unit->GetObjectField(TEXT("draft"));
			const auto Presets=Strings(Panel->Catalog,TEXT("visuals"));
			if (!Test->TestTrue(TEXT("Model options"), Presets.Num()>1)) return Finish();
			if (FParse::Param(FCommandLine::Get(),TEXT("StudioScreenshots")))
			{
				if (FPlatformTime::Seconds()<ReadyAt) return false;
				if (PreviewStep==0)
				{
					ReadyAt=FPlatformTime::Seconds()+1.;
					++PreviewStep;
					return false;
				}
				if (PreviewStep==1)
				{
					if (!Panel->bPreviewEditing && !AbilityMenu.IsValid())
					{
						Panel->bPreviewEditing=true;
						Panel->Behavior->Refresh(true);
						ReadyAt=FPlatformTime::Seconds()+.6;
						return false;
					}
					if (Panel->bPreviewEditing)
					{
						Snapshot(Panel.ToSharedRef(),TEXT("Studio-Behavior.png"));
						Panel->bPreviewEditing=false;
					}
					if (!AbilityMenu)
					{
						Snapshot(Panel.ToSharedRef(),TEXT("Studio-Identity.png"));
						AbilityMenu=FindAbilityMenu(Panel->Form.ToSharedRef());
						if (!Test->TestTrue(TEXT("Found ability dropdown"),AbilityMenu.IsValid())) return Finish();
						AbilityMenu->SetIsOpen(true);
						ReadyAt=FPlatformTime::Seconds()+.6;
						return false;
					}
					if (auto Window=AbilityMenu->GetMenuWindow()) Snapshot(Window.ToSharedRef(),TEXT("Studio-Abilities.png"));
					else { Test->AddError(TEXT("Ability menu did not open")); return Finish(); }
					AbilityMenu->SetIsOpen(false);
					AbilityMenu.Reset();
					Panel->PresetButton->SetIsOpen(true);
					ReadyAt=FPlatformTime::Seconds()+3.;
					++PreviewStep;
					return false;
				}
				if (PreviewStep==2)
				{
					if (++RenderFrames<90) return false;
					if (auto Window=Panel->PresetButton->GetMenuWindow()) Snapshot(Window.ToSharedRef(),TEXT("Studio-Models.png"));
					else { Test->AddError(TEXT("Preset menu did not open")); return Finish(); }
					Panel->ModelSearch->SetText(Txt(TEXT("Knight")));
					ReadyAt=FPlatformTime::Seconds()+1.;
					++PreviewStep;
					return false;
				}
				if (PreviewStep==3)
				{
					if (auto Window=Panel->PresetButton->GetMenuWindow()) Snapshot(Window.ToSharedRef(),TEXT("Studio-Imported.png"));
					Panel->PresetButton->SetIsOpen(false);
					PreviewWindow->Resize(FVector2D(780,720));
					ReadyAt=FPlatformTime::Seconds()+.6;
					++PreviewStep;
					return false;
				}
				if (PreviewStep==4)
				{
					Snapshot(Panel.ToSharedRef(),TEXT("Studio-Narrow.png"));
					Panel->Form->SetScrollOffset(480.f);
					ReadyAt=FPlatformTime::Seconds()+.6;
					++PreviewStep;
					return false;
				}
				if (PreviewStep==5)
				{
					Snapshot(Panel.ToSharedRef(),TEXT("Studio-TargetModes.png"));
					// Show two independent bed names on an isolated copy of the showcase schedule.
					Panel->Unit=Decode(Encode(Panel->Unit));
					const auto& Rows=Panel->Unit->GetObjectField(TEXT("draft"))->GetArrayField(TEXT("schedule"));
					++PreviewStep;
					if (Rows.Num()>=2 && SStudio::SlotOf(Rows[0]->AsObject())==TEXT("HomeBed") &&
						SStudio::SlotOf(Rows.Last()->AsObject())==TEXT("HomeBed"))
					{
						Rows[0]->AsObject()->SetStringField(TEXT("targetBinding"),TEXT("HomeBed222"));
						Rows.Last()->AsObject()->SetStringField(TEXT("targetBinding"),TEXT("HomeBed111"));
						Panel->Refresh();
						PreviewWindow->Resize(FVector2D(1260,1120));
						Panel->Form->SetScrollOffset(410.f);
						ReadyAt=FPlatformTime::Seconds()+.6;
						return false;
					}
				}
				if (PreviewStep==6)
				{
					const Obj Block=Panel->Unit->GetObjectField(TEXT("draft"))->GetArrayField(TEXT("schedule"))[0]->AsObject();
					if (SStudio::SlotOf(Block)==TEXT("HomeBed222"))
						Snapshot(Panel.ToSharedRef(),TEXT("Studio-SeparateBindings.png"));
					Block->RemoveField(TEXT("alternatives"));
					Block->SetBoolField(TEXT("oncePerSlot"),true);
					AppendChoice(Block);
					Block->SetNumberField(TEXT("weight"),7);
					Block->SetStringField(TEXT("activityLabel"),TEXT("酒馆喝酒"));
					Block->SetStringField(TEXT("requiredAbility"),TEXT("Ability.Interact"));
					Block->SetStringField(TEXT("targetObject"),TEXT("Interact.TavernSeat"));
					Block->SetStringField(TEXT("targetBinding"),TEXT(""));
					const Obj Alt=ScheduleChoices(Block)[1];
					Alt->SetStringField(TEXT("activityLabel"),TEXT("小镇散步"));
					Alt->SetStringField(TEXT("requiredAbility"),TEXT("Ability.Patrol"));
					Alt->SetStringField(TEXT("targetObject"),TEXT("World.WalkPoint.Town"));
					Alt->SetStringField(TEXT("targetBinding"),TEXT(""));
					Alt->SetNumberField(TEXT("weight"),3);
					Test->TestEqual(TEXT("Primary live share"),Share(Block,Block),FString(TEXT("70.0%")));
					Test->TestEqual(TEXT("Alternative live share"),Share(Block,Alt),FString(TEXT("30.0%")));
					Panel->Refresh();
					Panel->Form->SetScrollOffset(390.f);
					PreviewWindow->Resize(FVector2D(980,800));
					ReadyAt=FPlatformTime::Seconds()+.8;
					++PreviewStep;
					return false;
				}
				Snapshot(Panel.ToSharedRef(),TEXT("Studio-Weighted.png"));
				const Obj Block=Draft->GetArrayField(TEXT("schedule"))[0]->AsObject();
				Block->SetStringField(TEXT("targetScope"),TEXT("HomePlace"));
				ScheduleChoices(Block)[1]->RemoveField(TEXT("targetScope"));
				RemoveChoice(Block,0);
				Test->TestFalse(TEXT("Promoted choice inherits its own scope"), Block->HasField(TEXT("targetScope")));
				Test->TestTrue(TEXT("Promote alternative to a single activity"),
					Str(Block,TEXT("activityLabel"))==TEXT("小镇散步") && !Block->HasField(TEXT("weight")) &&
					!Block->HasField(TEXT("alternatives")));
				Panel->Refresh();
			}
			Test->TestFalse(TEXT("Viewing does not change draft"),Panel->Dirty);
			const FString NewPreset=Presets[0]==Str(Draft,TEXT("visualPreset"))?Presets[1]:Presets[0];
			Panel->ChoosePreset(Draft,NewPreset);
			Test->TestTrue(TEXT("Choose model without publishing"),Panel->Dirty && Str(Draft,TEXT("visualPreset"))==NewPreset);
			Panel->HexField->SetText(Txt(TEXT("#G00000")));
			Test->TestTrue(TEXT("Invalid color has no swatch"),SStudio::Swatch(Draft).A==0.f);
			Panel->CommitColor(Draft,FLinearColor::FromSRGBColor(FColor(98,138,105)));
			Test->TestTrue(TEXT("Picker sRGB round trip"), Panel->HexField->GetText().ToString()==TEXT("#628A69") &&
				SStudio::Swatch(Draft).ToFColorSRGB()==FColor(98,138,105));
			Test->TestEqual(TEXT("All special abilities share a wrap box"), Panel->AbilityOptions->GetChildren()->Num(),
				Strings(Panel->Catalog,TEXT("abilities")).Num());
			if (!Strings(Draft,TEXT("specialAbilities")).Contains(TEXT("Ability.Disguise")))
			{
				const auto Before = Draft->GetArrayField(TEXT("abilityParameters")).Num();
				Panel->SetGrant(Draft,TEXT("Ability.Disguise"),true);
				const auto& Params = Draft->GetArrayField(TEXT("abilityParameters"));
				Test->TestTrue(TEXT("Checking disguise expands its faction picker"), Params.Num()==Before+1 &&
					Str(Params.Last()->AsObject(),TEXT("key"))==TEXT("TargetFaction"));
				Panel->SetGrant(Draft,TEXT("Ability.Disguise"),false);
				Test->TestEqual(TEXT("Removing disguise clears its parameters"),Draft->GetArrayField(TEXT("abilityParameters")).Num(),Before);
			}
			const auto OldIDs=Strings(Draft,TEXT("reactionIds"));
			if (!OldIDs.IsEmpty())
			{
				const FString Source=OldIDs[0];
				const FString Before=Encode(Panel->Library->GetObjectField(Source));
				Panel->AddReaction(Draft,Source);
				const FString Copy=Panel->EditingRule;
				auto Rule=Panel->Library->GetObjectField(Copy);
				Rule->SetStringField(TEXT("extraCondition"),TEXT("OutsideArea"));
				Rule->SetStringField(TEXT("extraValue"),TEXT("Area.Town"));
				Panel->Refresh();
				Test->TestTrue(TEXT("Copy keeps priority, links draft and isolates original"),
					Copy!=Source && Strings(Draft,TEXT("reactionIds"))[0]==Copy &&
					Encode(Panel->Catalog->GetObjectField(TEXT("library"))->GetObjectField(Source))==Before &&
					Draft->GetArrayField(TEXT("customReactions"))[0]->AsObject()==Rule && Panel->Criteria(Rule).Contains(TEXT("Area.Town")));
				Panel->RemoveRule(Draft,Copy);
			}
			Panel->AddReaction(Draft);
			Test->TestEqual(TEXT("New reaction uses one draft"),Draft->GetArrayField(TEXT("customReactions")).Num(),1);
			const FString Added=Panel->EditingRule;
			Panel->RemoveRule(Draft,Added);
			Test->TestTrue(TEXT("Removed draft leaves no orphan"),Draft->GetArrayField(TEXT("customReactions")).IsEmpty() &&
				!Panel->Library->HasField(Added));
			CheckBindingsAndAbilities();
			Panel->Select(Panel->Catalog->GetObjectField(TEXT("blank")),true);
			Panel->Provider=TEXT("mock");
			Panel->Prompt->SetText(Txt(TEXT("新增一名住客")));
			Panel->Start(TEXT("generate"));
		}
		else if (Step==2)
		{
			if (!Test->TestTrue(TEXT("Template awaits approval"),Panel->Pending && !Panel->Dirty)) return Finish();
			if (PreviewWindow && PreviewStep<10)
			{
				PreviewStep=10;
				PreviewWindow->Resize(FVector2D(1450,920));
				ReadyAt=FPlatformTime::Seconds()+.7;
				return false;
			}
			if (PreviewWindow && FPlatformTime::Seconds()<ReadyAt) return false;
			if (PreviewWindow && PreviewStep==10)
			{
				Snapshot(Panel.ToSharedRef(),TEXT("Studio-Candidate.png"));
				OfflineSample=Panel->LastResponse;
				Panel->LastResponse=Decode(Encode(OfflineSample));
				Panel->LastResponse->SetStringField(TEXT("selfStatus"),TEXT("full"));
				Panel->LastResponse->SetObjectField(TEXT("reply"),Decode(TEXT(R"({
					"status":"full","satisfied":["已建立一名住客。","休息时选择自己的床铺。"],
					"gaps":[],"alternatives":[],"checks":[],"missingAbilities":[]})")));
				Panel->LastResponse->SetObjectField(TEXT("independentReview"),Decode(TEXT(R"({
					"status":"conditional","items":[
					{"number":1,"requirement":"新增一名住客","verdict":"met","evidence":["身份与授予"],"reason":"创建了独立角色，真实阵营为 Town。"},
					{"number":2,"requirement":"休息时睡自己的床","verdict":"external","evidence":["时段1","时段4"],"reason":"使用 HomeBed 绑定。请确认对应 Spawner 已选择实际床位。"}]})")));
				Panel->LastPrompt=TEXT("新增一名住客，休息时睡自己的床。");
				Panel->Prompt->SetText(Txt(Panel->LastPrompt));
				Panel->ShowResponse(true);
				PreviewStep=11;
				ReadyAt=FPlatformTime::Seconds()+.5;
				return false;
			}
			if (PreviewWindow && OfflineSample)
			{
				Snapshot(Panel.ToSharedRef(),TEXT("Studio-Review.png"));
				Panel->LastResponse=OfflineSample;
				Panel->LastPrompt=TEXT("新增一名住客");
				Panel->Prompt->SetText(Txt(Panel->LastPrompt));
				Panel->ShowResponse(true);
			}
			Test->TestTrue(TEXT("Candidate is previewed with its own data"),Panel->HasPreview() &&
				Panel->BehaviorReport().Lines[0].Title.Contains(TEXT("待采用方案")) &&
				Panel->BehaviorReport().Lines[0].Body.Contains(Str(Panel->LastResponse->GetObjectField(TEXT("unit"))->GetObjectField(TEXT("draft")),TEXT("displayName"))));
			const Obj Previous=Panel->Unit;
			Panel->LeaveResponse(false);
			const Obj Reply=Panel->LastResponse->GetObjectField(TEXT("reply"));
			Reply->SetStringField(TEXT("status"),TEXT("partial"));
			Put(Reply,TEXT("gaps"),{TEXT("无法记录攻城开始一刻的位置")});
			Put(Reply,TEXT("alternatives"),{TEXT("持续判断当前区域")});
			Panel->Dirty=true;
			Panel->ShowResponse(true);
			Test->TestTrue(TEXT("Missing trigger alone has no ability transfer"),Transfers().IsEmpty());
			Reply->SetArrayField(TEXT("missingAbilities"),{
				MakeShared<FJsonValueObject>(Decode(TEXT(R"({"name":"眩晕","requirement":"使指定目标眩晕 5 秒。"})")))});
			Panel->ShowResponse(true);
			Test->TestEqual(TEXT("Partial reply offers ability without adopting"),Transfers().Num(),1);
			Panel->Start(TEXT("publish"));
			Test->TestTrue(TEXT("Preview blocks publication"),!Panel->Busy() && Panel->Pending);
			Panel->LeaveResponse(true);
			Test->TestTrue(TEXT("Missing review fails closed"),Panel->Reviewing && !Panel->bMayAdopt && Panel->Unit==Previous);
			Panel->LeaveResponse(false);
			Test->TestTrue(TEXT("Reject keeps unsaved draft and prompt"),Panel->Dirty && Panel->Unit==Previous &&
				Panel->Prompt->GetText().ToString()==TEXT("新增一名住客"));
			Panel->LastResponse->SetStringField(TEXT("selfStatus"),TEXT("partial"));
			auto Peer=Decode(TEXT(R"({"status":"passed","items":[{"number":1,"requirement":"新增一名住客",
				"verdict":"met","evidence":["身份与授予"],"reason":"已配置为访客。"}]})"));
			Panel->LastResponse->SetObjectField(TEXT("independentReview"),Peer);
			Panel->ShowResponse(true);
			Test->TestFalse(TEXT("Explicit self gaps still block"),Panel->bMayAdopt);
			Reply->SetStringField(TEXT("status"),TEXT("full"));
			Panel->LastResponse->SetStringField(TEXT("selfStatus"),TEXT("full"));
			Put(Reply,TEXT("gaps"),{}); Put(Reply,TEXT("alternatives"),{});
			Peer->SetStringField(TEXT("status"),TEXT("blocked"));
			Peer->GetArrayField(TEXT("items"))[0]->AsObject()->SetStringField(TEXT("verdict"),TEXT("unmet"));
			Panel->ShowResponse(true);
			Panel->LeaveResponse(true);
			Test->TestTrue(TEXT("Peer veto preserves the current NPC"),Panel->Reviewing && !Panel->bMayAdopt && Panel->Unit==Previous);
			Peer->SetStringField(TEXT("status"),TEXT("conditional"));
			Peer->GetArrayField(TEXT("items"))[0]->AsObject()->SetStringField(TEXT("verdict"),TEXT("external"));
			Panel->ShowResponse(true);
			Panel->LeaveResponse(true);
			Test->TestTrue(TEXT("Adopt replaces draft only"),Panel->Dirty && Panel->Unit!=Previous);
			Panel->Unit->GetObjectField(TEXT("draft"))->SetStringField(TEXT("displayName"),TEXT("旅客·南风"));
			Test->TestTrue(TEXT("Current preview follows edits"),Panel->BehaviorReport().Lines[0].Body.Contains(TEXT("旅客·南风")));
			Panel->ShowResponse(false);
			Test->TestFalse(TEXT("Reply preview is immutable"),Panel->BehaviorReport().Lines[0].Body.Contains(TEXT("旅客·南风")));
			Panel->LeaveResponse(true);
			Test->TestTrue(TEXT("History cannot replace later edits"),Panel->Reviewing && !Panel->Pending);
			Panel->LeaveResponse(false);
			Reply->SetStringField(TEXT("status"),TEXT("unsupported"));
			Panel->LastResponse->SetBoolField(TEXT("ok"),false);
			Panel->LastResponse->RemoveField(TEXT("unit"));
			Panel->ShowResponse(true);
			Test->TestTrue(TEXT("Unsupported has no adopt action"),Panel->Reviewing && !Panel->Pending);
			Test->TestTrue(TEXT("Rejected generation does not show the existing draft"),Panel->BehaviorReport().Lines.Num()==1);
			Panel->LeaveResponse(false);
			Test->TestEqual(TEXT("Original edits survive"),Str(Panel->Unit->GetObjectField(TEXT("draft")),TEXT("displayName")),FString(TEXT("旅客·南风")));
			const Obj D=Panel->Unit->GetObjectField(TEXT("draft"));
			const Obj Block=D->GetArrayField(TEXT("schedule"))[0]->AsObject();
			AppendChoice(Block);
			const Obj Extra=ScheduleChoices(Block).Last();
			Extra->SetStringField(TEXT("activityLabel"),TEXT("稍作休息"));
			Extra->SetStringField(TEXT("requiredAbility"),TEXT("Ability.Wait"));
			Extra->SetNumberField(TEXT("weight"),3);
			Block->SetNumberField(TEXT("weight"),7);
			Panel->AddReaction(D);
			auto Rule=Panel->Library->GetObjectField(Panel->EditingRule);
			Rule->SetStringField(TEXT("extraCondition"),TEXT("OutsideArea"));
			Rule->SetStringField(TEXT("extraValue"),TEXT("Area.Town"));
			const auto CheckRule=[&](bool bPaused){
				const auto Report=Panel->BehaviorReport();
				return Report.Lines.ContainsByPredicate([&](const auto& Line){
					return Line.Title.Contains(Panel->EditingRule) && Line.Title.Contains(TEXT("[停用]"))==bPaused &&
						Line.Body.Contains(TEXT("Area.Town")) && Line.Body.Contains(TEXT("出生事件箱"));
				});
			};
			Test->TestTrue(TEXT("Explain edited reaction source and condition"),CheckRule(false));
			auto InitialPaused=Strings(Panel->Unit,TEXT("paused"));
			auto PausedCopy=InitialPaused;
			PausedCopy.Add(Panel->EditingRule);
			Put(Panel->Unit,TEXT("paused"),PausedCopy);
			Test->TestTrue(TEXT("Paused reaction explicitly labelled"),CheckRule(true));
			Put(Panel->Unit,TEXT("paused"),InitialPaused);
			Panel->Refresh();
			Panel->Form->ScrollToEnd();
			Panel->Start(TEXT("validate"));
		}
		else if (Step==3)
		{
			if (FParse::Param(FCommandLine::Get(),TEXT("StudioScreenshots")))
				Snapshot(Panel.ToSharedRef(),TEXT("Studio-Reaction.png"));
			Test->TestTrue(TEXT("Offline draft validates without publishing"),Panel->Status.Contains(TEXT("校验通过")));
			if (!PreviewWindow) return Finish();
			PreviewWindow->Resize(FVector2D(1250,720));
			Panel->LastPrompt=TEXT("生成一个平时散步的小偷。必须可以隐身 10 秒，老铁匠返回时让他眩晕 5 秒，然后小偷去酒馆喝酒。");
			Panel->Prompt->SetText(Txt(Panel->LastPrompt));
			Panel->LastResponse=Decode(TEXT(R"({
				"ok":false,"reply":{"status":"unsupported",
				"gaps":["无法监听老铁匠返回铁匠铺的事件。","缺少隐身和对其他人施加限时眩晕的能力。"],
				"missingAbilities":[{"name":"隐身","requirement":"让施放者隐身 10 秒。"},
					{"name":"眩晕后喝酒","requirement":"使老铁匠眩晕 5 秒，随后由施放者前往酒馆入座喝酒。"}],
				"alternatives":["用工位空闲近似判断不能保证铁匠已离店。"],
				"satisfied":["平时在小镇多点散步。"],"checks":[]}})"));
			Panel->ShowResponse(false);
			ReadyAt=FPlatformTime::Seconds()+.5;
		}
		else if (Step==4)
		{
			if (FPlatformTime::Seconds()<ReadyAt) return false;
			Snapshot(Panel.ToSharedRef(),TEXT("Studio-AbilityHandoff.png"));
			CheckHandoff();
			return Finish();
		}
		++Step;
		return false;
	}
};
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEcoForgeStudioTest, "EcoForge.Studio.Draft",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FEcoForgeStudioTest::RunTest(const FString&)
{
	if (!FParse::Param(FCommandLine::Get(),TEXT("StudioScreenshots")) &&
		FGlobalTabmanager::Get()->FindExistingLiveTab(NPCStudio::TabId).IsValid())
	{
		AddWarning(TEXT("Close NPC Studio before running the draft test. Existing edits were left intact."));
		return true;
	}
	ADD_LATENT_AUTOMATION_COMMAND(NPCStudio::FStudioCheck(this));
	return true;
}
#endif
