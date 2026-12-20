#include "AbilityStudio.h"
#include "BehaviorPreview.h"
#include "StudioReview.h"
#include "StudioDialogue.h"
#include "TownScopeOptions.h"
#include "TownDefinitions.h"
#include "Town/TownProgram.h"
#include "GameplayTagsEditorModule.h"
#include "Editor.h"
#include "Framework/Docking/TabManager.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "WorkspaceMenuStructure.h"
#include "WorkspaceMenuStructureModule.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "StudioPrompt.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Input/SSearchBox.h"
#include "GameplayTagsManager.h"
#include "Widgets/Input/SSpinBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"
#include "Json.h"
#include "Misc/FileHelper.h"
#include "Misc/MessageDialog.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Framework/Application/SlateApplication.h"
#include "ImageUtils.h"

namespace AbilityStudio
{
static const FName Id("EcoForgeAbilityStudio");
static FText Text(const FString& S) { return FText::FromString(S); }
using Widget=TSharedRef<SWidget>;
static UDataTable* Definitions()
{
	auto* Table=TownDefinitions::Load(TEXT("DT_AbilityDefinitions"));
	return Table && Table->GetRowStruct()==FNPCAbilityDefinitionRow::StaticStruct() ? Table : nullptr;
}
static FString BindingNames(const TArray<FTownAction>& Steps)
{
	TArray<FString> Roles;
	for (const auto& Step : Steps)
		if (Step.Op=="GetBinding" && !Step.Arg.IsEmpty()) Roles.AddUnique(Step.Arg);
	return FString::Join(Roles,TEXT("  /  "));
}
static FString FunctionNames(const TArray<FTownAction>& Steps)
{
	return FString::JoinBy(FTownProgram::Functions(Steps),TEXT("  /  "),[](FName Fn){return Fn.ToString();});
}
struct FAtom
{
	FName Op;
	const TCHAR* Label;
	const TCHAR* Help;
	const TCHAR* Group;
	const TCHAR* Arg;
	float Seconds;
};

static const TArray<FAtom>& Catalog()
{
	static const TArray<FAtom> Items={
		{"FindObject",TEXT("查找交互物"),TEXT("查找可用的物件，填类型标签，追加 ,SelfOwner 限同组设施"),TEXT("寻找目标"),TEXT(""),0.f},
		{"FindNPC",TEXT("按编号找人"),TEXT("找最近的其他 NPC，填六位编号或留空"),TEXT("寻找目标"),TEXT(""),0.f},
		{"FindLocalNPC",TEXT("本镇找人"),TEXT("同一出生城镇内按编号找最近的 NPC，编号可空。无分区时退回全图"),TEXT("寻找目标"),TEXT(""),0.f},
		{"FindVisibleNPC",TEXT("找视野内的人"),TEXT("感知半径内、前方且无遮挡的最近 NPC，可填编号"),TEXT("寻找目标"),TEXT(""),0.f},
		{"FindEnemy",TEXT("找可见敌人"),TEXT("按敌我关系和视觉感知取最近敌人"),TEXT("寻找目标"),TEXT(""),0.f},
		{"FindPlayer",TEXT("查找玩家"),TEXT("选择本地第一名玩家控制的角色"),TEXT("寻找目标"),TEXT(""),0.f},
		{"GetBinding",TEXT("取绑定物件"),TEXT("填目标类型如 Interact.Bed 或逻辑绑定名，沿用日程匹配"),TEXT("寻找目标"),TEXT(""),0.f},
		{"PatrolPoint",TEXT("下一巡逻点"),TEXT("依次取日程指定类型的点"),TEXT("寻找目标"),TEXT(""),0.f},
		{"NextGuest",TEXT("下一位顾客"),TEXT("从日程座位取下一位待服务顾客"),TEXT("寻找目标"),TEXT(""),0.f},
		{"UseTarget",TEXT("恢复初始目标"),TEXT("恢复日程或反应指定的物件"),TEXT("寻找目标"),TEXT(""),0.f},
		{"RememberTarget",TEXT("记住目标"),TEXT("将已加载目标记入本次能力的临时槽，填槽名如 顾客"),TEXT("寻找目标"),TEXT("目标"),0.f},
		{"RecallTarget",TEXT("找回目标"),TEXT("填槽名，找回同一实例，已卸载则失败"),TEXT("寻找目标"),TEXT("目标"),0.f},
		{"MoveTo",TEXT("走向目标"),TEXT("前往目标，秒数为超时，默认 30"),TEXT("移动与路线"),TEXT(""),0.f},
		{"MoveHome",TEXT("回出生点"),TEXT("走到自己的出生位置，秒数为超时，默认 30"),TEXT("移动与路线"),TEXT(""),0.f},
		{"SavePosition",TEXT("记住位置"),TEXT("保存自己此刻的位置，本次执行保留一个点"),TEXT("移动与路线"),TEXT(""),0.f},
		{"ReturnToPosition",TEXT("返回记录点"),TEXT("回到 SavePosition 记录的地点，默认超时 30 秒"),TEXT("移动与路线"),TEXT(""),0.f},
		{"Wander",TEXT("随机走动"),TEXT("在指定半径内取一个可达点，参数填厘米，默认超时 30 秒"),TEXT("移动与路线"),TEXT("500"),0.f},
		{"MoveAway",TEXT("远离目标"),TEXT("背离当前目标走指定厘米，默认超时 30 秒"),TEXT("移动与路线"),TEXT("350"),0.f},
		{"FollowTarget",TEXT("跟随目标"),TEXT("跟随移动中的目标，填保持距离（厘米）和持续秒数"),TEXT("移动与路线"),TEXT("160"),5.f},
		{"SetSpeed",TEXT("临时变速"),TEXT("填最大步速（厘米/秒），结束或中断时自动恢复"),TEXT("移动与路线"),TEXT("220"),0.f},
		{"ResetSpeed",TEXT("恢复步速"),TEXT("恢复本次变速前的步速"),TEXT("移动与路线"),TEXT(""),0.f},
		{"StopMove",TEXT("停止移动"),TEXT("停止当前导航"),TEXT("移动与路线"),TEXT(""),0.f},
		{"FaceTarget",TEXT("面向目标"),TEXT("转向并持续关注当前目标"),TEXT("表演与对白"),TEXT(""),0.f},
		{"ClearFocus",TEXT("取消注视"),TEXT("解除面向目标，恢复沿行进方向转身"),TEXT("表演与对白"),TEXT(""),0.f},
		{"Gesture",TEXT("肢体动作"),TEXT("短暂倾身或转体，选 Bow / Nod / Shake / LookAround，秒数为时长"),TEXT("表演与对白"),TEXT("Bow"),1.f},
		{"PlayEmote",TEXT("播放单次动画"),TEXT("挥手、欢呼、开锁或劳动，自动等到播完。仅表现，不兼容时失败"),TEXT("表演与对白"),TEXT("Wave"),0.f},
		{"PlayAnimation",TEXT("切换姿势"),TEXT("切换姿势，不占位，接等待保持"),TEXT("表演与对白"),TEXT("Idle"),0.f},
		{"AttackOnce",TEXT("攻击一次"),TEXT("对近处 NPC 攻击一次，仅表现，无伤害，自动等动作结束"),TEXT("表演与对白"),TEXT(""),0.f},
		{"Say",TEXT("说话"),TEXT("填气泡台词，留空使用反应台词"),TEXT("表演与对白"),TEXT(""),0.f},
		{"SayRandom",TEXT("随机台词"),TEXT("随机说一句，用 | 分隔至少两句"),TEXT("表演与对白"),TEXT("你好！|今天过得怎么样？"),0.f},
		{"ReserveObject",TEXT("申请占位"),TEXT("只申请占位，不执行交互"),TEXT("物件与服务"),TEXT(""),0.f},
		{"IsVacant",TEXT("有空位"),TEXT("判断当前物件是否有空位，不申请占位"),TEXT("物件与服务"),TEXT(""),0.f},
		{"CanInteract",TEXT("可以交互"),TEXT("检查当前物件能否被自己使用，含工位优先权与营业情况"),TEXT("物件与服务"),TEXT(""),0.f},
		{"OwnsSlot",TEXT("已占用物件"),TEXT("判断自己是否已占用当前物件"),TEXT("物件与服务"),TEXT(""),0.f},
		{"Interact",TEXT("使用交互物"),TEXT("到达后占位并执行物件交互，如睡觉、打铁、入座"),TEXT("物件与服务"),TEXT(""),0.f},
		{"ReleaseObject",TEXT("释放物件"),TEXT("结束交互、释放占位并恢复站姿"),TEXT("物件与服务"),TEXT(""),0.f},
		{"Serve",TEXT("服务顾客"),TEXT("为当前顾客结单"),TEXT("物件与服务"),TEXT(""),0.f},
		{"SetDoor",TEXT("操作门"),TEXT("到门的操作位置后开关门，选 Open 或 Close"),TEXT("物件与服务"),TEXT("Open"),0.f},
		{"HasTarget",TEXT("目标有效"),TEXT("检查当前目标是否仍在场"),TEXT("人物与条件"),TEXT(""),0.f},
		{"WithinDistance",TEXT("距离判断"),TEXT("与目标的距离是否在指定厘米以内"),TEXT("人物与条件"),TEXT("200"),0.f},
		{"CanSeeTarget",TEXT("看得见目标"),TEXT("判断目标在自己前方、感知半径内且无遮挡"),TEXT("人物与条件"),TEXT(""),0.f},
		{"IsHostile",TEXT("敌我判断"),TEXT("判断目标 NPC 是否为自己的敌人，考虑伪装"),TEXT("人物与条件"),TEXT(""),0.f},
		{"TargetHasState",TEXT("目标状态"),TEXT("检查目标 NPC 的状态，填 State 标签"),TEXT("人物与条件"),TEXT("State.Seated"),0.f},
		{"TargetAbility",TEXT("目标正在用能力"),TEXT("填 Ability 标签，判断目标 NPC 是否正在执行该能力"),TEXT("人物与条件"),TEXT("Ability.Patrol"),0.f},
		{"TargetActivity",TEXT("目标当前活动"),TEXT("填精确活动名或六位日程、反应行号，判断目标 NPC 正在执行的活动"),TEXT("人物与条件"),TEXT(""),0.f},
		{"InArea",TEXT("自己在区域内"),TEXT("填 Area 标签，检查自己实际所在区域"),TEXT("环境与时间"),TEXT("Area.Town"),0.f},
		{"TargetInArea",TEXT("目标在区域内"),TEXT("填 Area 标签，检查当前目标实际所在区域"),TEXT("环境与时间"),TEXT("Area.Town.Smithy"),0.f},
		{"CheckWeather",TEXT("天气判断"),TEXT("查出生事件箱，Sunny 晴 / Rainy 雨含暴雨 / Stormy 暴雨"),TEXT("环境与时间"),TEXT("Rainy"),0.f},
		{"CheckRaid",TEXT("治安判断"),TEXT("查出生事件箱，Safe 安全 / UnderAttack 遇袭"),TEXT("环境与时间"),TEXT("Safe"),0.f},
		{"TimeWindow",TEXT("时段判断"),TEXT("游戏分钟起止如 1320-360，可跨午夜，起点包含、终点不含"),TEXT("环境与时间"),TEXT("720-780"),0.f},
		{"Wait",TEXT("等待"),TEXT("保持当前动作，等待指定秒数"),TEXT("等待与同步"),TEXT(""),1.f},
		{"WaitRandom",TEXT("随机等待"),TEXT("参数填最短秒数，秒数栏填最长秒数"),TEXT("等待与同步"),TEXT("1"),3.f},
		{"WaitUntil",TEXT("等待自身状态"),TEXT("填 State 标签和超时秒数"),TEXT("等待与同步"),TEXT("State.Seated"),5.f},
		{"WaitForVacancy",TEXT("等空位"),TEXT("等当前物件出现空位，填写超时秒数"),TEXT("等待与同步"),TEXT(""),10.f},
		{"WaitForTargetNear",TEXT("等目标靠近"),TEXT("参数填距离（厘米），秒数为超时"),TEXT("等待与同步"),TEXT("210"),10.f},
		{"WaitForTargetArea",TEXT("等目标进入区域"),TEXT("填 Area 标签和超时秒数，目标离场时失败"),TEXT("等待与同步"),TEXT("Area.Town.Smithy"),15.f},
		{"WaitForTargetActivity",TEXT("等目标开始活动"),TEXT("填活动名或日程、反应行号，秒数为超时"),TEXT("等待与同步"),TEXT(""),15.f},
		{"HasState",TEXT("自身状态"),TEXT("检查自身是否有指定 State 标签"),TEXT("状态与事件"),TEXT(""),0.f},
		{"AddState",TEXT("添加状态"),TEXT("给自己添加临时 State，退出自动清除本次添加的状态"),TEXT("状态与事件"),TEXT(""),0.f},
		{"RemoveState",TEXT("移除状态"),TEXT("只移除本次能力添加的 State"),TEXT("状态与事件"),TEXT(""),0.f},
		{"StunTarget",TEXT("限时眩晕"),TEXT("近身对当前 NPC 施加眩晕，填 0.1 到 30 秒，不伤害，计时独立"),TEXT("状态与事件"),TEXT(""),5.f},
		{"SendEvent",TEXT("发送事件"),TEXT("通知重新调度，参数填事件名"),TEXT("状态与事件"),TEXT(""),0.f},
		{"Chance",TEXT("随机分支"),TEXT("成功概率 0 到 1，未命中走失败行"),TEXT("流程控制"),TEXT(""),0.5f},
		{"Loop",TEXT("有限循环"),TEXT("参数填要回到的行号，次数填总执行次数"),TEXT("流程控制"),TEXT("1"),0.f},
		{"Jump",TEXT("跳转"),TEXT("参数填后续行号"),TEXT("流程控制"),TEXT(""),0.f},
		{"Abort",TEXT("失败退出"),TEXT("按失败退出并清理，参数可填原因，允许调度器兜底"),TEXT("流程控制"),TEXT(""),0.f},
		{"End",TEXT("成功结束"),TEXT("成功完成并清理"),TEXT("流程控制"),TEXT(""),0.f},
	};
	return Items;
}

FString Hint(FName Op)
{
	const auto* Item=Catalog().FindByPredicate([Op](const FAtom& A){return A.Op==Op;});
	return Item ? FString(Item->Label)+TEXT(" · ")+Item->Help : Op.ToString();
}

FString ActionName(FName Op)
{
	const auto* Item=Catalog().FindByPredicate([Op](const FAtom& A){return A.Op==Op;});
	return Item ? FString(Item->Label) : Op.ToString();
}

static Widget Button(FString Caption,TFunction<void()> Fn,bool Accent=false)
{
	return SNew(SButton).HAlign(HAlign_Center).ContentPadding(FMargin(8,5))
		.ButtonColorAndOpacity(Accent?FLinearColor(.04f,.48f,.4f):FLinearColor::White)
		.Text(Text(Caption)).OnClicked_Lambda([Fn]{Fn(); return FReply::Handled();});
}
static Widget Label(FString S,bool Accent=false)
{
	return SNew(STextBlock).Text(Text(S)).AutoWrapText(true)
		.ColorAndOpacity(Accent?FLinearColor(.45f,.87f,.86f):FLinearColor(.73f,.75f,.77f));
}
static bool ValidName(const FString& Name)
{
	if (Name.IsEmpty() || Name.Len()>48 || !FChar::IsAlpha(Name[0])) return false;
	for (TCHAR Ch : Name) if (Ch>127 || (!FChar::IsAlnum(Ch) && Ch!='_')) return false;
	return true;
}

FString OptionLabel(const FString& Value)
{
	static const TMap<FString,FString> Labels={
		{"Wave",TEXT("挥手")},{"Cheer",TEXT("欢呼")},{"PushUps",TEXT("俯卧撑")},{"SitUps",TEXT("仰卧起坐")},
		{"PickUp",TEXT("拾取")},{"UseItem",TEXT("使用物品")},{"Throw",TEXT("投掷")},{"Dig",TEXT("挖掘")},
		{"Chop",TEXT("砍伐")},{"Lockpick",TEXT("开锁")},{"Saw",TEXT("锯木")},{"FishCast",TEXT("钓鱼 · 抛竿")},{"FishCatch",TEXT("钓鱼 · 收鱼")},
		{"Bow",TEXT("鞠躬")},{"Nod",TEXT("点头")},{"Shake",TEXT("左右轻摇")},{"LookAround",TEXT("环顾")},
		{"Open",TEXT("打开")},{"Close",TEXT("关闭")},{"Safe",TEXT("安全")},{"UnderAttack",TEXT("遇袭")},
		{"Sunny",TEXT("晴")},{"Rainy",TEXT("下雨或暴雨")},{"Stormy",TEXT("暴雨")},{"Idle",TEXT("站立")},
		{"Work",TEXT("工作")},{"Sleep",TEXT("睡眠")},{"Sit",TEXT("坐下")},{"Interact",TEXT("交互")}
	};
	const auto* Zh=Labels.Find(Value);
	return Zh ? *Zh+TEXT(" · ")+Value : Value;
}

class SAbilityPanel : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAbilityPanel) {}
	SLATE_END_ARGS()
	TFunction<void(const FString&,const FString&)> Notify;
	TSharedPtr<SEditableTextBox> Key,TitleInput;
	TSharedPtr<SMultiLineEditableText> Prompt,NotesInput;
	FName EditingRow;
	TSharedPtr<SScrollBox> Library,Rows,Actions;
	TArray<FTownAction> Steps,Proposal;
	FString Status,Dir,Reply;
	TSharedPtr<SBox> ReviewBox;
	TSharedPtr<SScrollBox> ReviewScroll;
	FString ReviewedPrompt;
	TSharedPtr<SStudioDialogue> Dialogue;
	TSharedPtr<FJsonObject> LastResponse;
	bool bMayAdopt=false,bShowReview=false,bHistorical=false,bContinuing=false;
	bool PromptChanged() const
	{
		return (bShowReview || (LastResponse && !Reply.IsEmpty())) && ReviewedPrompt!=Prompt->GetText().ToString().TrimStartAndEnd();
	}
	bool CanAdopt() const
	{
		return !Proc.IsValid() && !bHistorical && bMayAdopt && !Proposal.IsEmpty() && !PromptChanged() &&
			!Dialogue->HasInput();
	}
	void ForgetConversation()
	{
		LastResponse.Reset();
		Dialogue->Reset();
	}
	void Revise() { Generate(true); }
	void NewConversation()
	{
		if (Proc.IsValid()) return;
		ForgetConversation(); ResetReview();
		Prompt->SetText(FText::GetEmpty());
		Behavior->Refresh(true);
		Status=TEXT("已开始新对话，编辑区的步骤不变。");
	}
	void ResetReview()
	{
		bHistorical=false;
		Reply.Reset();
		Proposal.Reset();
		bMayAdopt=bShowReview=false;
		ReviewedPrompt.Reset();
		ReviewScroll->ScrollToStart();
		ReviewBox->SetContent(SNullWidget::NullWidget);
	}
	FString ActionGroup,ActionFilter;
	int32 VisibleActions=0;
	FProcHandle Proc;
	int32 FailAt=0;
	ETownTargetScope DefaultScope=ETownTargetScope::Inherit;
	ETownTargetScope ProposalScope=ETownTargetScope::Inherit;
	bool Dirty=false;
	bool bPreviewEditing=false;
	TSharedPtr<StudioBehavior::SPreview> Behavior;
	bool HasPreview() const { return bPreviewEditing || !Proposal.IsEmpty(); }
	void Changed()
	{
		Dirty=true;
		if (Behavior && bPreviewEditing && Proposal.IsEmpty()) Behavior->Refresh();
	}
	StudioBehavior::FReport BehaviorReport() const
	{
		StudioBehavior::FReport Report;
		const bool bCandidate=!Proposal.IsEmpty();
		const auto& Program=bCandidate?Proposal:Steps;
		Report.Section(!bCandidate?TEXT("行为预览   /   当前编辑"):bHistorical?TEXT("行为预览   /   上次生成快照"):bMayAdopt?TEXT("行为预览   /   待采用方案"):TEXT("行为预览   /   未通过复核 · 仅供查看"),
			TEXT("默认匹配 · ")+TownScopeOptions::DefaultLabel(bCandidate?ProposalScope:DefaultScope)+
			TEXT("。调用方可覆盖。按配置解读，实际结果受目标、场景和状态影响。"));
		Report.Program(Program);
		return Report;
	}
	void OnNotesChanged(const FText&) { Changed(); }
	bool CanClose() const
	{
		return !Proc.IsValid() && ((!Dirty && Proposal.IsEmpty() && !Dialogue->HasInput()) ||
			FMessageDialog::Open(EAppMsgType::YesNo,Text(TEXT("放弃未发布的能力修改和候选草稿？")))==EAppReturnType::Yes);
	}
	void Construct(const FArguments&)
	{
		ChildSlot[SNew(SBorder).Padding(14)
		[SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(0,2,0,12)
			[SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)
				[SNew(STextBlock).Font(FCoreStyle::GetDefaultFontStyle("Bold",15)).ColorAndOpacity(FLinearColor(.47f,.86f,.89f))
					.Text(Text(TEXT("EcoForge   /   Ability Studio")))]
				+ SHorizontalBox::Slot().AutoWidth()
				[SNew(SButton).Visibility_Lambda([this]{return Proposal.IsEmpty()?EVisibility::Visible:EVisibility::Collapsed;})
					.Text_Lambda([this]{return Text(bPreviewEditing?TEXT("返回能力库"):TEXT("行为预览"));})
					.OnClicked_Lambda([this]{bPreviewEditing=!bPreviewEditing;Behavior->Refresh(true);return FReply::Handled();})]]
			+ SVerticalBox::Slot().AutoHeight()
			[SNew(SHorizontalBox).IsEnabled_Lambda([this]{return !Proc.IsValid();})
				+ SHorizontalBox::Slot().FillWidth(1)[MakeStudioPrompt(Prompt,Text(TEXT("描述能力，例如：回到自己的床，交互后等待 30 秒")))]
				+ SHorizontalBox::Slot().AutoWidth().Padding(6,0,0,0)
				[SNew(SBox).Visibility_Lambda([this]{return LastResponse && Reply.IsEmpty()?EVisibility::Visible:EVisibility::Collapsed;})
					[Button(TEXT("查看上次回复"),[this]{ ShowResult(LastResponse,true); })]]
				+ SHorizontalBox::Slot().AutoWidth().Padding(6,0)[SNew(SBox).ToolTipText(Text(TEXT("从顶部描述重新开始。要保留历次要求，请使用回复下方的「继续修改」。每轮筛选、生成与独立复评最多三次调用。")))
					[Button(TEXT("Codex 生成草稿"),[this]{Generate();},true)]]
				+ SHorizontalBox::Slot().AutoWidth()[SNew(SComboButton).OnGetMenuContent_Lambda([this]()->Widget{
					FMenuBuilder Menu(true,nullptr);
					int32 Index=0;
					for (const TCHAR* Name : {TEXT("回床睡觉"),TEXT("向玩家问候"),TEXT("雨天收工"),TEXT("等铁匠回店"),TEXT("跟随再返回"),TEXT("等待指定座位")})
					{
						Menu.AddMenuEntry(Text(Name),FText(),FSlateIcon(),FUIAction(FExecuteAction::CreateLambda([this,Index]{Example(Index);})));
						++Index;
					}
					return Menu.MakeWidget();
				}).ButtonContent()[Label(TEXT("离线示例"))]]]
			+ SVerticalBox::Slot().AutoHeight().Padding(0,8)
			[SNew(SHorizontalBox).IsEnabled_Lambda([this]{return !Proc.IsValid();})
				.Visibility_Lambda([this]{return Reply.IsEmpty()?EVisibility::Collapsed:EVisibility::Visible;})
				+ SHorizontalBox::Slot().FillWidth(1)[SNew(SBox).MaxDesiredHeight(218)[SAssignNew(ReviewScroll,SScrollBox)
					+SScrollBox::Slot()[SAssignNew(ReviewBox,SBox)]
					+SScrollBox::Slot()[SNew(STextBlock).AutoWrapText(true).Text_Lambda([this]{return Text(Reply);})
						.Visibility_Lambda([this]{return bShowReview?EVisibility::Collapsed:EVisibility::Visible;})]]]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top).Padding(8,0,0,0)
				[SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[SNew(SButton).HAlign(HAlign_Center)
						.Visibility_Lambda([this]{return Proposal.IsEmpty()?EVisibility::Collapsed:EVisibility::Visible;})
						.IsEnabled_Lambda([this]{return CanAdopt();})
						.Text_Lambda([this]{return Text(bHistorical?TEXT("历史快照"):PromptChanged()?TEXT("需重新生成"):bMayAdopt?TEXT("采用到编辑区"):TEXT("禁止采用"));})
						.ButtonColorAndOpacity(FLinearColor(.05f,.5f,.42f)).ContentPadding(FMargin(8,5))
						.OnClicked_Lambda([this]{Adopt();return FReply::Handled();})]
					+ SVerticalBox::Slot().AutoHeight().Padding(0,5,0,0)
					[Button(TEXT("关闭回复"),[this]{ResetReview(); Behavior->Refresh(true);})]]]
			+ SVerticalBox::Slot().AutoHeight().Padding(0,0,0,5)
			[SAssignNew(Dialogue,SStudioDialogue)
				.Visibility_Lambda([this]{return LastResponse && !Reply.IsEmpty()?EVisibility::Visible:EVisibility::Collapsed;})
				.IsEnabled_Lambda([this]{return !Proc.IsValid() && !PromptChanged();})
				.OnRevise(this,&SAbilityPanel::Revise)
				.OnRestart(this,&SAbilityPanel::NewConversation)]
			+ SVerticalBox::Slot().FillHeight(1)
			[SNew(SHorizontalBox).IsEnabled_Lambda([this]{return !Proc.IsValid();})
				+ SHorizontalBox::Slot().FillWidth(.34f).Padding(0,0,10,0)
				[SAssignNew(Behavior,StudioBehavior::SPreview).Read([this]{return BehaviorReport();})
					.Visibility_Lambda([this]{return HasPreview()?EVisibility::Visible:EVisibility::Collapsed;})]
				+ SHorizontalBox::Slot().FillWidth(.18f).Padding(0,0,10,0)
				[SNew(SVerticalBox).Visibility_Lambda([this]{return HasPreview()?EVisibility::Collapsed:EVisibility::Visible;})
					+ SVerticalBox::Slot().AutoHeight().Padding(0,6)[Label(TEXT("能力库   /   选择组合模板"),true)]
					+ SVerticalBox::Slot().AutoHeight()[Button(TEXT("＋  新建能力"),[this]{if(CanClose()) Edit(NAME_None,{});})]
					+ SVerticalBox::Slot().FillHeight(1)[SAssignNew(Library,SScrollBox)]]
				+ SHorizontalBox::Slot().FillWidth(.64f)
				[SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0,6)
					[SNew(STextBlock).AutoWrapText(true).ColorAndOpacity(FLinearColor(.45f,.87f,.86f))
						.Text_Lambda([this]{return Text(Proposal.IsEmpty()?TEXT("执行流程   /   从上到下   ·   行号从 1 开始"):
							TEXT("当前编辑   /   左侧为候选方案，采用后才会替换这里的步骤"));})]
					+ SVerticalBox::Slot().AutoHeight()
					[SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SBox).WidthOverride(76)[Label(TEXT("英文标识"))]]
						+ SHorizontalBox::Slot().FillWidth(1)[SAssignNew(Key,SEditableTextBox)
							.HintText(Text(TEXT("必填，例如 ReturnHome")))
							.ToolTipText(Text(TEXT("用于表格行名。英文字母开头，可用数字及下划线。更换标识可另存。")))
							.OnTextChanged_Lambda([this](const FText&){Changed();})]
						+ SHorizontalBox::Slot().AutoWidth().Padding(14,0,10,0).VAlign(VAlign_Center)[Label(TEXT("中文名称"))]
						+ SHorizontalBox::Slot().FillWidth(1)[SAssignNew(TitleInput,SEditableTextBox)
							.HintText(Text(TEXT("选填，例如 回家睡觉")))
							.OnTextChanged_Lambda([this](const FText&){Changed();})]]
					+ SVerticalBox::Slot().AutoHeight().Padding(0,6,0,0)
					[SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top).Padding(0,4,0,0)[SNew(SBox).WidthOverride(76)[Label(TEXT("中文注释"))]]
						+ SHorizontalBox::Slot().FillWidth(1)[SNew(SBox).MinDesiredHeight(46)
							[MakeStudioPrompt(NotesInput,Text(TEXT("选填，说明用途、目标和限制。NPC Studio 会展示首行，悬停可查看全文。")),
								FOnTextChanged::CreateSP(this,&SAbilityPanel::OnNotesChanged))]]]
					+ SVerticalBox::Slot().AutoHeight().Padding(0,6,0,0)
					[SNew(SComboButton).OnGetMenuContent_Lambda([this]()->Widget{
						FMenuBuilder Menu(true,nullptr);
						for (auto Scope : TownScopeOptions::Modes)
							Menu.AddMenuEntry(Text(TownScopeOptions::DefaultLabel(Scope)), FText(), FSlateIcon(),
								FUIAction(FExecuteAction::CreateLambda([this,Scope]{
									if (DefaultScope!=Scope) {DefaultScope=Scope;Changed();}
								})));
						return Menu.MakeWidget();
					}).ButtonContent()[SNew(STextBlock).Text_Lambda([this]{
						return Text(TEXT("默认匹配   /   ")+TownScopeOptions::DefaultLabel(DefaultScope));
					})]]
					+ SVerticalBox::Slot().AutoHeight().Padding(0,8)[Label(TEXT("参数按动作填写。失败行 0 表示退出，重试 0–5 次。Loop 的次数代表总次数。"))]
					+ SVerticalBox::Slot().FillHeight(1)[SAssignNew(Rows,SScrollBox)]
					+ SVerticalBox::Slot().AutoHeight().Padding(0,8)[SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("校验"),[this]{Check();})]
						+ SHorizontalBox::Slot().AutoWidth().Padding(5,0)[Button(TEXT("模拟流程"),[this]{Status=FTownProgram::Simulate(Steps,FailAt);})]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Label(TEXT("模拟失败行"))]
						+ SHorizontalBox::Slot().AutoWidth().Padding(6,0)[SNew(SBox).WidthOverride(56)[SNew(SSpinBox<int32>).MinValue(0).MaxValue(64)
							.Value_Lambda([this]{return FailAt;}).OnValueChanged_Lambda([this](int32 V){FailAt=V;})]]
						+ SHorizontalBox::Slot().FillWidth(1)[SNullWidget::NullWidget]
						+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("发布当前编辑到 DT"),[this]{Publish();},true)]]]
				+ SHorizontalBox::Slot().FillWidth(.18f).Padding(10,0,0,0)
				[SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0,6)[SNew(STextBlock)
						.ColorAndOpacity(FLinearColor(.45f,.87f,.86f))
						.Text_Lambda([this]{return Text(FString::Printf(TEXT("原子动作   /   %d 项 · 点击追加"),VisibleActions));})]
					+ SVerticalBox::Slot().AutoHeight().Padding(0,0,0,4)[SNew(SComboButton).OnGetMenuContent_Lambda([this]()->Widget{
						FMenuBuilder Menu(true,nullptr);
						TArray<FString> Groups={FString()};
						for (const auto& A : Catalog()) Groups.AddUnique(A.Group);
						for (const FString& Name : Groups)
							Menu.AddMenuEntry(Text(Name.IsEmpty()?FString(TEXT("全部分组")):Name),FText(),FSlateIcon(),
								FUIAction(FExecuteAction::CreateLambda([this,Name]{ActionGroup=Name; DrawActions(ActionFilter);})));
						return Menu.MakeWidget();
					}).ButtonContent()[SNew(STextBlock).Text_Lambda([this]{
						return Text(ActionGroup.IsEmpty()?FString(TEXT("全部分组")):ActionGroup);
					})]]
					+ SVerticalBox::Slot().AutoHeight()[SNew(SSearchBox).HintText(Text(TEXT("搜索名称、分组或用途")))
						.OnTextChanged_Lambda([this](const FText& Filter){DrawActions(Filter.ToString().TrimStartAndEnd());})]
					+ SVerticalBox::Slot().FillHeight(1)[SAssignNew(Actions,SScrollBox)]]]
			+ SVerticalBox::Slot().AutoHeight().Padding(0,8)[SNew(STextBlock).AutoWrapText(true)
				.Text_Lambda([this]{return Text(PromptChanged()?TEXT("需求已改变，当前复评仅适用于上次描述。请重新生成或恢复原文。"):Status);}).ColorAndOpacity(FLinearColor(.98f,.79f,.51f))]
		]];
		Prompt->SetTag(TEXT("AbilityStudioPrompt"));
		DrawActions(TEXT(""));
		RefreshLibrary();
		Status=TEXT("可先选择左侧模板或离线示例。模拟只检查控制流，失败行 0 表示全部成功。");
	}
	void DrawActions(FString Filter)
	{
		ActionFilter=MoveTemp(Filter);
		VisibleActions=0;
		if (!Actions) return;
		Actions->ClearChildren();
		Actions->ScrollToStart();
		FString Group;
		for (const auto& A : Catalog())
		{
			if (!ActionGroup.IsEmpty() && ActionGroup!=A.Group) continue;
			const FString Caption=FString(A.Label)+TEXT("   ·   ")+A.Op.ToString();
			FString Tip=Hint(A.Op);
			for (const auto& Value : FTownProgram::Options(A.Op)) Tip+=TEXT("\n")+OptionLabel(Value);
			if (!ActionFilter.IsEmpty() && !(Caption+Tip+A.Group).Contains(ActionFilter)) continue;
			++VisibleActions;
			if (Group!=A.Group)
			{
				Group=A.Group;
				Actions->AddSlot().Padding(2,10,0,4)[Label(Group,true)];
			}
			Actions->AddSlot().Padding(0,1)[SNew(SButton).ContentPadding(FMargin(7,4)).ToolTipText(Text(Tip))
				.OnClicked_Lambda([this,A]{
					if (Steps.Num()>=64) Status=TEXT("最多 64 步");
					else
					{
						auto& S=Steps.AddDefaulted_GetRef();
						S.Op=A.Op; S.Arg=A.Arg; S.Seconds=A.Seconds;
						if (S.Op=="Loop") S.Limit=2;
						Changed(); Draw(); Rows->ScrollToEnd();
					}
					return FReply::Handled();
				})[SNew(STextBlock).Text(Text(Caption)).AutoWrapText(true)]];
		}
		if (Group.IsEmpty()) Actions->AddSlot().Padding(2,10)[Label(TEXT("没有匹配动作，试试「全部分组」或清空搜索词。"))];
	}

	Widget Argument(int32 I)
	{
		const FName Op=Steps[I].Op;
		static const TSet<FName> NoArg={"FindEnemy","FindPlayer","MoveHome","SavePosition","ReturnToPosition","ResetSpeed","ClearFocus","IsVacant","CanInteract","OwnsSlot","HasTarget","CanSeeTarget","IsHostile","WaitForVacancy","StunTarget","MoveTo","PatrolPoint","NextGuest","UseTarget","StopMove","AttackOnce","FaceTarget","ReserveObject","Interact","ReleaseObject","Serve","Wait","Chance","End"};
		if (NoArg.Contains(Op) && Steps[I].Arg.IsEmpty()) return SNullWidget::NullWidget;
		TArray<FString> Options=FTownProgram::Options(Op);
		FName Category;
		if (Op=="TargetInArea" || Op=="InArea" || Op=="WaitForTargetArea") Category="Area";
		if (Op=="HasState" || Op=="WaitUntil" || Op=="AddState" || Op=="RemoveState" || Op=="TargetHasState") Category="State";
		if (!Category.IsNone())
		{
			const auto Root=FGameplayTag::RequestGameplayTag(Category,false);
			if (Root.IsValid())
				for (const auto& Child : UGameplayTagsManager::Get().RequestGameplayTagChildren(Root)) Options.Add(Child.ToString());
			Options.Sort();
		}
		if (Op=="TargetAbility")
		{
			if (auto* Table=TownDefinitions::Load(TEXT("DT_AbilityDefinitions")))
				Table->ForeachRow<FNPCAbilityDefinitionRow>(TEXT("Ability options"),[&](FName,const FNPCAbilityDefinitionRow& Def){
					if (!Def.bPassive) Options.Add(Def.AbilityTag.ToString());
				});
		}
		if (Options.IsEmpty())
		{
			const TCHAR* Placeholder=Op=="WaitRandom"?TEXT("最短秒数"):Op=="SetSpeed"?TEXT("厘米/秒"):
				Op=="TargetActivity" || Op=="WaitForTargetActivity"?TEXT("活动名称或行号"):
				Op=="RememberTarget" || Op=="RecallTarget"?TEXT("临时槽名"):Op=="Abort"?TEXT("失败原因（选填）"):TEXT("参数");
			return SNew(SEditableTextBox).Text(Text(Steps[I].Arg)).HintText(Text(Placeholder))
				.OnTextChanged_Lambda([this,I](const FText& V){if(Steps.IsValidIndex(I)){Steps[I].Arg=V.ToString();Changed();}});
		}
		return SNew(SComboButton).OnGetMenuContent_Lambda([this,I,Op,Options]()->Widget{
			FMenuBuilder Menu(true,nullptr);
			for (const auto& Value : Options)
				Menu.AddMenuEntry(Text(OptionLabel(Value)), FText(), FSlateIcon(),
					FUIAction(FExecuteAction::CreateLambda([this,I,Value,Op]{
						if (Steps.IsValidIndex(I) && Steps[I].Op==Op) {Steps[I].Arg=Value;Changed();}
					})));
			return Menu.MakeWidget();
		}).ButtonContent()[SNew(STextBlock).Text_Lambda([this,I]{
			if (!Steps.IsValidIndex(I)) return FText::GetEmpty();
			return Steps[I].Arg.IsEmpty()?Text(TEXT("请选择参数")):Text(OptionLabel(Steps[I].Arg));
		})];
	}

	void RefreshLibrary()
	{
		Library->ClearChildren();
		if (auto* Table=Definitions())
			Table->ForeachRow<FNPCAbilityDefinitionRow>(TEXT("Studio"),[this](FName Name,const auto& Def){
				const FString Title=Def.DisplayName.TrimStartAndEnd();
				const FString Caption=Title.IsEmpty()?Name.ToString():Title;
				FString Tip=Name.ToString()+TEXT("  ·  ")+Def.AbilityTag.ToString();
				if (!Def.Description.IsEmpty()) Tip+=TEXT("\n")+Def.Description;
				Widget Entry=Def.Steps.IsEmpty() ? Label(Caption+TEXT("  ·  C++")) :
					Button(Caption,[this,Name,Copy=Def]{ if (CanClose()) Edit(Name,Copy); });
				Entry->SetToolTipText(Text(Tip));
				Library->AddSlot().Padding(0,3)[Entry];
			});
	}
	void Edit(FName Row,const FNPCAbilityDefinitionRow& Def)
	{
		ForgetConversation();
		Prompt->SetText(FText::GetEmpty());
		EditingRow=Row;
		DefaultScope=Def.DefaultTargetScope;
		Steps=Def.Steps;
		Key->SetText(Row.IsNone()?FText::GetEmpty():Text(Row.ToString()));
		TitleInput->SetText(Text(Def.DisplayName));
		NotesInput->SetText(Text(Def.Description));
		ResetReview(); FailAt=0;
		if (Behavior) Behavior->Refresh(true);
		Dirty=false;
		Draw();
		Status=Row.IsNone()?TEXT("填写英文标识并添加动作。中文名称和注释可选。"):
			Def.AbilityTag.ToString()+TEXT("   ·   修改英文标识可另存。只改中文名称和注释会保留原引用。");
	}

	void ApplyDraft(FNPCAbilityDefinitionRow& Def,FName Row) const
	{
		const FString Title=TitleInput->GetText().ToString().TrimStartAndEnd();
		const FString Notes=NotesInput->GetText().ToString().TrimStartAndEnd();
		// Replacing an existing ID from a fresh draft should not erase its notes.
		// Opening that row explicitly also permits clearing either field.
		if (Row==EditingRow || !Title.IsEmpty()) Def.DisplayName=Title;
		if (Row==EditingRow || !Notes.IsEmpty()) Def.Description=Notes;
		Def.AbilityClass=UNPCAbility_Program::StaticClass();
		Def.Steps=Steps;
		Def.DefaultTargetScope=DefaultScope;
		Def.RequiredFunctions=FTownProgram::Functions(Steps);
	}
	void Draw()
	{
		Rows->ClearChildren();
		if (!Steps.IsEmpty())
		{
			Rows->AddSlot().Padding(0,4)[Label(TEXT("步骤所需功能   ·   ")+FunctionNames(Steps),true)];
			const FString Roles=BindingNames(Steps);
			if (Steps.ContainsByPredicate([](const FTownAction& S){return S.Op=="AttackOnce";}))
				Rows->AddSlot().Padding(0,3)[Label(TEXT("先查找并靠近目标 NPC。每天只表演一次时，请在 NPC Studio 对应时段勾选「每时段只执行一次」。"))];
			if (!Roles.IsEmpty())
				Rows->AddSlot().Padding(0,3)[Label(TEXT("交互目标   ·   ")+Roles+TEXT("    ·    同类型沿用日程或反应的目标"))];
			if (Steps.ContainsByPredicate([](const FTownAction& S){return S.Op=="PlayAnimation" && S.Arg=="Sleep";}) &&
				!Steps.ContainsByPredicate([](const FTownAction& S){return S.Op=="Interact" || S.Op=="ReserveObject";}))
				Rows->AddSlot().Padding(0,3)[Label(TEXT("当前仅播放睡眠姿势。需要占用床位时，请在到达后执行 Interact。"))];
		}
		for(int32 I=0;I<Steps.Num();++I)
		{
			const auto& S=Steps[I];
			static const TSet<FName> Timed={"WaitForVacancy","WaitForTargetNear","WaitForTargetArea","WaitForTargetActivity","Gesture","FollowTarget","WaitRandom","StunTarget","MoveTo","MoveAway","Wander","MoveHome","ReturnToPosition","Wait","WaitUntil","Chance"};
			const bool bTime=Timed.Contains(S.Op) || S.Seconds!=0.f;
			const bool bBranch=S.Op!="End" && S.Op!="Abort" && S.Op!="Loop" && S.Op!="Jump";
			const bool bTimeout=S.Op.ToString().StartsWith(TEXT("WaitFor")) || S.Op=="WaitUntil" ||
				S.Op=="Wander" || S.Op=="MoveTo" || S.Op=="MoveHome" || S.Op=="ReturnToPosition" || S.Op=="MoveAway";
			const auto* Unit=S.Op=="Chance"?TEXT("概率"):S.Op=="WaitRandom"?TEXT("最长秒数"):bTimeout?TEXT("超时秒数"):TEXT("持续秒数");
			auto Num=[this,I](int32 FTownAction::* Field,int32 Max)->Widget{
				return SNew(SBox).WidthOverride(52)[SNew(SSpinBox<int32>).MinValue(0).MaxValue(Max).Value(Steps[I].*Field)
					.OnValueChanged_Lambda([this,I,Field](int32 V){if(Steps.IsValidIndex(I)){Steps[I].*Field=V;Changed();}})];
			};
			Rows->AddSlot().Padding(0,3)[SNew(SBorder).Padding(7)
				[SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)[Label(FString::Printf(TEXT("%02d   %s    ·    %s"),I+1,*S.Op.ToString(),*Hint(S.Op)),true)]
						+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("↑"),[this,I]{Move(I,I-1);})]
						+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("↓"),[this,I]{Move(I,I+1);})]
						+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("移除"),[this,I]{Steps.RemoveAt(I);Changed();Draw();})]]
					+ SVerticalBox::Slot().AutoHeight().Padding(0,4,0,0)
					[SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1)[Argument(I)]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(6,0)[bTime?Label(Unit):SNullWidget::NullWidget]
						+ SHorizontalBox::Slot().AutoWidth()[SNew(SBox).Visibility(bTime?EVisibility::Visible:EVisibility::Collapsed).WidthOverride(66)
							[SNew(SSpinBox<float>).MinValue(0).MaxValue(S.Op=="Chance"?1.f:S.Op=="StunTarget"?30.f:3600.f).Value(S.Seconds)
							.OnValueChanged_Lambda([this,I](float V){if(Steps.IsValidIndex(I)){Steps[I].Seconds=V;Changed();}})]]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(6,0)[bBranch?Label(TEXT("失败行")):SNullWidget::NullWidget]
						+ SHorizontalBox::Slot().AutoWidth()[bBranch?Num(&FTownAction::OnFailure,64):SNullWidget::NullWidget]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(6,0)[S.Op=="Loop"?Label(TEXT("次数")):bBranch?Label(TEXT("重试")):SNullWidget::NullWidget]
						+ SHorizontalBox::Slot().AutoWidth()[S.Op=="Loop" || bBranch?Num(&FTownAction::Limit,S.Op=="Loop"?256:5):SNullWidget::NullWidget]
					]]];
		}
	}
	void Move(int32 I,int32 To)
	{
		if (Steps.IsValidIndex(To)) {Steps.Swap(I,To);Changed();Draw();Status=TEXT("行号已改变，请复核跳转和失败行。");}
	}
	bool Check()
	{
		if (!FTownProgram::Validate(Steps,Status)) return false;
		Status=TEXT("流程校验通过 · 未验证实际场景、导航或需求匹配");return true;
	}
	void Example(int32 Index=0)
	{
		ForgetConversation();
		ProposalScope=ETownTargetScope::Inherit;
		Behavior->Refresh(true);
		ResetReview();
		bMayAdopt=true; // Only the local built-in examples bypass model review.
		auto Add=[this](FName Op,FString Arg,float Seconds=0.f){ auto& S=Proposal.AddDefaulted_GetRef();S.Op=Op;S.Arg=Arg;S.Seconds=Seconds; };
		if (Index==1)
		{
			Add("FindPlayer",""); Add("MoveTo","",12); Add("FaceTarget",""); Add("PlayEmote","Wave");
			Proposal.Last().OnFailure=6;
			Add("Jump","7"); Add("Gesture","Nod",.6f); Add("SayRandom",TEXT("你好呀！|今天过得怎么样？")); Add("Wait","",2);
			Reply=TEXT("向玩家问候 · 靠近后挥手。如果模型不支持挥手，改成点头，再随机问好。");
			return;
		}
		if (Index==2)
		{
			Add("CheckWeather","Rainy"); Proposal.Last().OnFailure=6;
			Add("Say",TEXT("下雨了，回家吧。")); Add("MoveHome",""); Add("WaitRandom","3",6); Add("End","");
			Add("Wander","500",15); Add("Gesture","LookAround",2);
			Reply=TEXT("雨天收工 · 出生城镇有雨就回出生点，其余情况在附近走走，环顾四周。");
			return;
		}
		if (Index==3)
		{
			Add("FindLocalNPC","100001"); Add("RememberTarget",TEXT("铁匠")); Add("FindObject","Interact.Forge");
			Add("MoveTo","",20); Add("RecallTarget",TEXT("铁匠")); Add("WaitForTargetArea","Area.Town.Smithy",15);
			Proposal.Last().OnFailure=11;
			Add("MoveTo","",10); Add("StunTarget","",5); Add("Say",TEXT("先歇一会吧。")); Add("End","");
			Add("Say",TEXT("他还没回来，先走了。")); Add("MoveHome","");
			Reply=TEXT("等铁匠回店 · 找本镇铁匠，走到可用炉子旁，找回同一人。等到人在铁匠铺就靠近并眩晕 5 秒，超时则回出生点。需铺设对应区域。");
			return;
		}
		if (Index==4)
		{
			Add("SavePosition",""); Add("FindPlayer",""); Add("SetSpeed","380"); Add("FollowTarget","160",6);
			Proposal.Last().OnFailure=5;
			Add("ResetSpeed",""); Add("ReturnToPosition","",20);
			Reply=TEXT("跟随再返回 · 记录原位，临时加快步速跟随玩家 6 秒。跟随失败也恢复步速并返回。");
			return;
		}
		if (Index==5)
		{
			Add("GetBinding","Interact.TavernSeat"); Add("WaitForVacancy","",10); Proposal.Last().OnFailure=8;
			Add("MoveTo","",20); Add("Interact",""); Add("WaitRandom","3",8); Add("ReleaseObject",""); Add("End","");
			Add("Say",TEXT("没空位，改天再来。")); Add("Wait","",2);
			Reply=TEXT("等待指定座位 · 对已加载的座位最多等 10 秒，到达后再尝试入座。等空位期间不会预占座位。");
			return;
		}
		Add("GetBinding","Interact.Bed"); Add("MoveTo","",30); Add("Interact",""); Add("Wait","",30); Add("ReleaseObject","");
		Reply=TEXT("离线模板 · 沿用日程中的床，交互 30 秒后释放。私人床位请在日程选择实例绑定。");
	}
	void Adopt()
	{
		if (!CanAdopt()) return;
		if (Dirty && FMessageDialog::Open(EAppMsgType::YesNo,Text(TEXT("替换当前未发布的步骤？")))!=EAppReturnType::Yes) return;
		DefaultScope=ProposalScope;
		bPreviewEditing=true;
		Behavior->Refresh(true);
		Steps=MoveTemp(Proposal); Key->SetText(FText::GetEmpty());Changed(); ResetReview();Draw();Check();
	}
	void Publish();
	void Commit(UDataTable* Table,FName Row,const FString& AbilityName);
	void Generate(bool bRevision=false);
	void ReadResponse();
	void ShowResult(const TSharedPtr<FJsonObject>& Result, bool bHistory=false);
	EActiveTimerReturnType Poll(double,float);
};

