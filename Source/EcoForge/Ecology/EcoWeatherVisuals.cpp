#include "EcoWeatherVisuals.h"
#include "Town/TownWorldSubsystem.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/SkyLight.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	constexpr float BlendDuration = 1.2f;
	constexpr float FlashDuration = 0.18f;
	constexpr int32 MaxDrops = 480;
	constexpr float RainRadius = 1600.f;
	constexpr float RainHeight = 1100.f;

	template<class ActorType, class ComponentType>
	ComponentType* FindOrCreateWeatherComponent(AActor* Owner)
	{
		for (TActorIterator<ActorType> It(Owner->GetWorld()); It; ++It)
		{
			if (ComponentType* Existing = It->template FindComponentByClass<ComponentType>())
			{
				Existing->SetMobility(EComponentMobility::Movable);
				return Existing;
			}
		}

		ComponentType* Component = NewObject<ComponentType>(Owner, NAME_None, RF_Transient);
		Component->SetMobility(EComponentMobility::Movable);
		Component->SetupAttachment(Owner->GetRootComponent());
		Component->RegisterComponent();
		return Component;
	}
}

AEcoWeatherVisuals::AEcoWeatherVisuals()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;
	SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("Root")));
	Rain = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("Rain"));
	Rain->SetupAttachment(GetRootComponent());
	Rain->SetMobility(EComponentMobility::Movable);
	Rain->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Rain->SetGenerateOverlapEvents(false);
	Rain->SetCanEverAffectNavigation(false);
	Rain->SetCastShadow(false);
	Rain->SetAffectDistanceFieldLighting(false);
	Rain->SetAffectDynamicIndirectLighting(false);
	Rain->SetVisibleInRayTracing(false);
	Rain->SetVisibility(false);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cylinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	if (Cylinder.Succeeded()) Rain->SetStaticMesh(Cylinder.Object);
	// The engine shape material exposes Color and already supports instanced meshes.
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Water(TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	if (Water.Succeeded()) Rain->SetMaterial(0, Water.Object);
}

void AEcoWeatherVisuals::BeginPlay()
{
	Super::BeginPlay();
	UTownWorldSubsystem* System = GetWorld()->GetSubsystem<UTownWorldSubsystem>();
	if (!System || GetNetMode() == NM_DedicatedServer) return;

	Sun = FindOrCreateWeatherComponent<ADirectionalLight, UDirectionalLightComponent>(this);
	Sky = FindOrCreateWeatherComponent<ASkyLight, USkyLightComponent>(this);
	Fog = FindOrCreateWeatherComponent<AExponentialHeightFog, UExponentialHeightFogComponent>(this);
	Atmosphere = FindOrCreateWeatherComponent<ASkyAtmosphere, USkyAtmosphereComponent>(this);
	Sun->SetAtmosphereSunLight(true);
	if (Sky->SourceType == SLS_CapturedScene) Sky->SetRealTimeCapture(true);

	SunriseYaw = Sun->GetComponentRotation().Yaw;
	Current = {Sun->Intensity, Sky->Intensity, Fog->FogDensity,
		Sun->GetLightColor(), Sky->GetLightColor(), Fog->FogInscatteringLuminance, Atmosphere->SkyLuminanceFactor};
	if (UMaterialInstanceDynamic* Water = Rain->CreateDynamicMaterialInstance(0))
	{
		Water->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.58f, 0.83f, 1.f));
	}
	System->OnEnvironmentChanged.AddUObject(this, &ThisClass::HandleEnvironment);
	HandleEnvironment(System->GetEnvironment());
}

void AEcoWeatherVisuals::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UTownWorldSubsystem* System = GetWorld()->GetSubsystem<UTownWorldSubsystem>())
	{
		System->OnEnvironmentChanged.RemoveAll(this);
	}
	Super::EndPlay(EndPlayReason);
}

