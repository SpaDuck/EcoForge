// Copyright Epic Games, Inc. All Rights Reserved.

#include "EcoForgeCharacter.h"
#include "Engine/LocalPlayer.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "GameFramework/Controller.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "InputActionValue.h"
#include "Town/TownDebugWidget.h"
#include "Town/TownWorldSubsystem.h"
#include "Engine/World.h"
#include "Components/InputComponent.h"
#include "GameFramework/PlayerController.h"
#include "InputMappingContext.h"

DEFINE_LOG_CATEGORY(LogTemplateCharacter);

//////////////////////////////////////////////////////////////////////////
// AEcoForgeCharacter

AEcoForgeCharacter::AEcoForgeCharacter()
{
	TownDebugWidgetClass = UTownDebugWidget::StaticClass();

	// Set size for collision capsule
	GetCapsuleComponent()->InitCapsuleSize(42.f, 96.0f);

	// Don't rotate when the controller rotates. Let that just affect the camera.
	bUseControllerRotationPitch = false;
	bUseControllerRotationYaw = false;
	bUseControllerRotationRoll = false;

	// Configure character movement
	GetCharacterMovement()->bOrientRotationToMovement = true; // Character moves in the direction of input...
	GetCharacterMovement()->RotationRate = FRotator(0.0f, 500.0f, 0.0f); // ...at this rotation rate

	// Note: For faster iteration times these variables, and many more, can be tweaked in the Character Blueprint
	// instead of recompiling to adjust them
	GetCharacterMovement()->JumpZVelocity = 700.f;
	GetCharacterMovement()->AirControl = 0.35f;
	GetCharacterMovement()->MaxWalkSpeed = 500.f;
	GetCharacterMovement()->MinAnalogWalkSpeed = 20.f;
	GetCharacterMovement()->BrakingDecelerationWalking = 2000.f;
	GetCharacterMovement()->BrakingDecelerationFalling = 1500.0f;

	// Create a camera boom (pulls in towards the player if there is a collision)
	CameraBoom = CreateDefaultSubobject<USpringArmComponent>(TEXT("CameraBoom"));
	CameraBoom->SetupAttachment(RootComponent);
	CameraBoom->TargetArmLength = 400.0f; // The camera follows at this distance behind the character
	CameraBoom->bUsePawnControlRotation = true; // Rotate the arm based on the controller

	// Create a follow camera
	FollowCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("FollowCamera"));
	FollowCamera->SetupAttachment(CameraBoom, USpringArmComponent::SocketName); // Attach the camera to the end of the boom and let the boom adjust to match the controller orientation
	FollowCamera->bUsePawnControlRotation = false; // Camera does not rotate relative to arm

	// Note: The skeletal mesh and anim blueprint references on the Mesh component (inherited from Character)
	// are set in the derived blueprint asset named ThirdPersonCharacter (to avoid direct content references in C++)
}

//////////////////////////////////////////////////////////////////////////
// Input

void AEcoForgeCharacter::NotifyControllerChanged()
{
	CloseTownDebug();
	Super::NotifyControllerChanged();

	// Add Input Mapping Context
	if (APlayerController* PlayerController = Cast<APlayerController>(Controller))
	{
		if (UEnhancedInputLocalPlayerSubsystem* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PlayerController->GetLocalPlayer()))
		{
			if (DefaultMappingContext) Subsystem->AddMappingContext(DefaultMappingContext, 0);
			if (HasActorBegunPlay()) EnsureTownDebug();
		}
	}
}

void AEcoForgeCharacter::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	if (!PlayerInputComponent) return;
	for (const FKey& Key : { EKeys::Y, EKeys::U, EKeys::G, EKeys::I, EKeys::R })
	{
		PlayerInputComponent->BindKey(Key, IE_Pressed, this, &AEcoForgeCharacter::HandleEcoShortcut);
	}
	EnsureTownDebug();
	// Set up action bindings
	if (UEnhancedInputComponent* EnhancedInputComponent = Cast<UEnhancedInputComponent>(PlayerInputComponent)) {
		// Jumping
		if (JumpAction)
		{
			EnhancedInputComponent->BindAction(JumpAction, ETriggerEvent::Started, this, &ACharacter::Jump);
			EnhancedInputComponent->BindAction(JumpAction, ETriggerEvent::Completed, this, &ACharacter::StopJumping);
		}

		// Moving
		if (MoveAction) EnhancedInputComponent->BindAction(MoveAction, ETriggerEvent::Triggered, this, &AEcoForgeCharacter::Move);

		// Looking
		if (LookAction) EnhancedInputComponent->BindAction(LookAction, ETriggerEvent::Triggered, this, &AEcoForgeCharacter::Look);
	}
	else
	{
		UE_LOG(LogTemplateCharacter, Error, TEXT("'%s' Failed to find an Enhanced Input component! This template is built to use the Enhanced Input system. If you intend to use the legacy system, then you will need to update this C++ file."), *GetNameSafe(this));
	}
}