void SAbilityPanel::Publish()
{
	if (!GEditor || GEditor->IsPlaySessionInProgress() || GEditor->PlayWorld) { Status=TEXT("请先结束 PIE");return; }
	if (!Check()) return;
	auto* Table=Definitions();
	if (!Table || !TownDefinitions::Sync(Status)) return;
	const FString Name=Key->GetText().ToString().TrimStartAndEnd();
	if (!ValidName(Name)) {Status=TEXT("英文标识需以英文字母开头，只允许英文、数字和下划线，最多 48 字符。中文请填在中文名称或注释中。");return;}
	const FName Row(*Name);
	const auto* Existing=Table->FindRow<FNPCAbilityDefinitionRow>(Row,TEXT("Studio"),false);
	if (Existing && Existing->AbilityClass!=UNPCAbility_Program::StaticClass())
	{Status=TEXT("不能覆盖 C++ 能力，请使用其他英文标识。");return;}
	const FString AbilityName=Existing?Existing->AbilityTag.ToString():TEXT("Ability.")+Name;
	if (!Existing)
	{
		for (FName Other : Table->GetRowNames())
			if (Table->FindRow<FNPCAbilityDefinitionRow>(Other,TEXT("Check"))->AbilityTag.GetTagName()==FName(*AbilityName))
			{Status=TEXT("标签已被其他行使用");return;}
	}
	const FString Title=TitleInput->GetText().ToString().TrimStartAndEnd();
	const FString Caption=Title.IsEmpty()?AbilityName:Title+TEXT(" · ")+AbilityName;
	const FString Question=Existing?TEXT("更新共享能力 ")+Caption+TEXT("？所有使用者下次载入时都会使用新定义。"):
		TEXT("登记标签并发布专属能力 ")+Caption+TEXT("？");
	if (FMessageDialog::Open(EAppMsgType::YesNo,Text(Question))!=EAppReturnType::Yes) {Status=TEXT("已取消发布");return;}
	Commit(Table,Row,AbilityName);
}

