#pragma once

#include "Widgets/Text/SMultiLineEditableText.h"

/** A wrapping, scrollable description field. The Slate editor always holds the full prompt. */
TSharedRef<SWidget> MakeStudioPrompt(TSharedPtr<SMultiLineEditableText>& OutEditor, const FText& Hint,
	const FOnTextChanged& OnChanged = FOnTextChanged());