void AEcoForgeCharacter::HandleEcoShortcut(FKey Key)
{
	if (Key == EKeys::Y) CycleEcoWeather();
	else if (Key == EKeys::U) CycleEcoTimeOfDay();
	else if (Key == EKeys::G)
	{
		EnsureTownDebug();
		if (IsValid(TownDebugWidget)) TownDebugWidget->ToggleGM();
	}
	else if (Key == EKeys::I) ToggleTownDebug();
	else if (Key == EKeys::R)
	{
		if (auto* System = UWorld::GetSubsystem<UTownWorldSubsystem>(GetWorld())) System->ToggleBanditRaid();
	}
}

void AEcoForgeCharacter::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	CloseTownDebug();
	Super::EndPlay(EndPlayReason);
}

void AEcoForgeCharacter::CycleEcoWeather()
{
	if (auto* System = UWorld::GetSubsystem<UTownWorldSubsystem>(GetWorld())) System->CycleWeather();
}

void AEcoForgeCharacter::CycleEcoTimeOfDay()
{
	if (auto* System = UWorld::GetSubsystem<UTownWorldSubsystem>(GetWorld())) System->CycleTimeOfDay();
}

void AEcoForgeCharacter::ToggleTownDebug()
{
	EnsureTownDebug();
	if (IsValid(TownDebugWidget)) TownDebugWidget->ToggleInspector();
}

void AEcoForgeCharacter::EnsureTownDebug()
{
	if (IsValid(TownDebugWidget)) return;
	APlayerController* PC = Cast<APlayerController>(Controller);
	if (!PC || !PC->IsLocalController() || !PC->GetLocalPlayer()) return;
	// Also support existing player blueprints that serialized an empty class.
	TownDebugWidget = CreateWidget<UTownDebugWidget>(PC,
		TownDebugWidgetClass ? TownDebugWidgetClass.Get() : UTownDebugWidget::StaticClass());
	if (!IsValid(TownDebugWidget)) return;
	TownDebugWidget->AddToViewport(100);
}

void AEcoForgeCharacter::CloseTownDebug()
{
	if (!IsValid(TownDebugWidget)) return;
	if (APlayerController* PC = TownDebugWidget->GetOwningPlayer())
	{
		PC->SetShowMouseCursor(false);
		PC->SetInputMode(FInputModeGameOnly());
	}
	TownDebugWidget->RemoveFromParent();
	TownDebugWidget = nullptr;
}

void AEcoForgeCharacter::Move(const FInputActionValue& Value)
{
	// input is a Vector2D
	FVector2D MovementVector = Value.Get<FVector2D>();

	if (Controller != nullptr)
	{
		// find out which way is forward
		const FRotator Rotation = Controller->GetControlRotation();
		const FRotator YawRotation(0, Rotation.Yaw, 0);

		// get forward vector
		const FVector ForwardDirection = FRotationMatrix(YawRotation).GetUnitAxis(EAxis::X);

		// get right vector
		const FVector RightDirection = FRotationMatrix(YawRotation).GetUnitAxis(EAxis::Y);

		// add movement
		AddMovementInput(ForwardDirection, MovementVector.Y);
		AddMovementInput(RightDirection, MovementVector.X);
	}
}

void AEcoForgeCharacter::Look(const FInputActionValue& Value)
{
	if (IsValid(TownDebugWidget) && TownDebugWidget->HasOpenPanel()) return;
	// input is a Vector2D
	FVector2D LookAxisVector = Value.Get<FVector2D>();

	if (Controller != nullptr)
	{
		// add yaw and pitch input to controller
		AddControllerYawInput(LookAxisVector.X);
		AddControllerPitchInput(LookAxisVector.Y);
	}
}
