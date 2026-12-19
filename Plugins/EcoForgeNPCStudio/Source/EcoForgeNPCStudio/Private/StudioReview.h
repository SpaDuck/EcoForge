#pragma once

#include "CoreMinimal.h"

class FJsonObject;
class SWidget;

namespace StudioReview
{
struct FItem
{
	FString Label, Requirement, Reason, Evidence;
	FLinearColor Color;
};

struct FResult
{
	bool bAllowed=false;
	bool bExternal=false;
	bool bSelfGap=false;
	FString Verdict=TEXT("未完成");
	FString Message=TEXT("未收到完整复评，不能采用。请重新生成。");
	TArray<FItem> Items;
};

// A malformed, missing or old online result always fails closed.
FResult Read(const TSharedPtr<FJsonObject>& Result,const FString& SelfStatus,bool bHasGaps);
TSharedRef<SWidget> Compare(const FString& SelfText,const FResult& Result);
}
