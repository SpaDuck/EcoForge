#include "TownStreamingZone.h"
#include "Components/SceneComponent.h"
#include "Engine/LevelStreamingDynamic.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PawnMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "TimerManager.h"

ATownStreamingZone::ATownStreamingZone()
{
	PrimaryActorTick.bCanEverTick=false;
	SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("Root")));
}

void ATownStreamingZone::BeginPlay()
{
	Super::BeginPlay();
	Layers.Reset();
	// Older maps may still keep their places in a separate leading layer.
	TArray<FName,TInlineAllocator<3>> Names;
	if (!LogicLevel.IsNone()) Names.Add(LogicLevel);
	Names.Add(SceneryLevel);
	Names.Add(RosterLevel);
	for (const FName Name : Names)
	{
		auto* Layer=UGameplayStatics::GetStreamingLevel(this,Name);
		if (!Cast<ULevelStreamingDynamic>(Layer) || Layers.Contains(Layer) || LeaveRadius<=EnterRadius || EnterRadius<=0)
		{
			UE_LOG(LogTemp,Error,TEXT("Town streaming · %s · 请检查动态关卡名称、重复项和进出距离 · %s"),*TownName,*Name.ToString());
			Layers.Reset();
			return;
		}
		Layers.Add(Layer);
	}
	UpdateStreaming();
	GetWorldTimerManager().SetTimer(CheckTimer,this,&ThisClass::UpdateStreaming,.15f,true);
}

void ATownStreamingZone::EndPlay(const EEndPlayReason::Type Reason)
{
	GetWorldTimerManager().ClearTimer(CheckTimer);
	Layers.Reset();
	Super::EndPlay(Reason);
}

void ATownStreamingZone::UpdateStreaming()
{
	double Nearest=MAX_dbl;
	for (auto It=GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		const auto* PC=It->Get();
		const auto* Pawn=PC ? PC->GetPawn() : nullptr;
		if (IsValid(Pawn)) Nearest=FMath::Min(Nearest,FVector::Dist2D(GetActorLocation(),Pawn->GetActorLocation()));
	}
	// A brief loss of possession must not tear down a town.
	if (Nearest==MAX_dbl) return;
	Distance=Nearest;
	const bool bNext = bWanted ? Distance<LeaveRadius : Distance<=EnterRadius;
	if (bNext!=bWanted)
	{
		bWanted=bNext;
		UE_LOG(LogTemp,Display,TEXT("Town streaming · %s · %.1f m · %s"),*TownName,Distance/100.,bWanted?TEXT("进入"):TEXT("离开"));
	}
	// Wait for each stage to settle. On reversal, cancel a pending request before changing
	// its dependencies. No blocking flush, elapsed-time assumptions or hard references to actors.
	for (int32 I=0;I<Layers.Num();++I)
	{
		auto* Layer=Layers[bWanted ? I : Layers.Num()-1-I].Get();
		if (!Layer) return;
		if (bWanted)
		{
			Layer->SetShouldBeLoaded(true);
			Layer->SetShouldBeVisible(true);
			if (Layer->GetLevelStreamingState()!=ELevelStreamingState::LoadedVisible) return;
		}
		else
		{
			Layer->SetShouldBeVisible(false);
			Layer->SetShouldBeLoaded(false);
			if (Layer->GetLevelStreamingState()!=ELevelStreamingState::Unloaded) return;
		}
	}
}

bool ATownStreamingZone::IsReady() const
{
	return !Layers.IsEmpty() && !Layers.ContainsByPredicate([](const auto& Ref){
		return !Ref.IsValid() || Ref->GetLevelStreamingState()!=ELevelStreamingState::LoadedVisible;
	});
}

bool ATownStreamingZone::IsUnloaded() const
{
	return !Layers.IsEmpty() && !Layers.ContainsByPredicate([](const auto& Ref){
		return !Ref.IsValid() || Ref->GetLevelStreamingState()!=ELevelStreamingState::Unloaded || Ref->GetLoadedLevel();
	});
}

FString ATownStreamingZone::Status() const
{
	if (Layers.IsEmpty()) return TownName+TEXT(" · 流送配置异常");
	int32 Visible=0;
	for (const auto& Layer : Layers)
	{
		if (!Layer.IsValid() || Layer->GetLevelStreamingState()==ELevelStreamingState::FailedToLoad)
			return TownName+TEXT(" · 加载失败");
		if (Layer->IsLevelVisible()) ++Visible;
	}
	const TCHAR* Phase = bWanted ? (IsReady()?TEXT("已加载"):TEXT("加载中")) :
		(IsUnloaded()?TEXT("已卸载"):TEXT("卸载中"));
	return FString::Printf(TEXT("%s  ·  %.0f m  ·  %s  %d/%d"),*TownName,FMath::Max(0.,Distance)*.01,Phase,Visible,Layers.Num());
}

bool ATownStreamingZone::Travel(APlayerController* PC,bool bNear) const
{
	auto* Pawn=PC ? PC->GetPawn() : nullptr;
	if (!Pawn || Layers.IsEmpty()) return false;
	const FVector Target=bNear ? Landing : ReturnPoint;
	const FRotator Facing(0,bNear ? (GetActorLocation()-Target).Rotation().Yaw : 0.,0);
	if (!Pawn->TeleportTo(Target,Facing)) return false;
	if (auto* Move=Pawn->GetMovementComponent()) Move->StopMovementImmediately();
	PC->SetControlRotation(FRotator(-10,Facing.Yaw,0));
	return true;
}
