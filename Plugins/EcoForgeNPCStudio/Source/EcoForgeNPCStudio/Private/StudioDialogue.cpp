#include "StudioDialogue.h"
#include "StudioPrompt.h"
#include "Dom/JsonObject.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

void SStudioDialogue::Construct(const FArguments& Args)
{
	ChildSlot
	[
		SNew(SBox).Visibility_Lambda([this]{ return HasThread() ? EVisibility::Visible : EVisibility::Collapsed; })
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[SNew(SComboButton).Tag(TEXT("StudioHistory"))
					.ToolTipText(FText::FromString(TEXT("查看本次对话的需求、回复摘要和复评意见。对话只保留在当前窗口。")))
					.OnGetMenuContent(this,&SStudioDialogue::History)
					.ButtonContent()[SNew(STextBlock).Text(this,&SStudioDialogue::Caption)]]
				+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center).Padding(9,0)
				[SNew(STextBlock).AutoWrapText(true).Text(this,&SStudioDialogue::Hint)
					.ColorAndOpacity(FLinearColor(.57f,.82f,.81f))]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[SNew(SButton).Tag(TEXT("StudioNewConversation")).Text(FText::FromString(TEXT("新对话")))
					.ToolTipText(FText::FromString(TEXT("清空本次对话与候选，不改变编辑区。")))
					.OnClicked_Lambda([Restart=Args._OnRestart]{ Restart.ExecuteIfBound();return FReply::Handled(); })]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0,5,0,1)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1)
				[MakeStudioPrompt(Input,FText::FromString(TEXT("补充修改要求，例如「改成等待 5 秒，其余不变」…")))]
				+ SHorizontalBox::Slot().AutoWidth().Padding(6,0,0,0).VAlign(VAlign_Center)
				[SNew(SButton).Tag(TEXT("StudioRevise")).Text(FText::FromString(TEXT("继续修改")))
					.ButtonColorAndOpacity(FLinearColor(.06f,.28f,.34f)).ContentPadding(FMargin(12,6))
					.IsEnabled_Lambda([this]{return HasInput();})
					.ToolTipText(FText::FromString(TEXT("带上历次需求、回复摘要和最近一份候选重新生成。新候选会独立复评，采用前不替换编辑区。")))
					.OnClicked_Lambda([Revise=Args._OnRevise]{ Revise.ExecuteIfBound();return FReply::Handled(); })]
			]
		]
	];
	Input->SetTag(TEXT("StudioRevisionInput"));
}

bool SStudioDialogue::HasInput() const
{
	return HasThread() && Input && !Input->GetText().ToString().TrimStartAndEnd().IsEmpty();
}

bool SStudioDialogue::Prepare(const TSharedRef<FJsonObject>& Request) const
{
	if (!HasInput()) return false;
	Request->SetObjectField(TEXT("conversation"), State);
	Request->SetStringField(TEXT("prompt"), Input->GetText().ToString().TrimStartAndEnd());
	return true;
}

void SStudioDialogue::Reset()
{
	State.Reset();
	if (Input) Input->SetText(FText::GetEmpty());
}

void SStudioDialogue::SetResponse(const TSharedPtr<FJsonObject>& Response)
{
	const TSharedPtr<FJsonObject>* Data=nullptr;
	const TArray<TSharedPtr<FJsonValue>>* Turns=nullptr;
	if (!Response || !Response->TryGetObjectField(TEXT("conversation"),Data) || !Data || !*Data ||
		!(*Data)->TryGetArrayField(TEXT("turns"),Turns) || Turns->IsEmpty())
	{
		Reset();
		return;
	}
	for (const auto& Item:*Turns)
	{
		const auto Turn=Item && Item->Type==EJson::Object?Item->AsObject():nullptr;
		if (!Turn || !Turn->HasTypedField<EJson::String>(TEXT("text")) || !Turn->HasTypedField<EJson::String>(TEXT("feedback")))
		{
			Reset();
			return;
		}
	}
	if (State!=*Data) Reset();
	State=*Data;
}

FString SStudioDialogue::FirstPrompt() const
{
	return State ? State->GetArrayField(TEXT("turns"))[0]->AsObject()->GetStringField(TEXT("text")) : FString();
}

FString SStudioDialogue::CurrentPrompt() const
{
	return State ? State->GetArrayField(TEXT("turns")).Last()->AsObject()->GetStringField(TEXT("text")) : FString();
}

FString SStudioDialogue::UpdateText(const TSharedPtr<FJsonObject>& Response) const
{
	if (!State || State->GetArrayField(TEXT("turns")).Num()<2) return {};
	FString Changes;
	Response->TryGetStringField(TEXT("changes"),Changes);
	return TEXT("本轮修改   ·   ")+CurrentPrompt()+(Changes.IsEmpty()?FString():TEXT("\n")+Changes);
}

void SStudioDialogue::AddValidation(const FString& Error)
{
	if (!State || Error.IsEmpty()) return;
	const auto Turn=State->GetArrayField(TEXT("turns")).Last()->AsObject();
	FString Notes=Turn->GetStringField(TEXT("feedback"));
	if (!Notes.Contains(Error)) Turn->SetStringField(TEXT("feedback"),Notes+TEXT("\nUE 校验 · ")+Error);
}