void SAbilityPanel::Commit(UDataTable* Table,FName Row,const FString& AbilityName)
{
	const auto* Existing=Table->FindRow<FNPCAbilityDefinitionRow>(Row,TEXT("Studio"),false);
	const bool Replacing=Existing!=nullptr;
	const FNPCAbilityDefinitionRow Previous=Existing?*Existing:FNPCAbilityDefinitionRow();
	auto Def=Previous;
	auto GetTag=[&]{return FGameplayTag::RequestGameplayTag(FName(*AbilityName),false);};
	if (!GetTag().IsValid()) IGameplayTagsEditorModule::Get().AddNewGameplayTagToINI(AbilityName,TEXT("EcoForge Ability Studio"));
	Def.AbilityTag=GetTag();
	if (!Def.AbilityTag.IsValid()) {Status=TEXT("标签未能登记，未修改定义表。");return;}
	ApplyDraft(Def,Row);
	Table->AddRow(Row,Def);
	Table->MarkPackageDirty();
	if (!TownDefinitions::Save(Table))
	{
		if (Replacing) Table->AddRow(Row,Previous); else Table->RemoveRow(Row);
		Table->GetOutermost()->SetDirtyFlag(false);
		Status=TEXT("保存失败，表已还原。新注册的标签可能仍在配置中。");
		return;
	}
	ForgetConversation(); ResetReview(); Behavior->Refresh(true);
	EditingRow=Row;
	TitleInput->SetText(Text(Def.DisplayName));
	NotesInput->SetText(Text(Def.Description));
	Dirty=false;RefreshLibrary();
	if (!TownDefinitions::Sync(Status)) { Status=TEXT("原生表已保存，导出失败 · ")+Status;return; }
	Status=TEXT("已发布 ")+AbilityName+TEXT(" · 下次进入 PIE 生效");
	if (Notify && !Def.bDefaultGranted)
	{
		FString Info=AbilityName+TEXT(" · 组合能力\n所需功能  ")+FunctionNames(Steps);
		const FString Roles=BindingNames(Steps);
		if (!Roles.IsEmpty()) Info+=TEXT("\n交互目标  ")+Roles;
		Notify(AbilityName,Info);
	}
}

