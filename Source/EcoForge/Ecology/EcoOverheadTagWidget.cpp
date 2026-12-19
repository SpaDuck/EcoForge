#include "EcoOverheadTagWidget.h"
#include "EcoUiStyle.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Components/WidgetComponent.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

void EcoOverheadTag::Configure(UWidgetComponent& Component, USceneComponent& Parent, float Height)
{
	Component.SetupAttachment(&Parent);
	Component.SetRelativeLocation(FVector(0, 0, Height));
	Component.SetWidgetSpace(EWidgetSpace::Screen);
	Component.SetDrawAtDesiredSize(true);
	Component.SetPivot(FVector2D(0.5f, 1.0f));
	Component.SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Component.SetCanEverAffectNavigation(false);
	Component.SetTickMode(ETickMode::Automatic);
	Component.SetWidgetClass(UEcoOverheadTagWidget::StaticClass());
}

TSharedRef<SWidget> UEcoOverheadTagWidget::RebuildWidget()
{
	static const FSlateRoundedBoxBrush Plate(FLinearColor(0.008f, 0.018f, 0.028f, 0.88f), 11.f,
		FLinearColor(0.64f, 0.86f, 1.f, 0.32f), 1.f);
	static const FSlateRoundedBoxBrush Stripe(FLinearColor::White, 2.f);
	static const FSlateRoundedBoxBrush Bubble(FLinearColor(1.f, 0.86f, 0.53f, 0.98f), 7.f);
	const FLinearColor Shadow(0.f, 0.f, 0.f, 0.95f);

	const auto Content = SNew(SBorder)
		.Visibility(EVisibility::HitTestInvisible)
		.BorderImage(&Plate).Padding(FMargin(8, 6, 12, 6))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 2, 8, 2)
			[
				SNew(SBox).WidthOverride(4.f)
				[ SAssignNew(AccentBar, SBorder).BorderImage(&Stripe).Padding(0) ]
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SAssignNew(TitleLabel, STextBlock)
					.Font(FEcoUiStyle::MakeFont(TitleFontSize, true)).ColorAndOpacity(FLinearColor::White)
					.ShadowOffset(FVector2D(1, 1)).ShadowColorAndOpacity(Shadow)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 1, 0, 0)
				[
					SAssignNew(SubtitleLabel, STextBlock)
					.Font(FEcoUiStyle::MakeFont(SubtitleFontSize)).ColorAndOpacity(FLinearColor(0.32f, 0.94f, 1.f))
					.ShadowOffset(FVector2D(1, 1)).ShadowColorAndOpacity(Shadow)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 5, 0, 0)
				[
					SAssignNew(DialogueBubble, SBorder).BorderImage(&Bubble).Padding(FMargin(8, 4))
					[
						SAssignNew(DialogueLabel, STextBlock)
						.Font(FEcoUiStyle::MakeFont(12)).ColorAndOpacity(FLinearColor(0.06f, 0.033f, 0.012f))
						.WrapTextAt(280.f)
					]
				]
			]
		];
	ApplyTag();
	return Content;
}

void UEcoOverheadTagWidget::NativeConstruct()
{
	Super::NativeConstruct();
	// UE 5.5 enables the Slate wrapper's tick for native classes even without a Tick override.
	if (const TSharedPtr<SWidget> Wrapper = GetCachedWidget()) Wrapper->SetCanTick(false);
}

void UEcoOverheadTagWidget::SetLabelFontSizes(int32 TitleSize, int32 SubtitleSize)
{
	if (TitleFontSize == TitleSize && SubtitleFontSize == SubtitleSize) return;
	TitleFontSize = TitleSize;
	SubtitleFontSize = SubtitleSize;
	if (TitleLabel) TitleLabel->SetFont(FEcoUiStyle::MakeFont(TitleFontSize, true));
	if (SubtitleLabel) SubtitleLabel->SetFont(FEcoUiStyle::MakeFont(SubtitleFontSize));
}

void UEcoOverheadTagWidget::UpdateTag(const FText& InTitle, const FText& InSubtitle,
	const FText& InDialogue, const FLinearColor& InAccentColor)
{
	TitleText = InTitle;
	SubtitleText = InSubtitle;
	DialogueText = InDialogue;
	AccentColor = InAccentColor;
	if (TitleLabel) ApplyTag();
}

void UEcoOverheadTagWidget::ApplyTag()
{
	AccentBar->SetBorderBackgroundColor(AccentColor);
	TitleLabel->SetText(TitleText);
	SubtitleLabel->SetText(SubtitleText);
	SubtitleLabel->SetVisibility(SubtitleText.IsEmpty() ? EVisibility::Collapsed : EVisibility::HitTestInvisible);
	DialogueLabel->SetText(DialogueText);
	DialogueBubble->SetVisibility(DialogueText.IsEmpty() ? EVisibility::Collapsed : EVisibility::SelfHitTestInvisible);
}

void UEcoOverheadTagWidget::ReleaseSlateResources(bool bReleaseChildren)
{
	AccentBar.Reset();
	DialogueBubble.Reset();
	TitleLabel.Reset();
	SubtitleLabel.Reset();
	DialogueLabel.Reset();
	Super::ReleaseSlateResources(bReleaseChildren);
}
