#include "StudioReview.h"
#include "Dom/JsonObject.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

namespace StudioReview
{
namespace
{
const FLinearColor Mint(.39f,.87f,.70f), Amber(1.f,.69f,.26f), Coral(1.f,.45f,.34f);
using FValues=TArray<TSharedPtr<FJsonValue>>;

TSharedRef<STextBlock> Line(const FString& Text,FLinearColor Color=FLinearColor(.84f,.86f,.87f),bool Bold=false)
{
	return SNew(STextBlock).AutoWrapText(true).Text(FText::FromString(Text)).ColorAndOpacity(Color)
		.Font(FCoreStyle::GetDefaultFontStyle(Bold?"Bold":"Regular",Bold?11:10));
}
}

FResult Read(const TSharedPtr<FJsonObject>& Result,const FString& SelfStatus,bool bHasGaps)
{
	FResult Review;
	Review.bSelfGap=bHasGaps || SelfStatus!=TEXT("full");
	const TSharedPtr<FJsonObject>* Data=nullptr;
	if (!Result || !Result->TryGetObjectField(TEXT("independentReview"),Data) || !Data || !Data->IsValid()) return Review;
	FString Status;
	if (!(*Data)->TryGetStringField(TEXT("status"),Status)) return Review;
	if (Status==TEXT("failed"))
	{
		FString Error;
		if ((*Data)->TryGetStringField(TEXT("error"),Error))
			Review.Message=Error+TEXT(" 未完成复评，不能采用。请重新生成。");
		return Review;
	}
	const FValues* Values=nullptr;
	if (!(*Data)->TryGetArrayField(TEXT("items"),Values) || Values->IsEmpty()) return Review;
	bool bUnmet=false,bUnknown=false;
	TArray<FItem> Rows;
	for (const auto& V : *Values)
	{
		const auto Item=V && V->Type==EJson::Object ? V->AsObject() : nullptr;
		FItem Row;
		FString Verdict;
		int32 Number=0;
		const FValues* Keys=nullptr;
		if (!Item || !Item->TryGetNumberField(TEXT("number"),Number) || Number!=Rows.Num()+1 ||
			!Item->TryGetStringField(TEXT("requirement"),Row.Requirement) || Row.Requirement.TrimStartAndEnd().IsEmpty() ||
			!Item->TryGetStringField(TEXT("reason"),Row.Reason) || Row.Reason.TrimStartAndEnd().IsEmpty() ||
			!Item->TryGetStringField(TEXT("verdict"),Verdict) || !Item->TryGetArrayField(TEXT("evidence"),Keys) ||
			Keys->IsEmpty()) return Review;
		TArray<FString> Evidence;
		for (const auto& Key : *Keys)
		{
			if (!Key || Key->Type!=EJson::String || Key->AsString().IsEmpty()) return Review;
			Evidence.AddUnique(Key->AsString());
		}
		Row.Evidence=FString::Join(Evidence,TEXT("、"));
		if (Verdict=="met") { Row.Label=TEXT("符合"); Row.Color=Mint; }
		else if (Verdict=="unmet") { bUnmet=true; Row.Label=TEXT("不满足"); Row.Color=Coral; }
		else if (Verdict=="external") { Review.bExternal=true; Row.Label=TEXT("待实测"); Row.Color=Amber; }
		else if (Verdict=="uncertain") { bUnknown=true; Row.Label=TEXT("无法确认"); Row.Color=Amber; }
		else return Review;
		Rows.Add(MoveTemp(Row));
	}
	// Never rely on a model's overall score. Recheck individual results at the adoption boundary.
	if (Status!=(bUnmet?TEXT("blocked"):bUnknown?TEXT("uncertain"):Review.bExternal?TEXT("conditional"):TEXT("passed"))) return Review;
	Review.Items=MoveTemp(Rows);
	Review.Verdict=bUnmet?TEXT("存在缺项"):bUnknown?TEXT("无法确认"):Review.bExternal?TEXT("配置符合，待实测"):TEXT("配置符合");
	Review.bAllowed=!Review.bSelfGap && !bUnmet && !bUnknown;
	Review.Message=bUnmet?TEXT("复评发现未满足项，禁止采用。请修改需求后重新生成。"):
		bUnknown?TEXT("复评依据不足，禁止采用。请明确需求后重新生成。"):
		Review.bSelfGap?TEXT("生成方已明确报告缺项，禁止采用。请核对两份意见。"):
		Review.bExternal?TEXT("可采用。标为「待实测」的外部条件需在场景中确认。"):
		TEXT("可采用。复评仅核对配置，仍需查看行为预览。");
	return Review;
}

TSharedRef<SWidget> Compare(const FString& SelfText,const FResult& Result)
{
	TSharedRef<SVerticalBox> Right=SNew(SVerticalBox);
	Right->AddSlot().AutoHeight()[Line(TEXT("独立复评   /   ")+Result.Verdict,
		Result.Items.IsEmpty() || Result.Verdict==TEXT("存在缺项")?Coral:Result.bExternal || !Result.bAllowed?Amber:Mint,true)];
	for (const auto& Item : Result.Items)
	{
		Right->AddSlot().AutoHeight().Padding(0,7,0,1)[Line(Item.Label+TEXT("  ·  ")+Item.Requirement,Item.Color)];
		Right->AddSlot().AutoHeight()[Line(Item.Reason)];
		Right->AddSlot().AutoHeight().Padding(0,1)[Line(TEXT("依据  ·  ")+Item.Evidence,FLinearColor(.52f,.74f,.86f))];
	}
	return SNew(SVerticalBox)
		+SVerticalBox::Slot().AutoHeight().Padding(0,2,0,6)[Line(Result.Message,Result.bAllowed?Result.bExternal?Amber:Mint:Coral,true)]
		+SVerticalBox::Slot().AutoHeight()
		[SNew(SHorizontalBox)
			+SHorizontalBox::Slot().FillWidth(.43f).VAlign(VAlign_Top).Padding(0,0,5,0)
			[SNew(SBorder).Padding(9)[SNew(SVerticalBox)
				+SVerticalBox::Slot().AutoHeight()[Line(Result.bSelfGap?TEXT("生成自评   /   有缺项"):TEXT("生成自评   /   满足"),Result.bSelfGap?Amber:Mint,true)]
				+SVerticalBox::Slot().AutoHeight().Padding(0,6,0,0)[Line(SelfText)]]]
			+SHorizontalBox::Slot().FillWidth(.57f).VAlign(VAlign_Top)[SNew(SBorder).Padding(9)[Right]]];
}
}
