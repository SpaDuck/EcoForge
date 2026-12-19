#include "StudioPrompt.h"

#include "Framework/Application/SlateApplication.h"
#include "Misc/AutomationTest.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBar.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/SlateEditableTextLayout.h"

namespace StudioPrompt
{
#if PLATFORM_WINDOWS
// With UE 5.5 and Microsoft Pinyin, composition may silently fail when the caret
// has a long prefix. Present the selection and the following text to the IME.
// Slate still owns the entire document, including selection, undo and scrolling.
class FLocalInputContext final : public ITextInputMethodContext
{
public:
	explicit FLocalInputContext(TSharedRef<ITextInputMethodContext> InSource) : Source(InSource) {}

	bool IsComposing() override { return Source->IsComposing(); }
	bool IsReadOnly() override { return Source->IsReadOnly(); }
	TSharedPtr<FGenericWindow> GetWindow() override { return Source->GetWindow(); }
	void GetScreenBounds(FVector2D& Position, FVector2D& Size) override { Source->GetScreenBounds(Position, Size); }

	uint32 GetTextLength() override
	{
		const uint32 Total = Source->GetTextLength();
		return Total - FMath::Min(Total, Offset());
	}

	void GetSelectionRange(uint32& Start, uint32& Length, ECaretPosition& Caret) override
	{
		Source->GetSelectionRange(Start, Length, Caret);
		Start = IsComposing() && Start >= Anchor ? Start - Anchor : 0;
	}

	void SetSelectionRange(uint32 Start, uint32 Length, ECaretPosition Caret) override
	{
		Source->SetSelectionRange(Offset() + Start, Length, Caret);
	}

	void GetTextInRange(uint32 Start, uint32 Length, FString& Text) override
	{
		Source->GetTextInRange(Offset() + Start, Length, Text);
	}

	void SetTextInRange(uint32 Start, uint32 Length, const FString& Text) override
	{
		Source->SetTextInRange(Offset() + Start, Length, Text);
	}

	int32 GetCharacterIndexFromPoint(const FVector2D& Point) override
	{
		const int32 Index = Source->GetCharacterIndexFromPoint(Point);
		const int32 Base = static_cast<int32>(Offset());
		return Index < Base ? INDEX_NONE : Index - Base;
	}

	bool GetTextBounds(uint32 Start, uint32 Length, FVector2D& Position, FVector2D& Size) override
	{
		return Source->GetTextBounds(Offset() + Start, Length, Position, Size);
	}

	void BeginComposition() override
	{
		// Keep the same origin across pre-edit replacements ("n" -> "ni" -> "你").
		Anchor = Offset();
		Source->BeginComposition();
	}

	void UpdateCompositionRange(int32 Start, uint32 Length) override
	{
		Source->UpdateCompositionRange(Start < 0 ? Start : Start + static_cast<int32>(Anchor), Length);
	}

	void EndComposition() override { Source->EndComposition(); }

private:
	uint32 Offset() const
	{
		if (Source->IsComposing()) return Anchor;
		uint32 Start, Length;
		ECaretPosition Caret;
		Source->GetSelectionRange(Start, Length, Caret);
		return Start;
	}

	TSharedRef<ITextInputMethodContext> Source;
	uint32 Anchor = 0;
};

class SPromptText final : public SMultiLineEditableText
{
public:
#if WITH_DEV_AUTOMATION_TESTS
	friend class FStudioInputTest;
#endif

	~SPromptText() override
	{
		if (!Notifier || !FSlateApplication::IsInitialized()) return;
		if (auto* System = FSlateApplication::Get().GetTextInputMethodSystem())
		{
			const auto Context = Local.ToSharedRef();
			if (System->IsActiveContext(Context)) System->DeactivateContext(Context);
			Notifier->NotifyLayoutChanged(ITextInputMethodChangeNotifier::ELayoutChangeType::Destroyed);
			System->UnregisterContext(Context);
		}
	}

protected:
	FReply OnFocusReceived(const FGeometry& Geometry, const FFocusEvent& Event) override
	{
		FReply Reply = SMultiLineEditableText::OnFocusReceived(Geometry, Event);
		ActivateLocalContext();
		return Reply;
	}

	void OnFocusLost(const FFocusEvent& Event) override
	{
		if (Notifier && Local->IsComposing()) Notifier->CancelComposition();
		SMultiLineEditableText::OnFocusLost(Event);
	}

