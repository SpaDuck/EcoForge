#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

class FJsonObject;
class SMultiLineEditableText;

/** Per-panel revision input. No global conversations, model sessions or game data. */
class SStudioDialogue final : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SStudioDialogue) {}
		SLATE_EVENT(FSimpleDelegate, OnRevise)
		SLATE_EVENT(FSimpleDelegate, OnRestart)
	SLATE_END_ARGS()

	void Construct(const FArguments& Args);
	void SetResponse(const TSharedPtr<FJsonObject>& Response);
	void Reset();
	bool HasThread() const { return State.IsValid(); }
	bool HasInput() const;
	bool Prepare(const TSharedRef<FJsonObject>& Request) const;
	void AddValidation(const FString& Error);
	FString FirstPrompt() const;
	FString CurrentPrompt() const;
	FString UpdateText(const TSharedPtr<FJsonObject>& Response) const;

private:
#if WITH_DEV_AUTOMATION_TESTS
	friend class FStudioDialogueTest;
#endif
	TSharedRef<SWidget> History() const;
	FText Caption() const;
	FText Hint() const;
	TSharedPtr<SMultiLineEditableText> Input;
	TSharedPtr<FJsonObject> State;
};
