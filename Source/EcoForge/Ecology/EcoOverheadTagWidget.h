#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "EcoOverheadTagWidget.generated.h"

class SBorder;
class STextBlock;
class USceneComponent;
class UWidgetComponent;

namespace EcoOverheadTag
{
	void Configure(UWidgetComponent& Component, USceneComponent& Parent, float Height);
}

UCLASS(meta=(DisableNativeTick))
class ECOFORGE_API UEcoOverheadTagWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	void SetLabelFontSizes(int32 TitleSize, int32 SubtitleSize);
	void UpdateTag(const FText& InTitle, const FText& InSubtitle, const FText& InDialogue, const FLinearColor& InAccentColor);

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;
	virtual void NativeConstruct() override;
	virtual void ReleaseSlateResources(bool bReleaseChildren) override;

private:
	void ApplyTag();

	// Screen widgets may receive their first update before TakeWidget builds the Slate tree.
	int32 TitleFontSize = 15;
	int32 SubtitleFontSize = 12;
	FText TitleText;
	FText SubtitleText;
	FText DialogueText;
	FLinearColor AccentColor = FLinearColor::White;
	TSharedPtr<SBorder> AccentBar;
	TSharedPtr<SBorder> DialogueBubble;
	TSharedPtr<STextBlock> TitleLabel;
	TSharedPtr<STextBlock> SubtitleLabel;
	TSharedPtr<STextBlock> DialogueLabel;
};
