#pragma once

#include "CoreMinimal.h"
#include "Town/TownTypes.h"
#include "GameFramework/Actor.h"
#include "EcoWeatherVisuals.generated.h"

class UDirectionalLightComponent;
class UExponentialHeightFogComponent;
class UInstancedStaticMeshComponent;
class USkyAtmosphereComponent;
class USkyLightComponent;

/** One local weather renderer per game world. The subsystem supplies a transient one by default. */
UCLASS()
class ECOFORGE_API AEcoWeatherVisuals : public AActor
{
	GENERATED_BODY()

public:
	AEcoWeatherVisuals();
	virtual void Tick(float DeltaSeconds) override;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	struct FLighting
	{
		float SunIntensity;
		float SkyIntensity;
		float FogDensity;
		FLinearColor SunColor;
		FLinearColor SkyColor;
		FLinearColor FogColor;
		FLinearColor SkyLuminance;
	};

	enum class ELightPhase : uint8 { Day, Dusk, Night };
	void HandleEnvironment(const FTownWorldEnvState& Environment);

	static FLighting LightingFor(ELightPhase Time, ETownWeatherType Weather);
	void UpdateLighting(float DeltaSeconds);
	void UpdateRain(float DeltaSeconds);

	UPROPERTY(VisibleAnywhere, Category="Eco|Weather")
	TObjectPtr<UInstancedStaticMeshComponent> Rain;

	TWeakObjectPtr<UDirectionalLightComponent> Sun;
	TWeakObjectPtr<USkyLightComponent> Sky;
	TWeakObjectPtr<UExponentialHeightFogComponent> Fog;
	TWeakObjectPtr<USkyAtmosphereComponent> Atmosphere;
	double SunriseYaw = 0.0;
	FLighting Start{};
	FLighting Target{};
	FLighting Current{};
	ETownWeatherType Weather = ETownWeatherType::Sunny;
	ELightPhase TimeOfDay = ELightPhase::Day;
	bool bInitialized = false;
	float BlendElapsed = 0.f;
	float LightningCountdown = 0.f;
	float FlashRemaining = 0.f;
	TArray<FTransform> Drops;
	int32 ActiveDrops = 0;
};
