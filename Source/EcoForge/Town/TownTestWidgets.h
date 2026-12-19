#pragma once

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS
#include "Widgets/Text/STextBlock.h"

inline bool HasTownText(const TSharedRef<SWidget>& Node,const FString& Value)
{
	if (Node->GetTypeAsString()==TEXT("STextBlock") && StaticCastSharedRef<STextBlock>(Node)->GetText().ToString().Contains(Value))
		return true;
	FChildren* Children=Node->GetChildren();
	for (int32 I=0; I<Children->Num(); ++I)
		if (HasTownText(Children->GetChildAt(I),Value)) return true;
	return false;
}
#endif