static TSharedRef<FJsonObject> BuildAbilityRequest(const FString& Brief)
{
	auto Request=MakeShared<FJsonObject>();
	Request->SetStringField(TEXT("provider"),TEXT("codex"));
	Request->SetStringField(TEXT("prompt"),Brief);
	TArray<TSharedPtr<FJsonValue>> Ops;
	auto Hints=MakeShared<FJsonObject>();
	for (const auto& Pair : FTownProgram::Actions())
	{
		const auto Name=Pair.Key.ToString();
		Ops.Add(MakeShared<FJsonValueString>(Name));
		FString BriefHint=Hint(Pair.Key);
		if (Pair.Key=="PlayEmote")
			for (const auto& Key : FTownProgram::Options(Pair.Key)) BriefHint+=TEXT(" / ")+OptionLabel(Key);
		Hints->SetStringField(Name,BriefHint);
	}
	Request->SetArrayField(TEXT("actions"),Ops);
	Request->SetObjectField(TEXT("hints"),Hints);
	return Request;
}

void SAbilityPanel::Generate(bool bRevision)
{
	if (Proc.IsValid() || (bRevision && (Reply.IsEmpty() || PromptChanged() || !Dialogue->HasInput()))) return;
	if (Prompt->GetText().ToString().TrimStartAndEnd().IsEmpty()) {Status=TEXT("请先输入需求");return;}
	const FString Root=FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	const FString Tools=Root/TEXT("Tools/EcoForge_Pipeline");
	FString Python=FPlatformMisc::GetEnvironmentVariable(TEXT("ECOFORGE_PYTHON"));
	if (Python.IsEmpty()) Python=Tools/TEXT(".venv/Scripts/python.exe");
	Dir=Root/TEXT("Saved/AbilityStudio")/FGuid::NewGuid().ToString(EGuidFormats::Digits);
	const auto Request=BuildAbilityRequest(Prompt->GetText().ToString());
	if (bRevision && !Dialogue->Prepare(Request)) return;
	FString Json;
	if (!IFileManager::Get().MakeDirectory(*Dir,true) || !FJsonSerializer::Serialize(Request,TJsonWriterFactory<>::Create(&Json)) ||
		!FFileHelper::SaveStringToFile(Json,*(Dir/TEXT("request.json")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{Status=TEXT("无法写入临时请求");return;}
	const FString Args=FString::Printf(TEXT("-B -X utf8 \"%s\" \"%s\""),*(Tools/TEXT("ability_studio.py")),*Dir);
	Proc=FPlatformProcess::CreateProc(*Python,*Args,false,true,true,nullptr,0,*Tools,nullptr);
	if (!Proc.IsValid()) {Status=TEXT("Python 启动失败，已保留编辑内容");return;}
	bContinuing=bRevision;
	Status=bRevision?TEXT("正在根据补充要求重新筛选动作并修改方案…"):TEXT("Codex 正在筛选动作并参考只读 C++ 实现生成草稿 · 当前编辑内容保留");
	RegisterActiveTimer(.15f,FWidgetActiveTimerDelegate::CreateSP(this,&SAbilityPanel::Poll));
}

EActiveTimerReturnType SAbilityPanel::Poll(double,float)
{
	if (FPlatformProcess::IsProcRunning(Proc))
	{
		if (FPaths::FileExists(Dir/TEXT("reviewing"))) Status=TEXT("正在独立复评实际步骤、目标和分支…");
		return EActiveTimerReturnType::Continue;
	}
	FPlatformProcess::CloseProc(Proc);Proc.Reset();
	ReadResponse();
	return EActiveTimerReturnType::Stop;
}

void SAbilityPanel::ReadResponse()
{
	FString Json;
	TSharedPtr<FJsonObject> Result;
	if (!FFileHelper::LoadFileToString(Json,*(Dir/TEXT("response.json"))) ||
		!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Result)) Result.Reset();
	FString State;
	if (!Result || !Result->TryGetStringField(TEXT("status"),State) || State=="error" ||
		(bContinuing && !Result->HasTypedField<EJson::Object>(TEXT("conversation"))))
	{
		FString Why;
		if (Result) Result->TryGetStringField(TEXT("summary"),Why);
		Status=TEXT("生成未完成，原方案与输入已保留。")+Why;
		return;
	}
	ShowResult(Result);
	IFileManager::Get().DeleteDirectory(*Dir,false,true);
}

void SAbilityPanel::ShowResult(const TSharedPtr<FJsonObject>& Result, bool bHistory)
{
	Behavior->Refresh(true);
	ResetReview();
	Dialogue->SetResponse(Result);
	LastResponse=Dialogue->HasThread()?Result:nullptr;
	bHistorical=bHistory;
	ReviewedPrompt=LastResponse ? Dialogue->FirstPrompt():Prompt->GetText().ToString().TrimStartAndEnd();
	Status=TEXT("生成未完成，请检查 Python 与模型配置。");
	if (Result)
	{
		FString ScopeKey;
		Result->TryGetStringField(TEXT("defaultTargetScope"),ScopeKey);
		ProposalScope=TownScopeOptions::Parse(ScopeKey);
		const auto State=Result->GetStringField(TEXT("status"));
		const FString Prefix=FString(State=="full"?TEXT("满足"):State=="partial"?TEXT("部分满足"):TEXT("未生成"))+TEXT(" · ");
		const auto Revision=Dialogue->UpdateText(Result);
		Reply=Prefix+Result->GetStringField(TEXT("summary"));
		if (!Revision.IsEmpty()) Reply+=TEXT("\n")+Revision;
		for (auto Gap : Result->GetArrayField(TEXT("gaps"))) Reply+=TEXT("\n未满足 · ")+Gap->AsString();
		TArray<FString> Names;
		const TArray<TSharedPtr<FJsonValue>>* Supplied=nullptr;
		if (Result->TryGetArrayField(TEXT("sourceActions"),Supplied) && !Supplied->IsEmpty())
		{
			for (const auto& Item : *Supplied) Names.Add(Item->AsString());
			Reply+=TEXT("\n已提供 C++ 实现 · ")+FString::Join(Names,TEXT("、"));
		}
		if (State=="full" || State=="partial")
			for (auto Item : Result->GetArrayField(TEXT("steps")))
			{
				auto O=Item->AsObject();
				FString Op;
				if (!O || !O->TryGetStringField(TEXT("Op"),Op) || !Names.Contains(Op) ||
					!FTownProgram::Actions().Contains(FName(*Op)))
				{
					Proposal.Reset();
					Reply=TEXT("未生成 · 返回的动作不在本次可组合的动作列表内。");
					Status=TEXT("已保留当前编辑。");
					return;
				}
				auto& S=Proposal.AddDefaulted_GetRef();
				S.Op=FName(*Op);S.Arg=O->GetStringField(TEXT("Arg"));
				S.Seconds=O->GetNumberField(TEXT("Seconds"));S.Limit=O->GetIntegerField(TEXT("Limit"));
				S.OnFailure=O->GetIntegerField(TEXT("OnFailure"));
			}
		if (Proposal.IsEmpty()) Status=TEXT("未生成可用能力，原有编辑保留");
		else if (!FTownProgram::Validate(Proposal,Status))
		{
			Proposal.Reset();
			Reply=TEXT("未生成 · UE 步骤校验失败，已保留当前编辑。");
			Dialogue->AddValidation(Status);
		}
		else
		{
			Reply+=TEXT("\n默认匹配 · ")+TownScopeOptions::DefaultLabel(ProposalScope);
			const auto Peer=StudioReview::Read(Result,State,!Result->GetArrayField(TEXT("gaps")).IsEmpty());
			bMayAdopt=Peer.bAllowed;
			bShowReview=true;
			ReviewBox->SetContent(StudioReview::Compare(Reply.RightChop(Prefix.Len()),Peer));
			Status=bHistory ? TEXT("上次生成快照，仅供查看或继续修改。"):
				FString::Printf(TEXT("候选步骤 %d  ·  %s  当前编辑内容保留。"),Proposal.Num(),*Peer.Message);
		}
	}
}

static TWeakPtr<SAbilityPanel> Panel;
void Register()
{
	FGlobalTabmanager::Get()->RegisterNomadTabSpawner(Id,FOnSpawnTab::CreateLambda([](const FSpawnTabArgs&){
		auto NewPanel=SNew(SAbilityPanel);
		Panel=NewPanel;
		return SNew(SDockTab).TabRole(ETabRole::NomadTab)
			.OnCanCloseTab(SDockTab::FCanCloseTab::CreateSP(NewPanel,&SAbilityPanel::CanClose))[NewPanel];
	})).SetDisplayName(Text(TEXT("Ability Studio"))).SetGroup(WorkspaceMenu::GetMenuStructure().GetToolsCategory());
}
void Unregister() { FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(Id); }
void Open(const FString& Prompt,TFunction<void(const FString&,const FString&)> AfterPublish)
{
	FGlobalTabmanager::Get()->TryInvokeTab(Id);
	if (auto UI=Panel.Pin())
	{
		if (!Prompt.IsEmpty())
		{
			if (UI->Proc.IsValid())
			{
				UI->Status=TEXT("当前能力仍在生成，未带入新需求。请完成后回到 NPC Studio 再选一次。");
				return;
			}
			UI->ForgetConversation(); UI->ResetReview(); UI->Behavior->Refresh(true);
			UI->Prompt->SetText(Text(Prompt));
			UI->Status=TEXT("已从 NPC Studio 带入一项能力需求。仅更新描述，尚未生成，原有步骤保持不变。");
		}
		UI->Notify=MoveTemp(AfterPublish);
	}
}

#if WITH_DEV_AUTOMATION_TESTS
static TSharedPtr<FJsonObject> ReviewFixture()
{
	TSharedPtr<FJsonObject> Data;
	const FString Json=TEXT(R"({"status":"full","summary":"原地等待 3 秒，随后说「收工了」。","gaps":[],"sourceActions":["Wait","Say","End"],
		"defaultTargetScope":"Inherit","steps":[{"Op":"Wait","Arg":"","Seconds":1,"OnFailure":0,"Limit":0},
		{"Op":"Say","Arg":"收工了","Seconds":0,"OnFailure":0,"Limit":0},{"Op":"End","Arg":"","Seconds":0,"OnFailure":0,"Limit":0}],
		"independentReview":{"status":"blocked","items":[
		{"number":1,"requirement":"原地等待 3 秒","verdict":"unmet","evidence":["步骤1"],"reason":"Wait 只等待 1 秒，比要求少了 2 秒。"},
		{"number":2,"requirement":"随后说「收工了」","verdict":"met","evidence":["步骤2"],"reason":"等待结束后执行 Say，台词一致。"}]}})");
	FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Data);
	return Data;
}

