#pragma once
#include "CoreMinimal.h"
namespace AbilityStudio
{
	FString Hint(FName Op);
	FString ActionName(FName Op);
	FString OptionLabel(const FString& Value);
	void Register();
	void Unregister();
	void Open(const FString& Prompt,TFunction<void(const FString&,const FString&)> AfterPublish);
}