FText SStudioDialogue::Caption() const
{
	const int32 N=State?State->GetArrayField(TEXT("turns")).Num():0;
	return FText::FromString(FString::Printf(TEXT("对话记录 · 第 %d 轮"),N));
}

FText SStudioDialogue::Hint() const
{
	if (!State) return FText::GetEmpty();
	if (HasInput()) return FText::FromString(TEXT("发送后重新复评。清空补充内容可返回本轮。"));
	const int32 Basis=State->GetIntegerField(TEXT("basisTurn"));
	if (!Basis) return FText::FromString(TEXT("尚无候选，可继续澄清或删减要求。"));
	if (Basis!=State->GetArrayField(TEXT("turns")).Num())
		return FText::FromString(FString::Printf(TEXT("本轮无候选，继续时沿用第 %d 轮方案。"),Basis));
	return FText::FromString(TEXT("基于本轮候选继续，不含之后的手工修改。"));
}

TSharedRef<SWidget> SStudioDialogue::History() const
{
	const auto Scroll=SNew(SScrollBox);
	if (State)
	{
		const auto& Turns=State->GetArrayField(TEXT("turns"));
		for (int32 I=Turns.Num()-1; I>=0; --I)
		{
			const auto Turn=Turns[I]->AsObject();
			const auto Title=FString::Printf(TEXT("第 %d 轮 · "),I+1)+Turn->GetStringField(TEXT("text"));
			Scroll->AddSlot().Padding(9,7)
			[SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[SNew(STextBlock).AutoWrapText(true).Text(FText::FromString(Title))
					.ColorAndOpacity(FLinearColor(.50f,.91f,.84f))]
				+ SVerticalBox::Slot().AutoHeight().Padding(0,4,0,0)
				[SNew(STextBlock).AutoWrapText(true).Text(FText::FromString(Turn->GetStringField(TEXT("feedback"))))]];
		}
	}
	return SNew(SBox).WidthOverride(470).MaxDesiredHeight(380)[Scroll];
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Json.h"
#include "StudioReview.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FStudioDialogueTest, "EcoForge.Studio.Revision",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FStudioDialogueTest::RunTest(const FString&)
{
	const auto UI=SNew(SStudioDialogue);
	const auto Request=MakeShared<FJsonObject>();
	TestFalse(TEXT("No conversation at startup"),UI->Prepare(Request));
	TSharedPtr<FJsonObject> Response;
	const FString Json=TEXT(R"({
		"conversation":{"subject":"ability/codex","basisTurn":2,
			"turns":[{"text":"等两秒","feedback":"首次建议"},{"text":"改成五秒","feedback":"已修改"}],
			"basis":{"steps":[{"Op":"Wait","Seconds":5}]}},
		"independentReview":{"status":"passed","turnCount":2,"items":[
			{"turn":1,"number":1,"verdict":"replaced","requirement":"等两秒","evidence":["步骤1"],"reason":"第二轮改为五秒"},
			{"turn":2,"number":2,"verdict":"met","requirement":"改成五秒","evidence":["步骤1"],"reason":"等五秒"}]}})");
	if (!TestTrue(TEXT("Fixture parses"),FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Response))) return false;
	UI->SetResponse(Response);
	TestTrue(TEXT("Existing conversation is visible"),UI->HasThread() && UI->FirstPrompt()==TEXT("等两秒"));
	TestTrue(TEXT("Latest instruction"),UI->CurrentPrompt()==TEXT("改成五秒"));
	UI->Input->SetText(FText::FromString(TEXT("  ")));
	TestFalse(TEXT("Reject empty revision"),UI->Prepare(Request));
	UI->Input->SetText(FText::FromString(TEXT("  再挥手  ")));
	TestTrue(TEXT("Follow-up includes a separate candidate and the exact new request"),UI->Prepare(Request) &&
		Request->GetStringField(TEXT("prompt"))==TEXT("再挥手") &&
		Request->GetObjectField(TEXT("conversation"))->GetArrayField(TEXT("turns")).Num()==2 &&
		!Request->HasField(TEXT("independentReview")));
	UI->SetResponse(Response);
	TestTrue(TEXT("Reopening the same response preserves an unsent change"),UI->HasInput());
	TestTrue(TEXT("Explicitly replaced old clause is allowed"),StudioReview::Read(Response,TEXT("full"),false).bAllowed);
	const auto Review=Response->GetObjectField(TEXT("independentReview"));
	Review->GetArrayField(TEXT("items")).Last()->AsObject()->SetStringField(TEXT("verdict"),TEXT("replaced"));
	TestFalse(TEXT("Latest request cannot mark itself replaced"),StudioReview::Read(Response,TEXT("full"),false).bAllowed);
	Review->RemoveField(TEXT("turnCount"));
	TestFalse(TEXT("Old review cannot approve a new round"),StudioReview::Read(Response,TEXT("full"),false).bAllowed);
	UI->Reset();
	TestFalse(TEXT("No previous context after reset"),UI->HasThread() || UI->HasInput() || !UI->Input->GetText().IsEmpty());
	return true;
}
#endif