AEcoWeatherVisuals::FLighting AEcoWeatherVisuals::LightingFor(ELightPhase Time, ETownWeatherType InWeather)
{
	const bool bStorm = InWeather == ETownWeatherType::Stormy;
	const bool bRain = InWeather == ETownWeatherType::Rainy;
	FLighting Result{};
	switch (Time)
	{
	case ELightPhase::Dusk:
		Result = {bStorm ? 0.9f : bRain ? 1.6f : 2.8f, 0.75f, 0.008f,
			{1.f, 0.48f, 0.20f}, {1.f, 0.76f, 0.60f}, {0.48f, 0.22f, 0.10f}, {1.10f, 0.56f, 0.34f}};
		break;
	case ELightPhase::Night:
		Result = {bStorm ? 0.35f : bRain ? 0.45f : 0.65f, 0.75f, 0.008f,
			{0.44f, 0.62f, 1.f}, {0.46f, 0.66f, 0.96f}, {0.025f, 0.055f, 0.13f}, {0.16f, 0.28f, 0.55f}};
		break;
	default:
		Result = {bStorm ? 1.4f : bRain ? 2.6f : 4.8f, 0.85f, 0.006f,
			{1.f, 0.93f, 0.82f}, {0.88f, 0.95f, 1.f}, {0.45f, 0.65f, 0.88f}, FLinearColor::White};
		break;
	}
	if (bRain || bStorm)
	{
		Result.FogDensity = bStorm ? 0.045f : 0.026f;
		const FLinearColor Overcast = bStorm ? FLinearColor(0.06f, 0.14f, 0.18f) : FLinearColor(0.26f, 0.34f, 0.42f);
		const float Brightness = Time == ELightPhase::Night ? 0.22f : 1.f;
		Result.FogColor = FMath::Lerp(Result.FogColor, Overcast * Brightness, bStorm ? 0.86f : 0.67f);
		Result.SkyLuminance *= bStorm ? 0.58f : 0.8f;
		Result.SunColor = FMath::Lerp(Result.SunColor, FLinearColor(0.64f, 0.78f, 1.f), bStorm ? 0.42f : 0.22f);
	}
	return Result;
}

void AEcoWeatherVisuals::HandleEnvironment(const FTownWorldEnvState& Environment)
{
	const float Minute = Environment.MinuteOfDay;
	const ELightPhase Phase = Minute < 360 || Minute >= 1200 ? ELightPhase::Night :
		Minute >= 1020 ? ELightPhase::Dusk : ELightPhase::Day;
	if (bInitialized && Weather == Environment.Weather && TimeOfDay == Phase) return;
	if (Weather != Environment.Weather)
	{
		FlashRemaining = 0.f;
		LightningCountdown = FMath::FRandRange(4.f, 9.f);
	}
	bInitialized = true;
	Weather = Environment.Weather;
	TimeOfDay = Phase;
	Start = Current;
	Target = LightingFor(TimeOfDay, Weather);
	BlendElapsed = 0.f;
	Rain->SetVisibility(Weather != ETownWeatherType::Sunny);
	SetActorTickEnabled(true);
}

void AEcoWeatherVisuals::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	UpdateLighting(DeltaSeconds);
	if (Weather != ETownWeatherType::Sunny) UpdateRain(DeltaSeconds);
}

void AEcoWeatherVisuals::UpdateLighting(float DeltaSeconds)
{
	// Sample fractional minutes even on a settled sunny day. Weather blends run independently.
	const auto* System = UWorld::GetSubsystem<UTownWorldSubsystem>(GetWorld());
	if (System && Sun.IsValid())
	{
		const float Minute = System->GetEnvironment().MinuteOfDay;
		const float Pitch = Minute < 360.f ? 16.f * (1.f - FMath::SmoothStep(0.f, 360.f, Minute)) :
			Minute < 720.f ? -72.f * FMath::SmoothStep(360.f, 720.f, Minute) :
			Minute < 1080.f ? FMath::Lerp(-72.f, -10.f, FMath::SmoothStep(720.f, 1080.f, Minute)) :
			Minute < 1200.f ? FMath::Lerp(-10.f, 0.f, FMath::SmoothStep(1080.f, 1200.f, Minute)) :
			16.f * FMath::SmoothStep(1200.f, 1440.f, Minute);
		const FRotator Rotation(Pitch, SunriseYaw + (Minute - 360.0) * 0.25, 0.0);
		if (!Sun->GetComponentRotation().Equals(Rotation, 0.001)) Sun->SetWorldRotation(Rotation);
	}

	const bool bBlending = BlendElapsed < BlendDuration;
	if (bBlending)
	{
		BlendElapsed = FMath::Min(BlendElapsed + DeltaSeconds, BlendDuration);
		const float Alpha = FMath::SmoothStep(0.f, BlendDuration, BlendElapsed);
		Current.SunIntensity = FMath::Lerp(Start.SunIntensity, Target.SunIntensity, Alpha);
		Current.SkyIntensity = FMath::Lerp(Start.SkyIntensity, Target.SkyIntensity, Alpha);
		Current.FogDensity = FMath::Lerp(Start.FogDensity, Target.FogDensity, Alpha);
		Current.SunColor = FMath::Lerp(Start.SunColor, Target.SunColor, Alpha);
		Current.SkyColor = FMath::Lerp(Start.SkyColor, Target.SkyColor, Alpha);
		Current.FogColor = FMath::Lerp(Start.FogColor, Target.FogColor, Alpha);
		Current.SkyLuminance = FMath::Lerp(Start.SkyLuminance, Target.SkyLuminance, Alpha);
		if (Fog.IsValid())
		{
			Fog->SetFogDensity(Current.FogDensity);
			Fog->SetFogInscatteringColor(Current.FogColor);
		}
		if (Atmosphere.IsValid()) Atmosphere->SetSkyLuminanceFactor(Current.SkyLuminance);
		// Scalability can disable real-time capture. Recapture only once at the settled sky.
		if (BlendElapsed >= BlendDuration && Sky.IsValid() && Sky->SourceType == SLS_CapturedScene &&
			!Sky->IsRealTimeCaptureEnabled())
		{
			Sky->RecaptureSky();
		}
	}

	// Flash is an overlay. Never bake it into the next weather transition.
	float Flash = 0.f;
	if (Weather == ETownWeatherType::Stormy)
	{
		LightningCountdown -= DeltaSeconds;
		if (LightningCountdown <= 0.f)
		{
			LightningCountdown = FMath::FRandRange(4.f, 9.f);
			FlashRemaining = FlashDuration;
		}
		else if (FlashRemaining > 0.f)
		{
			FlashRemaining = FMath::Max(0.f, FlashRemaining - DeltaSeconds);
		}
		else if (!bBlending) return;

		const float Elapsed = FlashDuration - FlashRemaining;
		Flash = Elapsed < 0.09f ? FMath::Max(0.f, 1.f - Elapsed / 0.065f) : 0.72f * FlashRemaining / 0.09f;
	}
	else if (!bBlending) return;

	const FLinearColor ColdWhite(0.82f, 0.93f, 1.f);
	if (Sun.IsValid())
	{
		Sun->SetIntensity(Current.SunIntensity + 14.f * Flash);
		Sun->SetLightColor(FMath::Lerp(Current.SunColor, ColdWhite, Flash));
	}
	if (Sky.IsValid())
	{
		Sky->SetIntensity(Current.SkyIntensity + 4.f * Flash);
		Sky->SetLightColor(FMath::Lerp(Current.SkyColor, ColdWhite, Flash));
	}
}

