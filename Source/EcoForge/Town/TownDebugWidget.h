#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "TownDebugWidget.generated.h"

class ATownNPCCharacter;
class UTownWorldSubsystem;
class SVerticalBox;
class STextBlock;

UCLASS(meta=(DisableNativeTick))
class ECOFORGE_API UTownDebugWidget : public UUserWidget
{
	GENERATED_BODY()
public:
	void ToggleGM();
	void ToggleInspector();
	bool TogglePlayerClaim(ATownNPCCharacter* Subject);
	bool HasOpenPanel() const { return bGMOpen || bInspectorOpen; }
protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;
	virtual void NativeConstruct() override;
	virtual void NativeDestruct() override;
	virtual void ReleaseSlateResources(bool bReleaseChildren) override;
private:
	void Refresh();
	void UpdatePanels();
	class ATownWorldObject* TestClaimTarget(ATownNPCCharacter* Subject) const;
	bool HasTestClaim() const;
	TWeakObjectPtr<class ATownWorldObject> TestClaim;
	TWeakObjectPtr<APawn> TestPlayer;
	TSharedRef<SWidget> BuildGMPanel();
	bool bGMOpen = true;
	bool bInspectorOpen = false;
	TSharedPtr<SWidget> GMPanel;
	TSharedPtr<SWidget> InspectorPanel;
	TSharedPtr<STextBlock> ClockLine;
	TSharedPtr<STextBlock> StreamingLine;
	TWeakObjectPtr<class ATownStreamingZone> StreamingZone;
	TSharedPtr<STextBlock> RaidLine;
	TSharedPtr<STextBlock> DataLine;
	void RebuildInspector();
	TWeakObjectPtr<UTownWorldSubsystem> Town;
	TWeakObjectPtr<ATownNPCCharacter> Selected;
	FTimerHandle RefreshTimer;
	TSharedPtr<STextBlock> WorldLine;
	TSharedPtr<STextBlock> AbilityText;
	TSharedPtr<STextBlock> ScheduleText;
	TSharedPtr<STextBlock> HistoryText;
	TSharedPtr<SVerticalBox> Roster;
	TSharedPtr<SVerticalBox> Stack;
	TSharedPtr<SVerticalBox> Library;
	FString StackKey;
	TArray<TWeakObjectPtr<ATownNPCCharacter>> DisplayedRoster;
	TWeakObjectPtr<ATownNPCCharacter> Highlighted;
	TArray<FString> RosterLabels;
};
