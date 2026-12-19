#include "TownNPCCharacter.h"
#include "TownEventBox.h"
#include "TownAIController.h"
#include "TownTags.h"
#include "TownWorldSubsystem.h"
#include "NPCAbilityComponent.h"
#include "NPCAbility.h"
#include "NPCBehaviorScheduler.h"
#include "Ecology/EcoOverheadTagWidget.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimSequence.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/WidgetComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "TimerManager.h"
#include "UObject/ConstructorHelpers.h"

#include "TownVisualClips.h"

ATownNPCCharacter::ATownNPCCharacter()
{
	AIControllerClass = ATownAIController::StaticClass();
	AutoPossessAI = EAutoPossessAI::PlacedInWorldOrSpawned;
	bUseControllerRotationYaw = false;
	GetCapsuleComponent()->InitCapsuleSize(40.f, 93.f);
	GetCharacterMovement()->bOrientRotationToMovement = true;
	GetCharacterMovement()->RotationRate = FRotator(0, 520, 0);
	GetCharacterMovement()->bUseRVOAvoidance = true;
	Abilities = CreateDefaultSubobject<UNPCAbilityComponent>(TEXT("Abilities"));
	Scheduler = CreateDefaultSubobject<UNPCBehaviorSchedulerComponent>(TEXT("Scheduler"));
	LabelWidget = CreateDefaultSubobject<UWidgetComponent>(TEXT("LabelWidget"));
	EcoOverheadTag::Configure(*LabelWidget, *GetCapsuleComponent(), 127.f);

	static ConstructorHelpers::FObjectFinder<USkeletalMesh> Manny(TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny.SKM_Manny"));
	static ConstructorHelpers::FClassFinder<UAnimInstance> Anim(TEXT("/Game/Characters/Mannequins/Animations/ABP_Manny"));
	if (Manny.Succeeded()) GetMesh()->SetSkeletalMeshAsset(Manny.Object);
	GetMesh()->SetRelativeLocationAndRotation(FVector(0, 0, -93), FRotator(0, -90, 0));
	if (Anim.Succeeded()) GetMesh()->SetAnimInstanceClass(Anim.Class);
}

FTownMembership ATownNPCCharacter::HomeMembership(const FTownPlaces& Places) const
{
	if (CachedPlaceRevision != Places.Revision || CachedOrigin != HomeOrigin ||
		CachedBinding.Mode!=EventBinding.Mode || CachedBinding.PlaceId!=EventBinding.PlaceId)
	{
		CachedPlaceRevision = Places.Revision;
		CachedOrigin = HomeOrigin;
		CachedBinding = EventBinding;
		CachedHome = Places.Resolve(HomeOrigin, EventBinding);
	}
	return CachedHome;
}

bool ATownNPCCharacter::InitializeNPC(FName Id, const FNPCIdentityRow& Row)
{
	const auto* Town = GetWorld()->GetSubsystem<UTownWorldSubsystem>();
	const auto* Spec = Town ? Town->GetDatabase().Visuals.Find(Row.VisualPreset) : nullptr;
	if (!Spec || !Abilities->InitializeAbilities(Row.GrantedAbilities, Row.Faction) || !ApplyVisual(*Spec, Row.VisualColor)) return false;
	BirthLevel = ATownEventBox::SourceLevel(*this);
	HomeOrigin = GetActorLocation();
	NPCId = Id;
	if (!InstanceId.IsValid()) InstanceId=FGuid::NewGuid();
	Identity = Row;
	GetCharacterMovement()->MaxWalkSpeed = Row.BaseMoveSpeed;
	if (auto* AI = Cast<ATownAIController>(GetController())) AI->ConfigureSight(Row.SenseRadius);
	NeutralRotation = GetMesh()->GetRelativeRotation();
	RefreshLabel();
	return true;
}

bool ATownNPCCharacter::ApplyVisual(const FNPCVisualRow& Spec, const FLinearColor& Tint)
{
	USkeletalMesh* PresetMesh = Spec.Mesh.LoadSynchronous();
	if (!PresetMesh) return false;
	GetMesh()->EmptyOverrideMaterials();
	GetMesh()->SetSkeletalMeshAsset(PresetMesh);
	GetMesh()->SetRelativeScale3D(FVector(Spec.Scale));
	if (Spec.AnimBlueprint.IsNull())
	{
		const auto& Sets = GetWorld()->GetSubsystem<UTownWorldSubsystem>()->GetDatabase().AnimationSets;
		FTownVisualClips Clips;
		FString Error;
		if (!Clips.Load(PresetMesh, Sets.Find(Spec.AnimationSet), Error))
		{
			UE_LOG(LogTemp, Error, TEXT("NPC visual %s: %s"), *PresetMesh->GetName(), *Error);
			return false;
		}
		GetMesh()->SetAnimInstanceClass(nullptr);
		GetMesh()->SetAnimationMode(EAnimationMode::AnimationSingleNode);
		AnimIdle = Clips.Idle;
		AnimWalk = Clips.Walk;
		AnimRun = Clips.Run;
		AnimAction = Clips.Action;
		AnimInteract = Clips.Interact;
		AnimSit = Clips.Sit;
		AnimSleep = Clips.Sleep;
		AnimWork = Clips.Work;
		bUsesSingleNodeAnims = true;
		UpdateCharacterAnimation();
		GetWorldTimerManager().SetTimer(AnimTimer, this, &ThisClass::UpdateCharacterAnimation, 0.15f, true);
		return true;
	}

	UClass* Blueprint = Spec.AnimBlueprint.LoadSynchronous();
	if (!Blueprint) return false;
	GetMesh()->SetAnimationMode(EAnimationMode::AnimationBlueprint);
	GetMesh()->SetAnimInstanceClass(Blueprint);
	for (int32 I = 0; I < GetMesh()->GetNumMaterials(); ++I)
	{
		if (auto* Material = GetMesh()->CreateDynamicMaterialInstance(I))
		{
			Material->SetVectorParameterValue(TEXT("Tint"), Tint);
			Material->SetVectorParameterValue(TEXT("Color"), Tint);
			Material->SetVectorParameterValue(TEXT("BaseColor"), Tint);
		}
	}
	return true;
}

const TMap<FString,FString>& ATownNPCCharacter::Emotes()
{
	static const TMap<FString,FString> Paths = {
		{"Wave","Simulation/Waving"}, {"Cheer","Simulation/Cheering"}, {"PushUps","Simulation/Push_Ups"},
		{"SitUps","Simulation/Sit_Ups"}, {"PickUp","General/PickUp"}, {"UseItem","General/Use_Item"},
		{"Throw","General/Throw"}, {"Dig","Tools/Dig"}, {"Chop","Tools/Chop"}, {"Lockpick","Tools/Lockpick"},
		{"Saw","Tools/Saw"}, {"FishCast","Tools/Fishing_Cast"}, {"FishCatch","Tools/Fishing_Catch"}
	};
	return Paths;
}

float ATownNPCCharacter::BeginEmote(const FString& Key)
{
	const FString* Clip = Emotes().Find(Key);
	auto* MeshAsset = GetMesh() ? GetMesh()->GetSkeletalMeshAsset() : nullptr;
	if (!Clip || !bUsesSingleNodeAnims || !MeshAsset) return 0.f;
	const FString Path = TEXT("/Game/EcoForge/Models/Characters/SharedAnimations/Rig_Medium/Rig_Medium_") + *Clip
		+ TEXT(".") + FPaths::GetCleanFilename(*Clip);
	auto* Sequence = LoadObject<UAnimSequence>(nullptr, *Path, nullptr, LOAD_NoWarn);
	if (!Sequence || !FTownVisualClips::Fits(*MeshAsset, *Sequence) || Sequence->GetPlayLength() <= 0.f) return 0.f;
	bPlayingAttackOnce = true; // Single-play overlay. EndAttackOnce restores locomotion for both.
	GetMesh()->PlayAnimation(Sequence, false);
	return Sequence->GetPlayLength();
}

float ATownNPCCharacter::BeginAttackOnce()
{
	// A performance, independent of combat targeting and allegiance.
	if (bUsesSingleNodeAnims && AnimAction && AnimAction->RateScale > 0.f && AnimAction->GetPlayLength() > 0.f)
	{
		bPlayingAttackOnce = true;
		CurrentAnim = AnimAction;
		GetMesh()->PlayAnimation(AnimAction, false);
		return AnimAction->GetPlayLength() / AnimAction->RateScale;
	}
	// Animation Blueprint characters retain their graph and use the combat gesture.
	Gesture(9.f, 24.f, .42f);
	return .42f;
}

void ATownNPCCharacter::EndAttackOnce()
{
	if (!bPlayingAttackOnce) return ResetGesture();
	bPlayingAttackOnce = false;
	CurrentAnim = nullptr;
	UpdateCharacterAnimation();
}

void ATownNPCCharacter::UpdateCharacterAnimation()
{
	if (bPlayingAttackOnce || !bUsesSingleNodeAnims || !GetMesh()) return;
	const float Speed = GetVelocity().Size2D();

	UAnimSequence* Desired = AnimIdle;
	if (Speed > 280.f && AnimRun)
	{
		Desired = AnimRun;
	}
	else if (Speed > 18.f && AnimWalk)
	{
		Desired = AnimWalk;
	}
	else if (Abilities && Abilities->HasStateTag(TownTags::State_InCombat) && AnimAction)
	{
		Desired = AnimAction;
	}
	else if (InteractionPose == ETownInteractionPose::Sit && AnimSit)
	{
		Desired = AnimSit;
	}
	else if (InteractionPose == ETownInteractionPose::Work && AnimWork)
	{
		Desired = AnimWork;
	}
	else if (InteractionPose == ETownInteractionPose::Sleep && AnimSleep)
	{
		Desired = AnimSleep;
	}
	else if (InteractionPose == ETownInteractionPose::Interact && AnimInteract)
	{
		Desired = AnimInteract;
	}

	if (Desired && Desired != CurrentAnim)
	{
		CurrentAnim = Desired;
		GetMesh()->PlayAnimation(Desired, true);
	}
}

void ATownNPCCharacter::EndPlay(const EEndPlayReason::Type Reason)
{
	Scheduler->Stop();
	Abilities->ShutdownAbilities();
	GetWorldTimerManager().ClearTimer(DialogueTimer);
	GetWorldTimerManager().ClearTimer(GestureTimer);
	GetWorldTimerManager().ClearTimer(AnimTimer);
	Super::EndPlay(Reason);
}

void ATownNPCCharacter::RefreshLabel()
{
	if (!IsValid(LabelWidget) || !IsValid(Scheduler) || !IsValid(Abilities)) return;
	auto* Label = Cast<UEcoOverheadTagWidget>(LabelWidget->GetUserWidgetObject());
	if (!Label) return;
	const auto& Decision = Scheduler->GetSnapshot().Current;
	const FString Title = Identity.DisplayName + TEXT(" · ") + Identity.Occupation;
	FString Subtitle = TEXT("等待调度");
	if (Abilities->IsAbilityExecuting(Decision.AbilityTag))
	{
		Subtitle = Decision.bBorrowed ? TEXT("[借用] ") :
			Decision.WinningSource == ENPCSource::Reaction ? TEXT("[反应] ") : TEXT("[日程] ");
		if (Decision.Context.IsRemote()) Subtitle+=TEXT("前往目标区域 · ");
		Subtitle += Decision.ActivityLabel + TEXT(" | ") + Decision.AbilityTag.ToString();
	}
	FString Bubble = Dialogue;
	if (Bubble.IsEmpty() && !Abilities->GetActiveStateTags().IsEmpty())
		Bubble = TEXT("[状态: ") + Abilities->GetActiveStateTags().ToStringSimple() + TEXT("]");
	Label->UpdateTag(FText::FromString(Title), FText::FromString(Subtitle), FText::FromString(Bubble), Identity.VisualColor);
}

void ATownNPCCharacter::Say(const FString& Text)
{
	if (Text.IsEmpty()) return;
	Dialogue = Text;
	GetWorldTimerManager().SetTimer(DialogueTimer, this, &ThisClass::ClearDialogue, 2.8f);
	RefreshLabel();
}

void ATownNPCCharacter::ClearDialogue()
{
	Dialogue.Reset();
	RefreshLabel();
}

void ATownNPCCharacter::Gesture(float Lean, float Twist, float Duration)
{
	GestureStart = GetWorld()->GetTimeSeconds();
	GestureLean = Lean;
	GestureTwist = Twist;
	GestureDuration = FMath::Max(.1f, Duration);
	GetWorldTimerManager().SetTimer(GestureTimer, this, &ThisClass::UpdateGesture, 1.f / 30.f, true);
}

void ATownNPCCharacter::UpdateGesture()
{
	const float Phase = (GetWorld()->GetTimeSeconds() - GestureStart) / GestureDuration;
	if (Phase >= 1.f) return ResetGesture();
	const float Bend = FMath::Sin(PI * Phase);
	const float Turn = FMath::Sin(2.f * PI * Phase) * Bend;
	GetMesh()->SetRelativeRotation(NeutralRotation + FRotator(0, GestureTwist * Turn, GestureLean * Bend));
}

void ATownNPCCharacter::ResetGesture()
{
	GetWorldTimerManager().ClearTimer(GestureTimer);
	GetMesh()->SetRelativeRotation(NeutralRotation);
}

void ATownNPCCharacter::SetFacingTarget(bool bFace)
{
	GetCharacterMovement()->bOrientRotationToMovement = !bFace;
	GetCharacterMovement()->bUseControllerDesiredRotation = bFace;
}

bool ATownNPCCharacter::IsHostileTo(const ATownNPCCharacter& Target) const
{
	if (Identity.Faction == Target.Identity.Faction) return false;
	const auto* Mask = Cast<UNPCAbility_Disguise>(Target.Abilities->FindAbility(TownTags::Ability_Disguise));
	return !Mask || !Mask->Covers(Identity.Faction);
}

ATownNPCCharacter* ATownNPCCharacter::NearestEnemy(bool bSightOnly, const FNPCAbilityContext* Engagement) const
{
	const auto* Town = GetWorld()->GetSubsystem<UTownWorldSubsystem>();
	const auto* AI = Cast<ATownAIController>(GetController());
	if (!Town || (bSightOnly && !AI)) return nullptr;
	ATownNPCCharacter* Best = nullptr;
	double BestDistance = TNumericLimits<double>::Max();
	auto Consider = [&](ATownNPCCharacter* Other)
	{
		if (!Other || !IsHostileTo(*Other)) return;
		const double Distance = GetSquaredDistanceTo(Other);
		if (Distance >= BestDistance || (bSightOnly && (Distance > FMath::Square(Identity.SenseRadius) || !AI->CanSee(Other)))) return;
		Best = Other;
		BestDistance = Distance;
	};
	if (Engagement && Engagement->RaidRound)
	{
		const auto* Root = Engagement->RaidBox.Get();
		if (!Root || !Root->bUnderAttack || Root->GetRaidRound() != Engagement->RaidRound) return nullptr;
		if (!Engagement->bRaider)
		{
			for (const auto& Pair : Root->GetRaiders()) Consider(Pair.Value.Get());
			return Best; // An empty roster is meaningful. Never widen to the other towns.
		}
		if (!Root->IsRaider(*this)) return nullptr;
		for (const auto& Ref : Town->GetNPCs())
		{
			auto* Other = Ref.Get();
			auto* Box = Other ? Town->BoxFor(*Other) : nullptr;
			if (Box && Box->RootBox() == Root && !Root->IsRaider(*Other)) Consider(Other);
		}
		return Best;
	}
	// Ambient sight and legacy maps without event boxes retain their ordinary perception.
	for (const auto& Ref : Town->GetNPCs()) Consider(Ref.Get());
	return Best;
}

ATownWorldObject* ATownNPCCharacter::ResolveBinding(FName Key,FString* Error)
{
	const auto* Town=GetWorld()->GetSubsystem<UTownWorldSubsystem>();
	if (!Town || Key.IsNone()) return nullptr;
	FTownObjectQuery Query;
	FTownTarget Result;
	FString Reason;
	if (Query.Bind(*this,Key,Reason) &&
		Town->SelectTarget(*this,Query,{},Result,Reason,[](const FTownTarget&){return true;}))
	{
		if (Result.Actor.IsValid()) return Result.Actor.Get();
		Reason=TEXT("等待绑定目标加载 ")+Key.ToString();
	}
	if (Error) *Error=Reason;
	return nullptr;
}