void AEcoWeatherVisuals::UpdateRain(float DeltaSeconds)
{
	const APlayerCameraManager* Camera = UGameplayStatics::GetPlayerCameraManager(this, 0);
	const APawn* Player = UGameplayStatics::GetPlayerPawn(this, 0);
	if (!Camera && !Player) return;
	FVector Center = Camera ? Camera->GetCameraLocation() : Player->GetActorLocation();
	// One shared floor sample keeps rain at ground level even while the player jumps.
	const FVector Probe = Player ? Player->GetActorLocation() : Center;
	FHitResult Ground;
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(EcoRainFloor), false, Player);
	if (GetWorld()->LineTraceSingleByChannel(Ground, Probe, Probe - FVector::UpVector * RainHeight, ECC_Visibility, Query))
	{
		Center.Z = Ground.ImpactPoint.Z;
	}
	else
	{
		Center.Z = Probe.Z - (Player ? Player->GetSimpleCollisionHalfHeight() : 180.f);
	}

	const bool bStorm = Weather == ETownWeatherType::Stormy;
	const int32 Count = bStorm ? MaxDrops : MaxDrops / 2;
	const FVector Velocity = bStorm ? FVector(980, 260, -2350) : FVector(165, 50, -1400);
	const FQuat Tilt = FQuat::FindBetweenNormals(FVector::UpVector, -Velocity.GetSafeNormal());
	const FVector Scale = bStorm ? FVector(0.014, 0.014, 0.93) : FVector(0.012, 0.012, 0.65);
	const FVector Step = Velocity * DeltaSeconds;
	if (Drops.IsEmpty()) Drops.SetNum(MaxDrops);

	for (int32 Index = 0; Index < Count; ++Index)
	{
		// Keep drops in world space so camera motion doesn't drag the rain along.
		FVector Position = Drops[Index].GetLocation() + Step;
		const bool bNew = Index >= ActiveDrops;
		const bool bOutside = FVector::DistSquared2D(Position, Center) > FMath::Square(RainRadius);
		if (bNew || bOutside || Position.Z < Center.Z || Position.Z > Center.Z + RainHeight)
		{
			const FVector2D Offset = FMath::RandPointInCircle(RainRadius);
			const float Height = bNew || bOutside ? FMath::FRand() * RainHeight : RainHeight;
			Position = Center + FVector(Offset, Height);
		}
		Drops[Index] = FTransform(Tilt, Position, Scale);
	}

	// Collapse the spare half only on a change of pool size. No per-frame add/remove.
	const bool bResize = Count != ActiveDrops;
	if (bResize)
	{
		for (int32 Index = Count; Index < MaxDrops; ++Index)
		{
			Drops[Index] = FTransform(FQuat::Identity, Center, FVector::ZeroVector);
		}
		ActiveDrops = Count;
	}
	if (Rain->GetInstanceCount() == 0)
	{
		Rain->AddInstances(Drops, false, true, false);
	}
	else
	{
		const TArrayView<const FTransform> Updates(Drops.GetData(), bResize ? MaxDrops : Count);
		Rain->BatchUpdateInstancesTransforms(0, Updates, true, true, true);
	}
}