class FAbilityPreview : public IAutomationLatentCommand
{
	TSharedPtr<SWindow> Window;
	TSharedPtr<SAbilityPanel> Preview;
	int32 Frames=0;
public:
	virtual bool Update() override
	{
		if (!Window)
		{
			Window=SNew(SWindow).Title(Text(TEXT("Ability Studio"))).ClientSize(FVector2D(1260,795))[SAssignNew(Preview,SAbilityPanel)];
			FSlateApplication::Get().AddWindow(Window.ToSharedRef());
			Preview->Example();
			Preview->Adopt();
			Preview->Key->SetText(Text(TEXT("ReturnToBed")));
			Preview->TitleInput->SetText(Text(TEXT("回家睡觉")));
			Preview->NotesInput->SetText(Text(TEXT("走到日程指定的床位，睡眠 30 秒后释放。\n私人床位请在日程选择实例绑定。")));
			Preview->Status=FTownProgram::Simulate(Preview->Steps);
			return false;
		}
		if (++Frames!=16 && Frames!=34 && Frames!=52) return false;
		TArray<FColor> Pixels;
		FIntVector Size;
		if (FSlateApplication::Get().TakeScreenshot(Preview.ToSharedRef(),Pixels,Size))
		{
			for (auto& Pixel : Pixels) Pixel.A=255;
			TArray64<uint8> Bytes;
			FImageUtils::PNGCompressImageArray(Size.X,Size.Y,Pixels,Bytes);
			FFileHelper::SaveArrayToFile(Bytes,*(FPaths::ProjectLogDir()/(Frames==16?TEXT("Ability-Studio.png"):Frames==34?TEXT("Ability-Behavior.png"):TEXT("Ability-Review.png"))));
		}
		if (Frames==16) { Preview->Example(3); return false; }
		if (Frames==34)
		{
			Preview->Prompt->SetText(Text(TEXT("原地等待 3 秒，随后说「收工了」。")));
			Preview->ShowResult(ReviewFixture());
			return false;
		}
		Window->RequestDestroyWindow();
		return true;
	}
};
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAbilityEditorTest,"EcoForge.Studio.AbilityDraft",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FAbilityEditorTest::RunTest(const FString&)
{
	if(FParse::Param(FCommandLine::Get(),TEXT("StudioScreenshots"))) { ADD_LATENT_AUTOMATION_COMMAND(FAbilityPreview()); }
	const auto Request=BuildAbilityRequest(TEXT("沿用日程选择的床，走过去实际占用床位睡眠 30 秒，随后释放床位。不要用播放动画代替交互。"));
	const auto Hints=Request->GetObjectField(TEXT("hints"));
	for (const auto& Pair : FTownProgram::Actions())
		TestFalse(TEXT("Every allowed action has a brief"),Hints->GetStringField(Pair.Key.ToString()).IsEmpty());
	TestEqual(TEXT("Only registered primitives"),Request->GetArrayField(TEXT("actions")).Num(),FTownProgram::Actions().Num());
	TSet<FName> Displayed;
	for (const auto& A : Catalog())
	{
		TestTrue(A.Label,FTownProgram::Actions().Contains(A.Op) && !Displayed.Contains(A.Op) && Hint(A.Op).Contains(A.Label));
		Displayed.Add(A.Op);
	}
	TestEqual(TEXT("Every action appears exactly once"),Displayed.Num(),FTownProgram::Actions().Num());
	if (FParse::Param(FCommandLine::Get(),TEXT("StudioScreenshots")))
	{
		FString Json;
		TestTrue(TEXT("Save offline request fixture"),FJsonSerializer::Serialize(Request,TJsonWriterFactory<>::Create(&Json)) &&
			FFileHelper::SaveStringToFile(Json,*(FPaths::ProjectLogDir()/TEXT("AbilityStudio-SampleRequest.json")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM));
	}
	auto UI=SNew(SAbilityPanel);
	{
		const auto Sample=ReviewFixture();
		UI->ShowResult(Sample);
		UI->Adopt();
		TestTrue(TEXT("Blocked list remains visible but cannot replace the program"),!UI->bMayAdopt &&
			UI->Steps.IsEmpty() && UI->Proposal.Num()==3 && UI->BehaviorReport().Lines[0].Title.Contains(TEXT("仅供查看")));
		const auto Review=Sample->GetObjectField(TEXT("independentReview"));
		Review->SetStringField(TEXT("status"),TEXT("passed"));
		UI->ShowResult(Sample);
		TestFalse(TEXT("An overall pass cannot override an unmet item"),UI->bMayAdopt);
		Review->GetArrayField(TEXT("items"))[0]->AsObject()->SetStringField(TEXT("verdict"),TEXT("met"));
		Sample->GetArrayField(TEXT("steps"))[0]->AsObject()->SetNumberField(TEXT("Seconds"),3);
		UI->ShowResult(Sample);
		TestTrue(TEXT("Complete independent review permits adoption"),UI->CanAdopt());
		UI->Prompt->SetText(Text(TEXT("等待 5 秒")));
		UI->Adopt();
		TestTrue(TEXT("A changed prompt cannot adopt an old review"),!UI->CanAdopt() && UI->Steps.IsEmpty());
		Sample->RemoveField(TEXT("independentReview"));
		UI->ShowResult(Sample);
		UI->Adopt();
		TestTrue(TEXT("Old response cannot reuse preceding approval"),!UI->bMayAdopt && UI->Steps.IsEmpty());
	}
	TestEqual(TEXT("List shows all actions"),UI->VisibleActions,Catalog().Num());
	UI->DrawActions(TEXT("钓鱼"));
	TestEqual(TEXT("Search includes localized clip choices"),UI->VisibleActions,1);
	UI->ActionGroup=TEXT("等待与同步");
	UI->DrawActions(TEXT("target"));
	TestEqual(TEXT("Group plus English search"),UI->VisibleActions,3);
	UI->ActionGroup.Reset();
	UI->DrawActions(TEXT(""));
	for (int32 Index=5; Index>=0; --Index)
	{
		UI->Example(Index);
		const auto Report=UI->BehaviorReport();
		TestTrue(TEXT("Candidate can be reviewed before adoption"),UI->HasPreview() && Report.Lines[0].Title.Contains(TEXT("待采用方案")) &&
			Report.Lines.Num()==UI->Proposal.Num()+2 && UI->Steps.IsEmpty());
		FString Error;
		bool bValid=FTownProgram::Validate(UI->Proposal,Error);
		TestTrue(FString::Printf(TEXT("Example %d · %s"),Index,*Error),bValid);
		TestEqual(TEXT("Only seat and bed templates need a schedule object"),FTownProgram::NeedsObject(UI->Proposal),Index==0 || Index==5);
		UI->Steps=UI->Proposal;
		UI->Draw();
		UI->Steps.Reset();
	}
	UI->Draw();
	TestTrue(TEXT("Proposal is separate from edit"),UI->Steps.IsEmpty() && UI->Proposal.Num()==5);
	UI->Adopt();
	TestTrue(TEXT("Adoption keeps editable preview"),UI->HasPreview() && UI->BehaviorReport().Lines[0].Title.Contains(TEXT("当前编辑")));
	TestTrue(TEXT("Validate offline example"),UI->Dirty && UI->Check());
	// Exercise the production editor and DT serialization on a transient table only.
	{
		const FName Row=TEXT("ReturnToBed");
		const FString Title=TEXT("回家睡觉");
		const FString Notes=TEXT("实际使用床位 30 秒。\n离开后释放，不占用其他床。");
		UI->Key->SetText(Text(Row.ToString()));
		UI->TitleInput->SetText(Text(Title));
		UI->NotesInput->SetText(Text(Notes));
		FNPCAbilityDefinitionRow Def;
		Def.AbilityTag=FGameplayTag::RequestGameplayTag("Ability.Interact");
		UI->ApplyDraft(Def,Row);
		auto* Table=NewObject<UDataTable>(GetTransientPackage(),NAME_None,RF_Transient);
		Table->RowStruct=FNPCAbilityDefinitionRow::StaticStruct();
		Table->AddRow(Row,Def);
		const auto Json=Table->GetTableAsJSON(EDataTableExportFlags::UseJsonObjectsForStructs);
		auto* Loaded=NewObject<UDataTable>(GetTransientPackage(),NAME_None,RF_Transient);
		Loaded->RowStruct=Table->RowStruct;
		const auto Issues=Loaded->CreateTableFromJSONString(Json);
		TestTrue(TEXT("Annotated definition imports without errors"),Issues.IsEmpty());
		const auto* Saved=Loaded->FindRow<FNPCAbilityDefinitionRow>(Row,TEXT("Annotation"),false);
		if (!TestNotNull(TEXT("Annotation survives the DT round trip"),Saved)) return false;
		UI->Edit(NAME_None,{});
		TestTrue(TEXT("New draft clears title and notes"),UI->TitleInput->GetText().IsEmpty() && UI->NotesInput->GetText().IsEmpty() && !UI->Dirty);
		auto Updated=*Saved;
		UI->ApplyDraft(Updated,Row);
		TestTrue(TEXT("Unspecified metadata survives replacement"),Updated.DisplayName==Title && Updated.Description==Notes);
		UI->Edit(Row,*Saved);
		TestTrue(TEXT("Opening the saved row restores designer text and key"),UI->TitleInput->GetText().ToString()==Title &&
			UI->NotesInput->GetText().ToString()==Notes && UI->Key->GetText().ToString()==Row.ToString() && !UI->Dirty);
		UI->NotesInput->SetText(FText::GetEmpty());
		UI->ApplyDraft(Updated,Row);
		TestTrue(TEXT("Intentional clearing retains original tag and steps"),UI->Dirty && Updated.Description.IsEmpty() &&
			Updated.DisplayName==Title && Updated.AbilityTag==Def.AbilityTag && Updated.Steps.Num()==5);
	}
	TestTrue(TEXT("Failure injection"),FTownProgram::Simulate(UI->Steps,1).Contains(TEXT("失败")));
	const auto Functions=FTownProgram::Functions(UI->Steps);
	TestTrue(TEXT("Unique step dependencies in execution order"),Functions==TArray<FName>{"Query","Move","Interact","Time"});
	FNPCAbilityDefinitionRow Example;
	Example.AbilityClass=UNPCAbility_Program::StaticClass();
	Example.Steps=UI->Steps;
	Example.OnDataTableChanged(nullptr,NAME_None);
	TestTrue(TEXT("Native DT derives requirements"),Example.RequiredFunctions==Functions);
	Example.Steps.RemoveAt(1);
	Example.OnDataTableChanged(nullptr,NAME_None);
	TestFalse(TEXT("Re-edit drops removed dependency"),Example.RequiredFunctions.Contains(TEXT("Move")));
	// Optional offline replay of a temporary response. Never generate, adopt or publish here.
	if (FParse::Param(FCommandLine::Get(),TEXT("StudioAbilityReplay")))
	{
		UI->Dir=FPaths::ProjectLogDir()/TEXT("AbilityStudioReplay");
		UI->ReadResponse();
		TestTrue(TEXT("Replayed draft stays separate"),UI->Dirty && UI->Steps.Num()==5 &&
			UI->Reply.Contains(TEXT("已提供 C++ 实现")) && UI->Status.StartsWith(TEXT("候选步骤")));
		if (TestEqual(TEXT("Six screened steps"),UI->Proposal.Num(),6))
		{
			TestTrue(TEXT("Occupy, wait 30s and release"),UI->Proposal[2].Op=="Interact" &&
				UI->Proposal[3].Op=="Wait" && UI->Proposal[3].Seconds==30 && UI->Proposal[4].Op=="ReleaseObject");
			AddInfo(UI->Status);
		}
	}
	UI->Steps[0].OnFailure=4;
	TestTrue(TEXT("Forward recovery"),FTownProgram::Simulate(UI->Steps,1).Contains(TEXT("4.Wait")));
	UI->Steps[0].OnFailure=1;
	TestFalse(TEXT("Reject unbounded branch"),UI->Check());
	UI->Steps[0].Op="Unknown";
	TestFalse(TEXT("Reject missing primitive"),UI->Check());
	TestFalse(TEXT("Reject invalid registration"),ValidName(TEXT("../bad")));
	return true;
}
#endif
}
