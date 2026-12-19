#pragma once

#include "Town/TownTypes.h"
#include "Widgets/SCompoundWidget.h"

class SScrollBox;

namespace StudioBehavior
{
enum class ETone { Heading, Action, Detail, Warning };
struct FLine
{
	FString Title, Body;
	ETone Tone;
};
struct FReport
{
	TArray<FLine> Lines;
	void Add(FString Title,FString Body={},ETone Tone=ETone::Action)
	{
		Lines.Add(FLine{MoveTemp(Title),MoveTemp(Body),Tone});
	}
	void Section(FString Title,FString Body={}) { Add(MoveTemp(Title),MoveTemp(Body),ETone::Heading); }
	void Warn(FString Text) { Add(TEXT("请留意"),MoveTemp(Text),ETone::Warning); }
	void Program(const TArray<FTownAction>& Steps);
};
FString Clock(int32 Minute);
FString Window(int32 Start,int32 End);
FString ObjectName(const FString& Tag);
FString Opening(const TArray<FTownAction>& Steps);

// Only the read-only pane is rebuilt. Coalesce text/number edits without touching IME focus.
class SPreview : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SPreview) {}
		SLATE_ARGUMENT(TFunction<FReport()>, Read)
	SLATE_END_ARGS()
	void Construct(const FArguments& Args);
	void Refresh(bool bResetScroll=false);
private:
	TFunction<FReport()> Read;
	TSharedPtr<SScrollBox> Scroll;
	bool bQueued=false;
	EActiveTimerReturnType UpdatePreview(double,float);
};
}
