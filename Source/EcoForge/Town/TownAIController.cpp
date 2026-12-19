#include "TownAIController.h"
#include "NPCAbility.h"
#include "TownNPCCharacter.h"
#include "Navigation/PathFollowingComponent.h"
#include "Perception/AIPerceptionComponent.h"
#include "Perception/AISenseConfig_Sight.h"
#include "Perception/AISense_Sight.h"

ATownAIController::ATownAIController()
{
	SetPerceptionComponent(*CreateDefaultSubobject<UAIPerceptionComponent>(TEXT("Perception")));
	Sight = CreateDefaultSubobject<UAISenseConfig_Sight>(TEXT("Sight"));
	Sight->DetectionByAffiliation.bDetectEnemies = true;
	Sight->DetectionByAffiliation.bDetectFriendlies = false;
	Sight->DetectionByAffiliation.bDetectNeutrals = false;
	Sight->PeripheralVisionAngleDegrees = 90.f;
	GetPerceptionComponent()->ConfigureSense(*Sight);
	GetPerceptionComponent()->SetDominantSense(UAISense_Sight::StaticClass());
}

void ATownAIController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);
	if (const auto* NPC = Cast<ATownNPCCharacter>(InPawn)) ConfigureSight(NPC->Identity.SenseRadius);
}

void ATownAIController::ConfigureSight(float Radius)
{
	Sight->SightRadius = Radius;
	Sight->LoseSightRadius = Radius + 100.f;
	GetPerceptionComponent()->ConfigureSense(*Sight);
	GetPerceptionComponent()->RequestStimuliListenerUpdate();
}

ETeamAttitude::Type ATownAIController::GetTeamAttitudeTowards(const AActor& Other) const
{
	const auto* Self = Cast<ATownNPCCharacter>(GetPawn());
	const auto* NPC = Cast<ATownNPCCharacter>(&Other);
	if (!Self || !NPC) return ETeamAttitude::Neutral;
	return Self->IsHostileTo(*NPC) ? ETeamAttitude::Hostile : ETeamAttitude::Friendly;
}

bool ATownAIController::CanSee(AActor* Other) const
{
	TArray<AActor*> Seen;
	GetAIPerceptionComponent()->GetCurrentlyPerceivedActors(UAISense_Sight::StaticClass(), Seen);
	return Seen.Contains(Other);
}

void ATownAIController::CancelNavigation()
{
	Listener.Reset();
	PendingMove = FAIRequestID::InvalidRequest;
	StopMovement();
}

void ATownAIController::Navigate(UNPCAbility* Ability, FVector Goal, float Radius, bool bPrecise)
{
	CancelNavigation();
	FAIMoveRequest Request(Goal);
	Request.SetAcceptanceRadius(Radius);
	// A partial path may complete successfully at its last polygon. A stand point
	// needs a complete path and an acceptance radius measured from capsule centre.
	Request.SetReachTestIncludesAgentRadius(!bPrecise);
	Request.SetAllowPartialPath(!bPrecise);
	Request.SetProjectGoalLocation(true);
	const auto Result = MoveTo(Request);
	if (Result.Code == EPathFollowingRequestResult::RequestSuccessful)
	{
		PendingMove = Result.MoveId;
		Listener = Ability;
	}
	else
	{
		if (bPrecise && Result.Code == EPathFollowingRequestResult::Failed)
			UE_LOG(LogTemp, Warning, TEXT("Town MoveTo rejected: %s goal=%s projected=%s"),
				*GetNameSafe(GetPawn()), *Goal.ToString(), *Request.GetGoalLocation().ToString());
		Ability->NavigationResult(Result.Code == EPathFollowingRequestResult::AlreadyAtGoal);
	}
}

void ATownAIController::OnMoveCompleted(FAIRequestID RequestID, const FPathFollowingResult& Result)
{
	if (Listener.IsValid() && RequestID == PendingMove)
	{
		UNPCAbility* Ability = Listener.Get();
		Listener.Reset();
		PendingMove = FAIRequestID::InvalidRequest;
		if (!Result.IsSuccess())
			UE_LOG(LogTemp, Log, TEXT("Town move %s %s: %s"), *GetNameSafe(GetPawn()),
				*Ability->Tag.ToString(), *Result.ToString());
		Ability->NavigationResult(Result.IsSuccess());
	}
	Super::OnMoveCompleted(RequestID, Result);
}