	FReply OnMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& Event) override
	{
		// Moving the caret during composition re-activates Slate's ordinary context.
		FReply Reply = SMultiLineEditableText::OnMouseButtonDown(Geometry, Event);
		if (HasKeyboardFocus()) ActivateLocalContext();
		return Reply;
	}

private:
	void ActivateLocalContext()
	{
		auto* System = FSlateApplication::Get().GetTextInputMethodSystem();
		const auto Source = EditableTextLayout->GetTextInputMethodContext();
		if (!System || !System->IsActiveContext(Source)) return;
		if (!Notifier)
		{
			Local = MakeShared<FLocalInputContext>(Source);
			Notifier = System->RegisterContext(Local.ToSharedRef());
			if (!Notifier) return;
			Notifier->NotifyLayoutChanged(ITextInputMethodChangeNotifier::ELayoutChangeType::Created);
		}
		System->ActivateContext(Local.ToSharedRef());
	}

	TSharedPtr<FLocalInputContext> Local;
	TSharedPtr<ITextInputMethodChangeNotifier> Notifier;
};

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FStudioInputTest, "EcoForge.Studio.ChineseInput",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FStudioInputTest::RunTest(const FString&)
{
	using ECaret = ITextInputMethodContext::ECaretPosition;
	const FString Prefix = FString::ChrN(160, TEXT('甲')) + LINE_TERMINATOR + TEXT("老铁匠离开铁匠铺后，");
	const auto Editor = SNew(SPromptText).Text(FText::FromString(Prefix));
	const auto Document = Editor->EditableTextLayout->GetTextInputMethodContext();
	FLocalInputContext Input(Document);
	Document->SetSelectionRange(Document->GetTextLength(), 0, ECaret::Ending);

	// Exercise a full pre-edit transaction against the real Slate document, without an installed IME.
	auto Compose = [&](const FString& Result)
	{
		uint32 Start, Length;
		ECaret Caret;
		Input.GetSelectionRange(Start, Length, Caret);
		TestEqual(TEXT("IME origin follows current selection"), Start, 0u);
		Input.BeginComposition();
		for (const FString& Next : {FString(TEXT("n")), FString(TEXT("ni")), Result})
		{
			Input.SetTextInRange(Start, Length, Next);
			Length = Next.Len();
			Input.SetSelectionRange(Start + Length, 0, ECaret::Ending);
			Input.UpdateCompositionRange(Start, Length);
			FString Actual;
			Input.GetTextInRange(Start, Length, Actual);
			TestEqual(TEXT("Stable origin throughout pre-edit"), Actual, Next);
		}
		Input.EndComposition();
	};

	TestEqual(TEXT("Long prefix excluded at end"), Input.GetTextLength(), 0u);
	Compose(TEXT("你"));
	Compose(TEXT("你"));
	TestEqual(TEXT("Successive commits preserve multiline text"), Editor->GetText().ToString(), Prefix + TEXT("你你"));
	Document->SetSelectionRange(Prefix.Len(), 1, ECaret::Beginning);
	Compose(TEXT("泥"));
	TestEqual(TEXT("Replace only the selection"), Editor->GetText().ToString(), Prefix + TEXT("泥你"));
	Editor->EditableTextLayout->Undo();
	TestEqual(TEXT("One undo restores the full prior text"), Editor->GetText().ToString(), Prefix + TEXT("你你"));
	Document->SetSelectionRange(Prefix.Len() + 1, 0, ECaret::Ending);
	Compose(TEXT(""));
	TestEqual(TEXT("Cancel retains the surrounding text"), Editor->GetText().ToString(), Prefix + TEXT("你你"));
	Compose(TEXT("拟"));
	TestEqual(TEXT("Insertion in middle after cancel"), Editor->GetText().ToString(), Prefix + TEXT("你拟你"));
	return true;
}
#endif
#else
using SPromptText = SMultiLineEditableText;
#endif
}

TSharedRef<SWidget> MakeStudioPrompt(TSharedPtr<SMultiLineEditableText>& OutEditor, const FText& Hint,
	const FOnTextChanged& OnChanged)
{
	const auto* Style = &FCoreStyle::Get().GetWidgetStyle<FEditableTextBoxStyle>("NormalEditableTextBox");
	const auto Scroll = SNew(SScrollBar).Style(&Style->ScrollBarStyle).Orientation(Orient_Vertical);
	OutEditor = SNew(StudioPrompt::SPromptText)
		.TextStyle(&Style->TextStyle).HintText(Hint).AutoWrapText(true).VScrollBar(Scroll).OnTextChanged(OnChanged);
	return SNew(SBox).MaxDesiredHeight(92)
	[
		SNew(SBorder).Padding(FMargin(6, 4))
		.BorderImage_Lambda([Style, Editor = OutEditor]
		{
			if (Editor->HasKeyboardFocus()) return &Style->BackgroundImageFocused;
			return Editor->IsHovered() ? &Style->BackgroundImageHovered : &Style->BackgroundImageNormal;
		})
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1)[OutEditor.ToSharedRef()]
			+ SHorizontalBox::Slot().AutoWidth()[Scroll]
		]
	];
}
