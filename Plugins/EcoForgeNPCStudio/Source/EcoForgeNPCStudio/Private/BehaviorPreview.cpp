#include "BehaviorPreview.h"
#include "AbilityStudio.h"
#include "Town/TownProgram.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Text/STextBlock.h"
#include "Styling/CoreStyle.h"
#include "Misc/AutomationTest.h"

namespace StudioBehavior
{
FString Clock(int32 Minute)
{
	return TownTime::Format(Minute);
}

FString Window(int32 Start,int32 End)
{
	return Clock(Start)+(End<Start?TEXT(" – 次日 "):TEXT(" – "))+Clock(End);
}

FString ObjectName(const FString& Tag)
{
	static const TMap<FString,FString> Names={
		{"Interact.Bed",TEXT("床铺")},{"Interact.Forge",TEXT("锻造炉")},{"Interact.BlacksmithStand",TEXT("铁匠工位")},
		{"Interact.TavernSeat",TEXT("酒馆座位")},{"Interact.TavernCounter",TEXT("酒馆柜台")},{"Interact.TavernDoor",TEXT("酒馆门")},
		{"World.PatrolPoint.Town",TEXT("城镇巡逻点")},{"World.WalkPoint.Town",TEXT("城镇散步点")},
		{"World.Camp.Bandit",TEXT("强盗营地")},{"World.RaidTarget.Town",TEXT("攻城目标")}
	};
	const FString* Label=Names.Find(Tag);
	return Label ? *Label+TEXT(" (")+Tag+TEXT(")") : Tag;
}

static FString Describe(const FTownAction& S)
{
	const FName Op=S.Op;
	const FString& A=S.Arg;
	const FString Sec=FString::SanitizeFloat(S.Seconds,0)+TEXT(" 秒");
	const FString Timeout=TEXT("，超时 ")+(S.Seconds>0?Sec:FString(TEXT("30 秒")));
	const FString Person=A.IsEmpty()?TEXT("其他 NPC"):TEXT("编号为 ")+A+TEXT(" 的其他 NPC");
	if (Op=="FindObject")
	{
		const bool bGroup=A.EndsWith(TEXT(",SelfOwner"),ESearchCase::CaseSensitive);
		return TEXT("查找可用的 ")+ObjectName(bGroup?A.LeftChop(10):A)+(bGroup?TEXT("，限自身共享组"):TEXT(""));
	}
	if (Op=="TimeWindow")
	{
		FString Start,End;
		if (A.Split(TEXT("-"),&Start,&End))
			return TEXT("游戏时间在 ")+Window(FCString::Atoi(*Start),FCString::Atoi(*End))+TEXT(" 内，含起点、不含终点");
		return TEXT("时段格式有误 ")+A;
	}
	if (Op=="FindNPC") return TEXT("从全图已加载角色中选最近的 ")+Person;
	if (Op=="FindLocalNPC") return TEXT("找同一出生城镇内最近的 ")+Person+TEXT("，无分区时查全图");
	if (Op=="FindVisibleNPC") return TEXT("找感知半径内、前方无遮挡的最近的 ")+Person;
	if (Op=="FindEnemy") return TEXT("按敌我关系和感知选择最近的可见敌人");
	if (Op=="FindPlayer") return TEXT("选择本地第一位玩家控制的角色");
	if (Op=="GetBinding") return TEXT("按绑定或类型取目标 ")+ObjectName(A)+TEXT("，沿用调用方的匹配设置");
	if (Op=="PatrolPoint") return TEXT("轮流选取日程或反应指定类型的下一个点，更新当前目标");
	if (Op=="NextGuest") return TEXT("从指定座位选取下一位等待服务的顾客");
	if (Op=="UseTarget") return TEXT("重新选中日程或反应传入的初始物件");
	if (Op=="RememberTarget") return TEXT("把当前已加载的目标记在临时槽「")+A+TEXT("」");
	if (Op=="RecallTarget") return TEXT("从「")+A+TEXT("」取回同一实例，已卸载时失败");
	if (Op=="MoveTo") return TEXT("走向当前目标")+Timeout;
	if (Op=="MoveHome") return TEXT("回到出生位置")+Timeout;
	if (Op=="SavePosition") return TEXT("记住自己此刻的位置，覆盖本次能力先前记录的点");
	if (Op=="ReturnToPosition") return TEXT("回到本次记录的位置")+Timeout;
	if (Op=="Wander") return TEXT("在周围 ")+A+TEXT(" 厘米内随机选一个可达点并走过去")+Timeout;
	if (Op=="MoveAway") return TEXT("背离当前目标走 ")+A+TEXT(" 厘米")+Timeout;
	if (Op=="FollowTarget") return TEXT("跟随目标 ")+Sec+TEXT("，保持约 ")+A+TEXT(" 厘米距离");
	if (Op=="SetSpeed") return TEXT("将最大步速改为每秒 ")+A+TEXT(" 厘米，结束或中断时恢复");
	if (Op=="ResetSpeed") return TEXT("恢复本次变速前的步速");
	if (Op=="StopMove") return TEXT("停止当前导航");
	if (Op=="FaceTarget") return TEXT("转向并注视当前目标");
	if (Op=="ClearFocus") return TEXT("取消注视，恢复随行进方向转身");
	if (Op=="Gesture") return TEXT("做动作「")+AbilityStudio::OptionLabel(A)+TEXT("」，持续 ")+Sec;
	if (Op=="PlayEmote") return TEXT("播放一次「")+AbilityStudio::OptionLabel(A)+TEXT("」并等播完，动画不兼容时失败");
	if (Op=="PlayAnimation") return TEXT("切换为「")+AbilityStudio::OptionLabel(A)+TEXT("」姿势，不占位、不等待");
	if (Op=="AttackOnce") return TEXT("向 210 厘米内的目标 NPC 攻击一次并等动作结束，仅播放表现，无伤害。持续日程可再次启动整套动作。");
	if (Op=="SayRandom") return TEXT("从以下台词中随机说一句「")+A.Replace(TEXT("|"),TEXT("」或「"))+TEXT("」");
	if (Op=="ReserveObject") return TEXT("申请占用当前物件的一个位置，暂不交互");
	if (Op=="IsVacant") return TEXT("检查当前物件是否有空位，不占位");
	if (Op=="CanInteract") return TEXT("检查自己能否使用当前物件，考虑工位优先权和营业状态");
	if (Op=="OwnsSlot") return TEXT("检查自己是否已占用当前物件");
	if (Op=="Interact") return TEXT("尝试占位并交互，动作由物件的交互类型决定");
	if (Op=="ReleaseObject") return TEXT("结束交互，释放占位并恢复站姿");
	if (Op=="Serve") return TEXT("在初始座位为当前顾客结单");
	if (Op=="SetDoor") return A=="Open"?TEXT("在操作位置尝试开门"):TEXT("在操作位置尝试关门");
	if (Op=="HasTarget") return TEXT("检查当前目标是否仍在场");
	if (Op=="WithinDistance") return TEXT("检查与当前目标的距离是否在 ")+A+TEXT(" 厘米内");
	if (Op=="CanSeeTarget") return TEXT("检查目标是否在感知半径内、前方且无遮挡");
	if (Op=="IsHostile") return TEXT("检查目标 NPC 是否为敌人，考虑伪装");
	if (Op=="TargetHasState") return TEXT("检查目标 NPC 是否拥有状态 ")+A;
	if (Op=="TargetAbility") return TEXT("检查目标 NPC 是否正在执行能力 ")+A;
	if (Op=="TargetActivity") return TEXT("检查目标 NPC 当前的活动名或日程、反应编号是否为「")+A+TEXT("」");
	if (Op=="InArea") return TEXT("检查自己的实际位置是否在 ")+A+TEXT(" 内");
	if (Op=="TargetInArea") return TEXT("检查目标的实际位置是否在 ")+A+TEXT(" 内");
	if (Op=="CheckWeather") return TEXT("检查出生事件箱的天气是否为")+AbilityStudio::OptionLabel(A);
	if (Op=="CheckRaid") return TEXT("检查出生事件箱的治安是否为")+AbilityStudio::OptionLabel(A);
	if (Op=="Wait") return TEXT("保持当前行为，等待 ")+Sec;
	if (Op=="WaitRandom") return TEXT("随机等待 ")+A+TEXT(" 至 ")+Sec;
	if (Op=="WaitUntil") return TEXT("等自己获得状态 ")+A+TEXT("，最多 ")+Sec;
	if (Op=="WaitForVacancy") return TEXT("等当前物件出现空位，最多 ")+Sec;
	if (Op=="WaitForTargetNear") return TEXT("等目标靠近至 ")+A+TEXT(" 厘米内，最多 ")+Sec;
	if (Op=="WaitForTargetArea") return TEXT("等目标进入 ")+A+TEXT("，最多 ")+Sec;
	if (Op=="WaitForTargetActivity") return TEXT("等目标开始活动「")+A+TEXT("」，最多 ")+Sec;
	if (Op=="HasState") return TEXT("检查自己是否拥有状态 ")+A;
	if (Op=="AddState") return TEXT("给自己添加状态 ")+A+TEXT("，退出时清除本次新增的状态");
	if (Op=="RemoveState") return TEXT("移除本次能力为自己添加的状态 ")+A;
	if (Op=="StunTarget") return TEXT("对 210 厘米内的存活目标 NPC 施加 ")+Sec+TEXT(" 眩晕，独立计时，无伤害");
	if (Op=="SendEvent") return TEXT("发送本地事件「")+A+TEXT("」，通知重新调度");
	if (Op=="Chance") return TEXT("每次尝试有 ")+FString::SanitizeFloat(S.Seconds*100.f,0)+TEXT("% 的概率继续，未命中按失败处理");
	if (Op=="Loop" && S.Limit==1) return TEXT("总次数为 1，不回跳，继续下一步");
	if (Op=="Loop") return TEXT("回到第 ")+A+TEXT(" 步，循环段共执行 ")+FString::FromInt(S.Limit)+TEXT(" 次（含首次），然后继续");
	if (Op=="Jump") return TEXT("直接跳至第 ")+A+TEXT(" 步");
	if (Op=="End") return TEXT("成功结束，清理临时状态和占位");
	if (Op=="Say") return A.IsEmpty()?TEXT("说出反应传入的台词，未提供时无指定台词"):TEXT("说「")+A+TEXT("」");
	if (Op=="Abort") return A.IsEmpty()?TEXT("按失败退出并清理"):TEXT("按失败退出并清理，原因「")+A+TEXT("」");
	return TEXT("未知动作 ")+Op.ToString();
}

// Summarize only the straight-line prefix. A fallback must never read as the next normal action.
FString Opening(const TArray<FTownAction>& Steps)
{
	TArray<FString> Parts;
	for (const auto& S:Steps)
	{
		if (S.Op=="End" && !Parts.IsEmpty()) break;
		if (Parts.Num()>=6) { Parts.Add(TEXT("…")); break; }
		FString Part=AbilityStudio::ActionName(S.Op);
		if (S.Op=="Wait") Part+=TEXT(" ")+FString::SanitizeFloat(S.Seconds,0)+TEXT(" 秒");
		if (S.Op=="StunTarget") Part=TEXT("眩晕目标 ")+FString::SanitizeFloat(S.Seconds,0)+TEXT(" 秒");
		if (S.Op=="AttackOnce") Part+=TEXT("（无伤害）");
		if (S.Op=="PlayAnimation") Part=AbilityStudio::OptionLabel(S.Arg)+TEXT(" 姿势（不占位）");
		if (S.Op=="FindNPC" || S.Op=="FindLocalNPC" || S.Op=="FindVisibleNPC")
			Part=S.Arg.IsEmpty()?Describe(S):Part+TEXT(" ")+S.Arg;
		if (S.Op=="Loop") Part=FString::Printf(TEXT("从第 %s 步起共 %d 次"),*S.Arg,S.Limit);
		Parts.Add(Part);
		if (S.Op=="Loop" || S.Op=="Jump" || S.Op=="Chance" || S.Op=="Abort" || S.Op=="End" || S.OnFailure)
		{
			if (S.Op!="End" && S.Op!="Abort" && Steps.Num()>Parts.Num()) Parts.Add(TEXT("…"));
			break;
		}
	}
	return FString::Join(Parts,TEXT(" → "));
}

void FReport::Program(const TArray<FTownAction>& Steps)
{
	if (Steps.IsEmpty()) { Add(TEXT("暂无步骤"),TEXT("添加原子动作或选用示例后查看。"),ETone::Detail); return; }
	FString Error;
	const bool bValid=FTownProgram::Validate(Steps,Error);
	if (!bValid) Warn(TEXT("流程未通过校验，以下仅为步骤草稿。")+Error);
	else Add(FTownProgram::NeedsObject(Steps)?TEXT("需要日程或反应提供目标物件"):TEXT("无需预先指定物件"),
		TEXT("成功后继续下一步，末步成功即结束。条件不符或超时按失败处理，未指定去向时失败退出。"),ETone::Detail);

	// Mark structurally unreachable lines without simulating random outcomes or expanding loops.
	TSet<int32> Reachable{0};
	if (bValid)
	{
		TArray<int32> Work{0};
		while (!Work.IsEmpty())
		{
			const int32 I=Work.Pop();
			const auto& S=Steps[I];
			auto Visit=[&](int32 Next){
				if (Steps.IsValidIndex(Next) && !Reachable.Contains(Next)) { Reachable.Add(Next); Work.Add(Next); }
			};
			if (S.Op=="End" || S.Op=="Abort") continue;
			if (S.Op=="Jump" || (S.Op=="Loop" && S.Limit>1)) Visit(FCString::Atoi(*S.Arg)-1);
			if (S.Op!="Jump" && !(S.Op=="Chance" && S.Seconds==0)) Visit(I+1);
			if (S.OnFailure) Visit(S.OnFailure-1);
		}
	}
	for (int32 I=0;I<Steps.Num();++I)
	{
		const auto& S=Steps[I];
		const bool bSkip=bValid && !Reachable.Contains(I);
		const FString Title=FString::Printf(TEXT("%02d   %s   ·   %s%s"),I+1,*AbilityStudio::ActionName(S.Op),*S.Op.ToString(),bSkip?TEXT("  ·  无路径到达"):TEXT(""));
		FString Body=Describe(S);
		if (S.Op!="Loop" && (S.Limit || S.OnFailure))
		{
			Body+=TEXT("\n失败 → ");
			if (S.Limit) Body+=FString::Printf(TEXT("每隔 0.5 秒重试，最多 %d 次，仍失败则"),S.Limit);
			Body+=S.OnFailure?FString::Printf(TEXT("转到第 %d 步"),S.OnFailure):FString(TEXT("退出"));
		}
		Add(Title,Body,bSkip?ETone::Detail:ETone::Action);
	}
}

void SPreview::Construct(const FArguments& Args)
{
	Read=Args._Read;
	ChildSlot[SNew(SBorder).Padding(5).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
		.BorderBackgroundColor(FLinearColor(.014f,.022f,.026f))
		[SAssignNew(Scroll,SScrollBox)]];
}

void SPreview::Refresh(bool bResetScroll)
{
	if (bResetScroll)
	{
		Scroll->ClearChildren();
		Scroll->ScrollToStart();
	}
	if (bQueued) return;
	bQueued=true;
	RegisterActiveTimer(.06f,FWidgetActiveTimerDelegate::CreateSP(this,&SPreview::UpdatePreview));
}

EActiveTimerReturnType SPreview::UpdatePreview(double,float)
{
	bQueued=false;
	Scroll->ClearChildren();
	if (GetVisibility()==EVisibility::Collapsed) return EActiveTimerReturnType::Stop;
	const auto Report=Read();
	for (const FLine& Line:Report.Lines)
	{
		const bool bHeading=Line.Tone==ETone::Heading;
		const bool bDetail=Line.Tone==ETone::Detail;
		const bool bWarning=Line.Tone==ETone::Warning;
		auto Box=SNew(SVerticalBox);
		const FLinearColor Color=bWarning?FLinearColor(1,.64f,.29f):bHeading?FLinearColor(.46f,.9f,.85f):
			bDetail?FLinearColor(.56f,.66f,.7f):FLinearColor(.74f,.86f,1);
		Box->AddSlot().AutoHeight()[SNew(STextBlock).AutoWrapText(true).Text(FText::FromString(Line.Title))
			.Font(FCoreStyle::GetDefaultFontStyle("Bold",bHeading?12:10)).ColorAndOpacity(Color)];
		if (!Line.Body.IsEmpty())
			Box->AddSlot().AutoHeight().Padding(0,3,0,0)[SNew(STextBlock).AutoWrapText(true).Text(FText::FromString(Line.Body))
				.ColorAndOpacity(bDetail?Color:FLinearColor(.84f,.86f,.87f))];
		Scroll->AddSlot().Padding(0,bHeading?6:1,4,1)[SNew(SBorder).Padding(FMargin(9,6))
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(bHeading?FLinearColor(.025f,.10f,.105f):bWarning?FLinearColor(.10f,.054f,.02f):
				bDetail?FLinearColor(.014f,.022f,.026f):FLinearColor(.032f,.046f,.054f))[Box]];
	}
	return EActiveTimerReturnType::Stop;
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBehaviorTest,"EcoForge.Studio.BehaviorPreview",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FBehaviorTest::RunTest(const FString&)
{
	for (const auto& Pair:FTownProgram::Actions())
	{
		FTownAction Step;
		Step.Op=Pair.Key;
		const FString Body=Describe(Step);
		TestTrue(Pair.Key.ToString(),!Body.IsEmpty() && !Body.Contains(TEXT("未知动作")));
	}
	TArray<FTownAction> Steps;
	auto Add=[&](FName Op,FString Arg={},float Seconds=0,int32 Limit=0,int32 Failure=0)
	{
		auto& S=Steps.AddDefaulted_GetRef();
		S.Op=Op; S.Arg=Arg; S.Seconds=Seconds; S.Limit=Limit; S.OnFailure=Failure;
	};
	Add("FindLocalNPC","100001");
	Add("MoveTo",{},12,2,7);
	Add("AttackOnce");
	Add("Say",TEXT("你这个负心汉！"));
	Add("End");
	Add("Wait",{},5);
	Add("Abort",TEXT("没有靠近"));
	TestFalse(TEXT("Failure text is not an unconditional outcome"),Opening(Steps).Contains(TEXT("没有靠近")));
	FReport R;
	R.Program(Steps);
	TestTrue(TEXT("Real target, timeout, retry and both paths"),R.Lines[0].Tone!=ETone::Warning &&
		R.Lines[1].Body.Contains(TEXT("100001")) && R.Lines[2].Body.Contains(TEXT("12 秒")) &&
		R.Lines[2].Body.Contains(TEXT("最多 2 次")) && R.Lines[2].Body.Contains(TEXT("第 7 步")) &&
		R.Lines[3].Body.Contains(TEXT("无伤害")) && R.Lines[4].Body.Contains(Steps[3].Arg) &&
		R.Lines[6].Title.Contains(TEXT("无路径")) && R.Lines[7].Tone==ETone::Action);
	Steps.Reset();
	Add("Chance",{},.25f,0,5);
	Add("PlayAnimation","Sleep");
	Add("Loop","2",0,3);
	Add("Jump","6");
	Add("TimeWindow","1320-360");
	Add("End");
	R.Lines.Reset();
	R.Program(Steps);
	TestTrue(TEXT("Branches, pose-only, loop count and overnight clock"),R.Lines[0].Tone!=ETone::Warning &&
		R.Lines[1].Body.Contains(TEXT("25%")) && R.Lines[2].Body.Contains(TEXT("不占位")) &&
		R.Lines[3].Body.Contains(TEXT("共执行 3 次")) && R.Lines[4].Body.Contains(TEXT("第 6 步")) &&
		R.Lines[5].Body.Contains(TEXT("22:00 – 次日 06:00")));
	Steps[0].OnFailure=999;
	R.Lines.Reset();
	R.Program(Steps);
	TestTrue(TEXT("Invalid intermediate edit is labelled"),R.Lines[0].Tone==ETone::Warning);
	return true;
}
#endif
}
